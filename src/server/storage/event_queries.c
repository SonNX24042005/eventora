#include "eventora/server/event_queries.h"

#include <stdlib.h>
#include <string.h>

/* Q4 và Q5 dùng cùng điều kiện để cả thao tác sửa, xóa cũng ẩn sự kiện riêng tư. */
#define EVENT_FROM " FROM events e LEFT JOIN event_participants me ON me.event_id=e.event_id" \
                   " AND me.user_id=?1 WHERE (e.visibility='PUBLIC' OR me.role='ORGANIZER'" \
                   " OR me.status IN ('ACCEPTED','INVITED'))"
#define EVENT_COLUMNS "e.event_id,e.creator_id,e.title,e.location,e.start_time,e.end_time," \
    "e.visibility,e.max_participants,e.created_at,e.updated_at," \
    "(SELECT full_name FROM users WHERE user_id=e.creator_id)," \
    "CASE WHEN me.role='ORGANIZER' THEN 'OWNER' ELSE coalesce(me.status,'NONE') END," \
    "(SELECT count(*) FROM event_participants p WHERE p.event_id=e.event_id" \
    " AND p.role='PARTICIPANT' AND p.status='ACCEPTED')," \
    "(SELECT count(*) FROM event_participants p WHERE p.event_id=e.event_id AND p.status='REQUEST_PENDING')"
#define EVENT_FILTER EVENT_FROM \
    " AND (?2='ALL' OR (?2='MINE' AND me.role='ORGANIZER')" \
    " OR (?2='JOINED' AND me.role='PARTICIPANT' AND me.status='ACCEPTED')" \
    " OR (?2='INVITED' AND me.status='INVITED') OR (?2='REQUESTED' AND me.status='REQUEST_PENDING'))" \
    " AND (?3 OR e.end_time>?4) AND e.start_time BETWEEN ?5 AND ?6" \
    " AND (?7 IS NULL OR e.title LIKE ?7 ESCAPE '\\' OR e.description LIKE ?7 ESCAPE '\\')"

static int text_column(sqlite3_stmt *s, int col, char *dst, size_t cap) {
    const unsigned char *value = sqlite3_column_text(s, col);
    size_t n = (size_t)sqlite3_column_bytes(s, col);
    if (!value || n >= cap || memchr(value, 0, n)) return SQLITE_CORRUPT;
    memcpy(dst, value, n + 1);
    return SQLITE_OK;
}

static int event_row(sqlite3_stmt *s, eventora_event_t *e, bool detail) {
    e->id = sqlite3_column_int64(s, 0);
    e->creator_id = sqlite3_column_int64(s, 1);
    e->start = sqlite3_column_int64(s, 4);
    e->end = sqlite3_column_int64(s, 5);
    e->capacity = sqlite3_column_int64(s, 7);
    e->created = sqlite3_column_int64(s, 8);
    e->updated = sqlite3_column_int64(s, 9);
    e->participants = sqlite3_column_int64(s, 12);
    e->pending = sqlite3_column_int64(s, 13);
    if (text_column(s, 2, e->title, sizeof(e->title)) ||
        text_column(s, 3, e->location, sizeof(e->location)) ||
        text_column(s, 6, e->visibility, sizeof(e->visibility)) ||
        text_column(s, 10, e->creator_name, sizeof(e->creator_name)) ||
        text_column(s, 11, e->relation, sizeof(e->relation))) return SQLITE_CORRUPT;
    if (!detail) return SQLITE_OK;
    e->invited = sqlite3_column_int64(s, 14);
    return text_column(s, 15, e->description, sizeof(e->description));
}

int eventora_event_get(sqlite3 *db, int64_t viewer, int64_t id, eventora_event_t *out) {
    const char *sql = "SELECT " EVENT_COLUMNS ",(SELECT count(*) FROM event_participants p"
                      " WHERE p.event_id=e.event_id AND p.status='INVITED'),e.description"
                      EVENT_FROM " AND e.event_id=?2";
    sqlite3_stmt *s = NULL;
    int rc = sqlite3_prepare_v2(db, sql, -1, &s, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(s, 1, viewer);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(s, 2, id);
    if (rc == SQLITE_OK) rc = sqlite3_step(s);
    if (rc == SQLITE_ROW) rc = event_row(s, out, true);
    else if (rc == SQLITE_DONE) rc = SQLITE_NOTFOUND;
    sqlite3_finalize(s);
    return rc;
}

static int bind_events(sqlite3_stmt *s, const eventora_event_filter_t *q) {
    int rc = sqlite3_bind_int64(s, 1, q->viewer);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(s, 2, q->scope, -1, SQLITE_STATIC);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int(s, 3, q->finished);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(s, 4, q->now);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(s, 5, q->from);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(s, 6, q->to);
    if (rc == SQLITE_OK && *q->keyword) {
        char pattern[2 * sizeof(q->keyword) + 3];
        size_t n = 0;
        pattern[n++] = '%';
        for (const char *p = q->keyword; *p; ++p) {
            if (*p == '%' || *p == '_' || *p == '\\') pattern[n++] = '\\';
            pattern[n++] = *p;
        }
        pattern[n++] = '%';
        rc = sqlite3_bind_text(s, 7, pattern, (int)n, SQLITE_TRANSIENT);
    }
    return rc;
}

static int page_query(sqlite3 *db, const char *sql, const eventora_event_filter_t *q,
                      bool members, sqlite3_stmt **s) {
    int rc = sqlite3_prepare_v2(db, sql, -1, s, NULL);
    if (rc != SQLITE_OK) return rc;
    if (!members) return bind_events(*s, q);
    rc = sqlite3_bind_int64(*s, 1, q->event_id);
    return rc == SQLITE_OK ? sqlite3_bind_text(*s, 2, q->status, -1, SQLITE_STATIC) : rc;
}

/* Đếm cả khi trang vượt quá dữ liệu. Hai câu SELECT cùng nhìn một phiên bản SQLite. */
static int prepare_page(sqlite3 *db, const eventora_event_filter_t *q, bool members,
                        int64_t *total, sqlite3_stmt **page) {
    const char *count_sql = members ?
        "SELECT count(*) FROM event_participants WHERE event_id=?1 AND status=?2" :
        "SELECT count(*)" EVENT_FILTER;
    const char *page_sql = members ?
        "SELECT p.user_id,u.username,u.full_name,p.role,p.status,p.updated_at,p.invited_by,p.message"
        " FROM event_participants p JOIN users u ON u.user_id=p.user_id"
        " WHERE p.event_id=?1 AND p.status=?2 ORDER BY p.updated_at,p.user_id LIMIT ?3 OFFSET ?4" :
        "SELECT " EVENT_COLUMNS EVENT_FILTER " ORDER BY e.start_time,e.event_id LIMIT ?8 OFFSET ?9";
    sqlite3_stmt *s = NULL;
    int rc = page_query(db, count_sql, q, members, &s);
    if (rc == SQLITE_OK) rc = sqlite3_step(s);
    if (rc == SQLITE_ROW) {
        *total = sqlite3_column_int64(s, 0);
        rc = SQLITE_OK;
    }
    sqlite3_finalize(s);
    if (rc != SQLITE_OK || q->offset >= *total) return rc;
    rc = page_query(db, page_sql, q, members, page);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(*page, members ? 3 : 8, q->limit);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(*page, members ? 4 : 9, q->offset);
    return rc;
}

int eventora_events_page(sqlite3 *db, const eventora_event_filter_t *q, int64_t *total,
                         bool (*append)(void *, const eventora_event_t *), void *ctx) {
    sqlite3_stmt *s = NULL;
    int rc = prepare_page(db, q, false, total, &s);
    eventora_event_t e = {0};
    while (rc == SQLITE_OK && s && (rc = sqlite3_step(s)) == SQLITE_ROW) {
        rc = event_row(s, &e, false);
        if (rc == SQLITE_OK && !append(ctx, &e)) rc = SQLITE_NOMEM;
    }
    sqlite3_finalize(s);
    return rc == SQLITE_DONE ? SQLITE_OK : rc;
}

static int member_row(sqlite3_stmt *s, eventora_member_t *m) {
    m->id = sqlite3_column_int64(s, 0);
    m->updated = sqlite3_column_int64(s, 5);
    m->invited_by = sqlite3_column_int64(s, 6);
    if (text_column(s, 1, m->username, sizeof(m->username)) ||
        text_column(s, 2, m->full_name, sizeof(m->full_name)) ||
        text_column(s, 3, m->role, sizeof(m->role)) ||
        text_column(s, 4, m->status, sizeof(m->status)) ||
        text_column(s, 7, m->message, sizeof(m->message))) return SQLITE_CORRUPT;
    return SQLITE_OK;
}

int eventora_member_get(sqlite3 *db, int64_t event_id, int64_t id, const char *username,
                        eventora_member_t *out) {
    const char *sql =
        "SELECT u.user_id,u.username,u.full_name,coalesce(p.role,''),coalesce(p.status,'NONE'),"
        " p.updated_at,p.invited_by,coalesce(p.message,'') FROM users u"
        " LEFT JOIN event_participants p ON p.user_id=u.user_id AND p.event_id=?1"
        " WHERE u.user_id=?2 OR u.username=?3";
    sqlite3_stmt *s = NULL;
    int rc = sqlite3_prepare_v2(db, sql, -1, &s, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(s, 1, event_id);
    if (rc == SQLITE_OK) rc = id ? sqlite3_bind_int64(s, 2, id)
                                 : sqlite3_bind_text(s, 3, username, -1, SQLITE_STATIC);
    if (rc == SQLITE_OK) rc = sqlite3_step(s);
    if (rc == SQLITE_ROW) rc = member_row(s, out);
    else if (rc == SQLITE_DONE) rc = SQLITE_NOTFOUND;
    sqlite3_finalize(s);
    return rc;
}

int eventora_members_page(sqlite3 *db, const eventora_event_filter_t *q, int64_t *total,
                          bool (*append)(void *, const eventora_member_t *), void *ctx) {
    sqlite3_stmt *s = NULL;
    int rc = prepare_page(db, q, true, total, &s);
    while (rc == SQLITE_OK && s && (rc = sqlite3_step(s)) == SQLITE_ROW) {
        eventora_member_t m;
        rc = member_row(s, &m);
        if (rc == SQLITE_OK && !append(ctx, &m)) rc = SQLITE_NOMEM;
    }
    sqlite3_finalize(s);
    return rc == SQLITE_DONE ? SQLITE_OK : rc;
}

static int finish_change(sqlite3_stmt *s, int rc) {
    if (rc == SQLITE_OK) rc = sqlite3_step(s);
    if (rc == SQLITE_DONE) rc = sqlite3_changes(sqlite3_db_handle(s)) == 1 ? SQLITE_OK : SQLITE_NOTFOUND;
    sqlite3_finalize(s);
    return rc;
}

/* Q7 giữ nguyên thời điểm tạo và không thay đổi vai trò của chủ sự kiện. */
int eventora_member_save(sqlite3 *db, int64_t event_id, const eventora_member_t *m) {
    const char *sql =
        "INSERT INTO event_participants(event_id,user_id,role,status,invited_by,message,created_at,updated_at)"
        " VALUES(?1,?2,'PARTICIPANT',?3,?4,?5,?6,?6)"
        " ON CONFLICT(event_id,user_id) DO UPDATE SET status=excluded.status,"
        " invited_by=excluded.invited_by,message=excluded.message,updated_at=excluded.updated_at"
        " WHERE role='PARTICIPANT'";
    sqlite3_stmt *s = NULL;
    int rc = sqlite3_prepare_v2(db, sql, -1, &s, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(s, 1, event_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(s, 2, m->id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(s, 3, m->status, -1, SQLITE_STATIC);
    if (rc == SQLITE_OK) rc = m->invited_by ? sqlite3_bind_int64(s, 4, m->invited_by)
                                            : sqlite3_bind_null(s, 4);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(s, 5, m->message, -1, SQLITE_STATIC);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(s, 6, m->updated);
    return finish_change(s, rc);
}

static int save_event(sqlite3 *db, const eventora_event_t *e, bool create) {
    const char *sql = create ?
        "INSERT INTO events(title,description,location,start_time,end_time,visibility,max_participants,"
        "updated_at,created_at,creator_id) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?8,?9)" :
        "UPDATE events SET title=?1,description=?2,location=?3,start_time=?4,end_time=?5,"
        "visibility=?6,max_participants=?7,updated_at=?8 WHERE event_id=?9";
    sqlite3_stmt *s = NULL;
    int rc = sqlite3_prepare_v2(db, sql, -1, &s, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(s, 1, e->title, -1, SQLITE_STATIC);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(s, 2, e->description, -1, SQLITE_STATIC);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(s, 3, e->location, -1, SQLITE_STATIC);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(s, 4, e->start);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(s, 5, e->end);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(s, 6, e->visibility, -1, SQLITE_STATIC);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(s, 7, e->capacity);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(s, 8, e->updated);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(s, 9, create ? e->creator_id : e->id);
    return finish_change(s, rc);
}

int eventora_event_insert(sqlite3 *db, eventora_event_t *e) {
    int rc = save_event(db, e, true);
    if (rc != SQLITE_OK) return rc;
    e->id = sqlite3_last_insert_rowid(db);
    sqlite3_stmt *s = NULL;
    rc = sqlite3_prepare_v2(db,
        "INSERT INTO event_participants(event_id,user_id,role,status,created_at,updated_at)"
        " VALUES(?1,?2,'ORGANIZER','ACCEPTED',?3,?3)", -1, &s, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(s, 1, e->id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(s, 2, e->creator_id);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(s, 3, e->updated);
    return finish_change(s, rc);
}

int eventora_event_update(sqlite3 *db, const eventora_event_t *e) {
    return save_event(db, e, false);
}

int eventora_event_delete(sqlite3 *db, int64_t id) {
    sqlite3_stmt *s = NULL;
    int rc = sqlite3_prepare_v2(db, "DELETE FROM events WHERE event_id=?1", -1, &s, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(s, 1, id);
    return finish_change(s, rc);
}

static int collect_ids(sqlite3 *db, const char *sql, int64_t id, eventora_recipients_t *primary,
                       eventora_recipients_t *secondary) {
    sqlite3_stmt *s = NULL;
    int rc = sqlite3_prepare_v2(db, sql, -1, &s, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(s, 1, id);
    while (rc == SQLITE_OK && (rc = sqlite3_step(s)) == SQLITE_ROW) {
        eventora_recipients_t *list = secondary && sqlite3_column_int(s, 1) ? secondary : primary;
        if (list->count == list->capacity) {
            size_t size = list->capacity ? 2 * list->capacity : 8;
            int64_t *ids = realloc(list->ids, size * sizeof(*ids));
            if (!ids) {
                rc = SQLITE_NOMEM;
                break;
            }
            list->ids = ids;
            list->capacity = size;
        }
        list->ids[list->count++] = sqlite3_column_int64(s, 0);
        rc = SQLITE_OK;
    }
    sqlite3_finalize(s);
    return rc == SQLITE_DONE ? SQLITE_OK : rc;
}

int eventora_event_cleanup(sqlite3 *db, int64_t id, eventora_recipients_t *rejected,
                           eventora_recipients_t *revoked) {
    return collect_ids(db, "DELETE FROM event_participants WHERE event_id=?1 AND"
        " (status='REQUEST_PENDING' OR (status='INVITED' AND invited_by<>"
        " (SELECT creator_id FROM events WHERE event_id=?1))) RETURNING user_id,status='INVITED'",
        id, rejected, revoked);
}

int eventora_event_recipients(sqlite3 *db, int64_t id, eventora_recipients_t *recipients) {
    return collect_ids(db, "SELECT user_id FROM event_participants WHERE event_id=?1"
        " AND role='PARTICIPANT' AND status IN ('ACCEPTED','INVITED','REQUEST_PENDING')",
        id, recipients, NULL);
}
