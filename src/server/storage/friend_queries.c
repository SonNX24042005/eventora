#include "eventora/server/friend_queries.h"

#include <stdlib.h>
#include <string.h>

static int bind_pair(sqlite3 *db, const char *sql, int64_t a, int64_t b, sqlite3_stmt **stmt) {
    int rc = sqlite3_prepare_v2(db, sql, -1, stmt, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(*stmt, 1, a);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(*stmt, 2, b);
    return rc;
}

static int write_one(sqlite3_stmt *stmt, int rc) {
    if (rc == SQLITE_OK) rc = sqlite3_step(stmt);
    if (rc == SQLITE_DONE) {
        rc = sqlite3_changes(sqlite3_db_handle(stmt)) == 1 ? SQLITE_OK : SQLITE_NOTFOUND;
    }
    sqlite3_finalize(stmt);
    return rc;
}

int eventora_request_create(sqlite3 *db, int64_t from, int64_t to, const char *message,
                            int64_t now, int64_t *request_id) {
    sqlite3_stmt *stmt = NULL;
    int rc = bind_pair(db,
        "INSERT INTO friendships(requester_id,addressee_id,status,message,created_at,updated_at)"
        " VALUES(?1,?2,'PENDING',?3,?4,?4)", from, to, &stmt);
    if (rc == SQLITE_OK) rc = sqlite3_bind_text(stmt, 3, message, -1, SQLITE_STATIC);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(stmt, 4, now);
    rc = write_one(stmt, rc);
    if (rc == SQLITE_OK) *request_id = sqlite3_last_insert_rowid(db);
    return rc;
}

int eventora_request_lookup(sqlite3 *db, int64_t request_id, int64_t *from, int64_t *to,
                            bool *accepted) {
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db,
        "SELECT requester_id,addressee_id,status='ACCEPTED' FROM friendships WHERE request_id=?1",
        -1, &stmt, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(stmt, 1, request_id);
    if (rc == SQLITE_OK) rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        *from = sqlite3_column_int64(stmt, 0);
        *to = sqlite3_column_int64(stmt, 1);
        *accepted = sqlite3_column_int(stmt, 2) != 0;
        rc = SQLITE_OK;
    } else if (rc == SQLITE_DONE) {
        rc = SQLITE_NOTFOUND;
    }
    sqlite3_finalize(stmt);
    return rc;
}

int eventora_request_decide(sqlite3 *db, int64_t request_id, bool accept, int64_t now) {
    const char *sql = accept
        ? "UPDATE friendships SET status='ACCEPTED',updated_at=?2 WHERE request_id=?1 AND status='PENDING'"
        : "DELETE FROM friendships WHERE request_id=?1 AND status='PENDING'";
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(stmt, 1, request_id);
    if (rc == SQLITE_OK && accept) rc = sqlite3_bind_int64(stmt, 2, now);
    return write_one(stmt, rc);
}

static int copy_text(sqlite3_stmt *stmt, int index, char *out, size_t capacity) {
    const unsigned char *value = sqlite3_column_text(stmt, index);
    size_t len = (size_t)sqlite3_column_bytes(stmt, index);
    if (!value || len >= capacity || memchr(value, 0, len)) return SQLITE_CORRUPT;
    memcpy(out, value, len + 1);
    return SQLITE_OK;
}

int eventora_friend_remove(sqlite3 *db, int64_t a, int64_t b,
                           eventora_revoked_t **revoked, size_t *count) {
    sqlite3_stmt *stmt = NULL;
    int rc = bind_pair(db,
        "DELETE FROM friendships WHERE status='ACCEPTED' AND"
        " min(requester_id,addressee_id)=min(?1,?2) AND max(requester_id,addressee_id)=max(?1,?2)",
        a, b, &stmt);
    rc = write_one(stmt, rc);
    if (rc != SQLITE_OK) return rc;

    /* Q8 cũng lấy tiêu đề từ events trong cùng giao dịch. */
    stmt = NULL;
    rc = bind_pair(db,
        "DELETE FROM event_participants WHERE status='INVITED' AND"
        " ((user_id=?1 AND invited_by=?2) OR (user_id=?2 AND invited_by=?1))"
        " RETURNING event_id,user_id,(SELECT title FROM events e"
        " WHERE e.event_id=event_participants.event_id)", a, b, &stmt);
    size_t capacity = 0;
    *count = 0;
    while (rc == SQLITE_OK && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        if (*count == capacity) {
            capacity = capacity ? capacity * 2 : 4;
            eventora_revoked_t *next = realloc(*revoked, capacity * sizeof(**revoked));
            if (!next) {
                rc = SQLITE_NOMEM;
                break;
            }
            *revoked = next;
        }
        eventora_revoked_t *row = &(*revoked)[(*count)++];
        row->event_id = sqlite3_column_int64(stmt, 0);
        row->user_id = sqlite3_column_int64(stmt, 1);
        rc = copy_text(stmt, 2, row->title, sizeof(row->title));
    }
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE ? SQLITE_OK : rc;
}

static int read_contact(sqlite3_stmt *stmt, eventora_contact_t *row) {
    row->id = sqlite3_column_int64(stmt, 0);
    int rc = copy_text(stmt, 1, row->username, sizeof(row->username));
    if (rc == SQLITE_OK) rc = copy_text(stmt, 2, row->full_name, sizeof(row->full_name));
    return rc;
}

int eventora_contacts(sqlite3 *db, int64_t id, const char *keyword,
                      eventora_contact_t **contacts, size_t *count) {
    /* Từ khóa là văn bản thuần, kể cả khi chứa dấu %, _ hoặc dấu gạch chéo ngược. */
    char pattern[2 * 50 * 4 + 3];
    size_t len = 0;
    if (strlen(keyword) > 50 * 4) return SQLITE_TOOBIG;
    pattern[len++] = '%';
    for (const char *p = keyword; *p; ++p) {
        if (*p == '%' || *p == '_' || *p == '\\') pattern[len++] = '\\';
        pattern[len++] = *p;
    }
    pattern[len++] = '%';
    pattern[len] = 0;

    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db,
        "SELECT u.user_id,u.username,u.full_name,u.last_seen FROM ("
        " SELECT addressee_id AS id FROM friendships WHERE requester_id=?1 AND status='ACCEPTED'"
        " UNION ALL SELECT requester_id FROM friendships WHERE addressee_id=?1 AND status='ACCEPTED'"
        ") f JOIN users u ON u.user_id=f.id"
        " WHERE ?2 IS NULL OR u.username LIKE ?2 ESCAPE '\\' OR u.full_name LIKE ?2 ESCAPE '\\'"
        " ORDER BY u.username", -1, &stmt, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(stmt, 1, id);
    if (rc == SQLITE_OK && *keyword) rc = sqlite3_bind_text(stmt, 2, pattern, -1, SQLITE_STATIC);
    size_t capacity = 0;
    *count = 0;
    while (rc == SQLITE_OK && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        if (*count == capacity) {
            capacity = capacity ? capacity * 2 : 16;
            eventora_contact_t *next = realloc(*contacts, capacity * sizeof(**contacts));
            if (!next) {
                rc = SQLITE_NOMEM;
                break;
            }
            *contacts = next;
        }
        eventora_contact_t *row = &(*contacts)[(*count)++];
        row->last_seen = sqlite3_column_int64(stmt, 3);
        rc = read_contact(stmt, row);
    }
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE ? SQLITE_OK : rc;
}

int eventora_pending_page(sqlite3 *db, int64_t id, bool outgoing, int64_t offset,
                          int64_t limit, eventora_pending_t *page, int64_t *total) {
    /* Một truy vấn giữ tổng số và trang trên cùng một ảnh dữ liệu, kể cả trang rỗng. */
    const char *sql =
        "WITH pending AS ("
        " SELECT request_id,requester_id AS other_id,message,created_at FROM friendships"
        " WHERE ?2=0 AND addressee_id=?1 AND status='PENDING'"
        " UNION ALL SELECT request_id,addressee_id,message,created_at FROM friendships"
        " WHERE ?2=1 AND requester_id=?1 AND status='PENDING'"
        "), slice AS ("
        " SELECT * FROM pending ORDER BY created_at DESC,request_id DESC LIMIT ?3 OFFSET ?4"
        ") SELECT u.user_id,u.username,u.full_name,s.request_id,s.message,s.created_at,t.total"
        " FROM (SELECT count(*) AS total FROM pending) t LEFT JOIN slice s ON 1"
        " LEFT JOIN users u ON u.user_id=s.other_id ORDER BY s.created_at DESC,s.request_id DESC";
    sqlite3_stmt *stmt = NULL;
    int rc = bind_pair(db, sql, id, outgoing, &stmt);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(stmt, 3, limit);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(stmt, 4, offset);
    *total = 0;
    size_t index = 0;
    while (rc == SQLITE_OK && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        *total = sqlite3_column_int64(stmt, 6);
        if (sqlite3_column_type(stmt, 3) == SQLITE_NULL) {
            rc = SQLITE_OK;
            continue;
        }
        eventora_pending_t *row = &page[index++];
        rc = read_contact(stmt, &row->contact);
        row->request_id = sqlite3_column_int64(stmt, 3);
        if (rc == SQLITE_OK) rc = copy_text(stmt, 4, row->message, sizeof(row->message));
        row->created_at = sqlite3_column_int64(stmt, 5);
    }
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE ? SQLITE_OK : rc;
}
