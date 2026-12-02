#include "request.h"
#include "eventora/server/event_queries.h"

#include <stdlib.h>

enum operation { LIST, DETAIL, MEMBERS, CREATE, UPDATE, DELETE_EVENT };
static const struct {
    const char *name;
    size_t required;
    const char *keys[9];
} commands[] = {
    [LIST] = {"GET_EVENTS", 0, {"scope", "keyword", "from_time", "to_time", "include_finished",
                                "page", "page_size"}},
    [DETAIL] = {"GET_EVENT_DETAIL", 1, {"event_id"}},
    [MEMBERS] = {"GET_EVENT_MEMBERS", 1, {"event_id", "status", "page", "page_size"}},
    [CREATE] = {"CREATE_EVENT", 5, {"title", "location", "start_time", "end_time", "visibility",
                                    "description", "max_participants"}},
    [UPDATE] = {"UPDATE_EVENT", 1, {"event_id", "title", "description", "location", "start_time",
                                    "end_time", "visibility", "max_participants"}},
    [DELETE_EVENT] = {"DELETE_EVENT", 1, {"event_id"}}
};

typedef struct {
    call_t *call;
    enum operation op;
    eventora_event_filter_t filter;
    eventora_event_t input, event;
    eventora_recipients_t rejected, revoked, recipients;
    char changed[96];
    int error;
    const char *reason;
    int64_t count;
} event_call_t;

static bool parse_field(event_call_t *x, const eventora_field_t *f) {
    eventora_event_t *e = &x->input;
    eventora_event_filter_t *q = &x->filter;
    const char *k = f->key, *v = f->value;
    if (!strcmp(k, "description")) return read_text(f, e->description, sizeof(e->description), 0, 2000);
    if (!eventora_text_is_single_line(v, f->value_len)) return false;
    if (!strcmp(k, "title")) return read_text(f, e->title, sizeof(e->title), 3, 150);
    if (!strcmp(k, "location")) return read_text(f, e->location, sizeof(e->location), 3, 255);
    if (!strcmp(k, "start_time")) return read_unsigned(v, &e->start);
    if (!strcmp(k, "end_time")) return read_unsigned(v, &e->end);
    if (!strcmp(k, "visibility")) {
        if (strcmp(v, "PUBLIC") && strcmp(v, "PRIVATE")) return false;
        strcpy(e->visibility, v);
        return true;
    }
    if (!strcmp(k, "max_participants")) return read_unsigned(v, &e->capacity) && e->capacity <= 10000;
    if (!strcmp(k, "event_id")) return read_id(v, &q->event_id);
    if (!strcmp(k, "scope")) {
        q->scope = v;
        return !strcmp(v, "ALL") || !strcmp(v, "MINE") || !strcmp(v, "JOINED") ||
               !strcmp(v, "INVITED") || !strcmp(v, "REQUESTED");
    }
    if (!strcmp(k, "status")) {
        q->status = v;
        return !strcmp(v, "ACCEPTED") || !strcmp(v, "INVITED") || !strcmp(v, "REQUEST_PENDING");
    }
    if (!strcmp(k, "keyword")) return read_text(f, q->keyword, sizeof(q->keyword), 1, 100);
    if (!strcmp(k, "from_time")) return read_unsigned(v, &q->from);
    if (!strcmp(k, "to_time")) return read_unsigned(v, &q->to) && q->to >= q->from;
    if (!strcmp(k, "include_finished")) {
        q->finished = !strcmp(v, "1");
        return q->finished || !strcmp(v, "0");
    }
    if (!strcmp(k, "page")) return read_id(v, &x->call->page);
    return !strcmp(k, "page_size") && read_id(v, &x->call->page_size) &&
           x->call->page_size <= EVENTORA_MAX_PAGE_SIZE;
}

static bool event_fields(eventora_frame_t *out, const eventora_event_t *e, bool detail) {
    return number(out, "event_id", e->id) && eventora_frame_add_field(out, "title", e->title) &&
        (!detail || eventora_frame_add_field(out, "description", e->description)) &&
        eventora_frame_add_field(out, "location", e->location) &&
        number(out, "start_time", e->start) && number(out, "end_time", e->end) &&
        eventora_frame_add_field(out, "visibility", e->visibility) &&
        number(out, "creator_id", e->creator_id) &&
        eventora_frame_add_field(out, "creator_name", e->creator_name) &&
        number(out, "participant_count", e->participants) && number(out, "max_participants", e->capacity) &&
        eventora_frame_add_field(out, "my_relation", e->relation) &&
        (!detail || (number(out, "created_at", e->created) && number(out, "updated_at", e->updated))) &&
        (strcmp(e->relation, "OWNER") || ((!detail || number(out, "invited_count", e->invited)) &&
                                         number(out, "pending_request_count", e->pending)));
}

static bool append_item(event_call_t *x, eventora_frame_t *item, bool ok) {
    if (ok) ok = eventora_tx_buf_append_frame(&x->call->items, item, EVENTORA_EOL_CRLF) == EVENTORA_TX_OK;
    eventora_frame_destroy(item);
    if (ok) ++x->count;
    return ok;
}

static bool event_item(void *ctx, const eventora_event_t *e) {
    eventora_frame_t item;
    eventora_frame_init(&item);
    return append_item(ctx, &item, eventora_frame_set_item(&item) && event_fields(&item, e, false));
}

static bool member_item(void *ctx, const eventora_member_t *m) {
    eventora_frame_t item;
    eventora_frame_init(&item);
    bool ok = eventora_frame_set_item(&item) && number(&item, "user_id", m->id) &&
              eventora_frame_add_field(&item, "username", m->username) &&
              eventora_frame_add_field(&item, "full_name", m->full_name) &&
              eventora_frame_add_field(&item, "role", m->role) &&
              eventora_frame_add_field(&item, "status", m->status) &&
              number(&item, "updated_at", m->updated) &&
              (!m->invited_by || number(&item, "invited_by", m->invited_by)) &&
              (strcmp(m->status, "REQUEST_PENDING") ||
               eventora_frame_add_field(&item, "message", m->message));
    return append_item(ctx, &item, ok);
}

static int fail(event_call_t *x, int status, const char *reason) {
    x->error = status;
    x->reason = reason;
    return SQLITE_ABORT;
}

static int visible_event(event_call_t *x, bool owner_only) {
    int rc = eventora_event_get(x->call->db, x->filter.viewer, x->filter.event_id, &x->event);
    if (rc == SQLITE_NOTFOUND) return fail(x, 404, "EVENT_NOT_FOUND");
    if (rc == SQLITE_OK && owner_only && x->event.creator_id != x->filter.viewer) {
        return fail(x, 403, "NOT_EVENT_ORGANIZER");
    }
    return rc;
}

static bool read_events(event_call_t *x) {
    call_t *c = x->call;
    eventora_event_filter_t *q = &x->filter;
    q->offset = page_offset(c);
    q->limit = c->page_size;
    q->now = eventora_clock_now(c->clock);
    int64_t total = 0;
    int rc = sqlite3_exec(c->db, "BEGIN", NULL, NULL, NULL);
    if (rc != SQLITE_OK) return database_error(c, rc);
    if (x->op == LIST) {
        rc = eventora_events_page(c->db, q, &total, event_item, x);
    } else {
        rc = visible_event(x, x->op == MEMBERS && strcmp(q->status, "ACCEPTED"));
        if (rc == SQLITE_OK && x->op == MEMBERS) {
            rc = eventora_members_page(c->db, q, &total, member_item, x);
        }
    }
    if (rc == SQLITE_OK) rc = sqlite3_exec(c->db, "COMMIT", NULL, NULL, NULL);
    if (rc != SQLITE_OK && !sqlite3_get_autocommit(c->db)) {
        sqlite3_exec(c->db, "ROLLBACK", NULL, NULL, NULL);
    }
    if (x->error) return reply(c, x->error, x->reason);
    if (rc != SQLITE_OK) return database_error(c, rc);
    if (x->op == DETAIL) return reply(c, 200, "OK") && event_fields(&c->reply, &x->event, true);
    return list_header(c, total, x->count);
}

/* Áp dụng từng giá trị đã được kiểm tra, giữ nguyên trường vắng mặt.
 * Thứ tự keys của UPDATE cũng là thứ tự CSV trong thông báo 120. */
static void merge_update(event_call_t *x) {
    eventora_event_t *e = &x->event, *in = &x->input;
    const char *const *keys = commands[UPDATE].keys;
    for (size_t i = 1; keys[i]; ++i) {
        const char *key = keys[i];
        if (!eventora_frame_find_field(&x->call->request, key)) continue;
        if (!strcmp(key, "title")) {
            if (!strcmp(e->title, in->title)) continue;
            strcpy(e->title, in->title);
        } else if (!strcmp(key, "description")) {
            if (!strcmp(e->description, in->description)) continue;
            strcpy(e->description, in->description);
        } else if (!strcmp(key, "location")) {
            if (!strcmp(e->location, in->location)) continue;
            strcpy(e->location, in->location);
        } else if (!strcmp(key, "visibility")) {
            if (!strcmp(e->visibility, in->visibility)) continue;
            strcpy(e->visibility, in->visibility);
        } else {
            int64_t *old = !strcmp(key, "start_time") ? &e->start :
                           !strcmp(key, "end_time") ? &e->end : &e->capacity;
            int64_t value = !strcmp(key, "start_time") ? in->start :
                            !strcmp(key, "end_time") ? in->end : in->capacity;
            if (*old == value) continue;
            *old = value;
        }
        if (*x->changed) strcat(x->changed, ",");
        strcat(x->changed, key);
    }
}

static int write_event(sqlite3 *db, void *ctx) {
    event_call_t *x = ctx;
    eventora_event_t *e = &x->event;
    /* Có thể chạy lại toàn bộ giao dịch sau SQLITE_BUSY. */
    x->rejected.count = x->revoked.count = x->recipients.count = 0;
    x->changed[0] = 0;
    if (!still_owner(x->call->job)) return SQLITE_ABORT;
    int64_t now = eventora_clock_now(x->call->clock);
    int rc = SQLITE_OK;
    bool ongoing = false, make_private = false;
    if (x->op == CREATE) {
        *e = x->input;
        e->creator_id = x->filter.viewer;
    } else {
        rc = visible_event(x, true);
        if (rc != SQLITE_OK) return rc;
        if (x->op == DELETE_EVENT) {
            if (e->end > now) rc = eventora_event_recipients(db, e->id, &x->recipients);
            return rc == SQLITE_OK ? eventora_event_delete(db, e->id) : rc;
        }
        if (e->end <= now) return fail(x, 409, "EVENT_ALREADY_FINISHED");
        int64_t old_start = e->start;
        ongoing = old_start <= now;
        bool was_public = !strcmp(e->visibility, "PUBLIC");
        merge_update(x);
        if (!*x->changed) return SQLITE_OK;
        make_private = was_public && !strcmp(e->visibility, "PRIVATE");
        if (e->capacity && e->capacity < e->participants) {
            return fail(x, 409, "CAPACITY_LESS_THAN_CURRENT_MEMBERS");
        }
        if (ongoing && e->start != old_start) return fail(x, 422, "INVALID_EVENT_TIMES");
    }
    if (!ongoing && e->start <= now) return fail(x, 422, "START_TIME_IN_PAST");
    if ((!ongoing && e->start - now > 63072000) || e->end <= now ||
        e->end - e->start < 900 || e->end - e->start > 2592000) {
        return fail(x, 422, "INVALID_EVENT_TIMES");
    }
    e->updated = now;
    if (x->op == CREATE) {
        rc = eventora_event_insert(db, e);
    } else {
        rc = eventora_event_update(db, e);
        if (rc == SQLITE_OK && make_private) {
            rc = eventora_event_cleanup(db, e->id, &x->rejected, &x->revoked);
        }
        if (rc == SQLITE_OK) rc = eventora_event_recipients(db, e->id, &x->recipients);
    }
    return rc == SQLITE_OK ? eventora_event_get(db, x->filter.viewer, e->id, e) : rc;
}

static bool notify(event_call_t *x, int code, const char *name, const eventora_recipients_t *to) {
    if (!to->count) return true;
    eventora_frame_t frame;
    eventora_frame_init(&frame);
    bool ok = eventora_frame_set_push(&frame, code, name) && number(&frame, "event_id", x->event.id) &&
              eventora_frame_add_field(&frame, "title", x->event.title);
    if (ok && code == 112) ok = eventora_frame_add_field(&frame, "result", "REJECTED");
    if (ok && (code == 112 || code == 114)) {
        ok = eventora_frame_add_field(&frame, "reason", "EVENT_BECAME_PRIVATE");
    }
    if (ok && code == 120) ok = eventora_frame_add_field(&frame, "changed_fields", x->changed);
    if (ok) ok = eventora_job_push(x->call->job, &frame, to->ids, to->count);
    eventora_frame_destroy(&frame);
    return ok;
}

static bool change_event(event_call_t *x) {
    call_t *c = x->call;
    int rc = eventora_db_write(c->db, write_event, x);
    bool ok = true;
    if (rc == SQLITE_OK) {
        if (x->op == DELETE_EVENT) {
            ok = notify(x, 121, "PUSH_EVENT_CANCELLED", &x->recipients);
        } else if (x->op == UPDATE) {
            ok = notify(x, 112, "PUSH_JOIN_DECIDED", &x->rejected) &&
                 notify(x, 114, "PUSH_INVITATION_REVOKED", &x->revoked) &&
                 notify(x, 120, "PUSH_EVENT_UPDATED", &x->recipients);
        }
    }
    free(x->rejected.ids);
    free(x->revoked.ids);
    free(x->recipients.ids);
    if (x->error) return reply(c, x->error, x->reason);
    if (rc != SQLITE_OK) return database_error(c, rc);
    if (!ok || !reply(c, x->op == CREATE ? 201 : 200, x->op == CREATE ? "CREATED" : "OK")) return false;
    return x->op == DELETE_EVENT || event_fields(&c->reply, &x->event, true);
}

bool eventora_dispatch_event(call_t *c) {
    size_t i = 0;
    while (i < sizeof(commands) / sizeof(*commands) && strcmp(c->request.head, commands[i].name)) ++i;
    if (i == sizeof(commands) / sizeof(*commands)) return reply(c, 400, "UNKNOWN_COMMAND");
    c->job->command = commands[i].name;
    if (!c->job->identity.user_id) return reply(c, 401, "AUTHENTICATION_REQUIRED");
    event_call_t x = {.call = c, .op = (enum operation)i, .filter = {
        .viewer = c->job->identity.user_id, .scope = "ALL", .status = "ACCEPTED", .to = INT64_MAX}};
    const char *unknown;
    const char *const *keys = commands[i].keys;
    if (!eventora_frame_validate_allowed_keys(&c->request, keys, 9, &unknown)) return invalid(c, unknown);
    for (size_t k = 0; keys[k]; ++k) {
        const eventora_field_t *field = eventora_frame_find_field(&c->request, keys[k]);
        if (field ? !parse_field(&x, field) : k < commands[i].required) return invalid(c, keys[k]);
    }
    if (x.op == UPDATE && c->request.field_count == 1) return reply(c, 400, "NOTHING_TO_UPDATE");
    if (!c->db) return reply(c, 500, "INTERNAL_ERROR");
    c->job->renew_idle = true;
    return x.op <= MEMBERS ? read_events(&x) : change_event(&x);
}
