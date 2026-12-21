#include "request.h"
#include "eventora/server/friend_queries.h"

#include <stdlib.h>
#include <string.h>

typedef enum { SEND, RESPOND, REMOVE } operation_t;

typedef struct {
    call_t *call;
    operation_t op;
    char actor_name[100 * 4 + 1];
    int64_t now;
    int error;
    const char *reason;
    eventora_revoked_t *revoked;
    size_t revoked_count;
} change_t;

static int reject(change_t *change, int status, const char *reason) {
    change->error = status;
    change->reason = reason;
    return SQLITE_ABORT;
}

static int send_request(change_t *change) {
    call_t *c = change->call;
    int64_t me = c->job->identity.user_id;
    const char *relation;
    int rc = eventora_relation(c->db, me, c->user.user_id, &relation, &c->request_id);
    if (rc != SQLITE_OK) return rc;
    if (!strcmp(relation, "FRIEND")) return reject(change, 409, "ALREADY_FRIENDS");
    if (!strcmp(relation, "REQUEST_SENT")) return reject(change, 409, "FRIEND_REQUEST_PENDING");
    /* Khi hai người mời nhau, dùng lại bản ghi do người kia tạo. */
    c->accept = !strcmp(relation, "REQUEST_RECEIVED");
    if (c->accept) return eventora_request_decide(c->db, c->request_id, true, change->now);
    return eventora_request_create(c->db, me, c->user.user_id, c->message, change->now, &c->request_id);
}

static int respond_request(change_t *change) {
    call_t *c = change->call;
    int64_t from, to;
    bool accepted;
    int rc = eventora_request_lookup(c->db, c->request_id, &from, &to, &accepted);
    if (rc == SQLITE_NOTFOUND) return reject(change, 404, "FRIEND_REQUEST_NOT_FOUND");
    if (rc != SQLITE_OK) return rc;
    if (to != c->job->identity.user_id) return reject(change, 403, "NOT_REQUEST_ADDRESSEE");
    if (accepted) return reject(change, 409, "REQUEST_ALREADY_PROCESSED");
    if (c->accept) {
        rc = eventora_user_by_id(c->db, from, &c->user);
        if (rc != SQLITE_OK) return rc;
    }
    return eventora_request_decide(c->db, c->request_id, c->accept, change->now);
}

static int write_change(sqlite3 *db, void *context) {
    change_t *change = context;
    call_t *c = change->call;
    int64_t me = c->job->identity.user_id;
    if (!still_owner(c->job)) return SQLITE_ABORT;
    change->now = eventora_clock_now(c->clock);
    int rc = eventora_user_by_id(db, me, &c->user);
    if (rc != SQLITE_OK) return rc;
    strcpy(change->actor_name, c->user.full_name);
    if (change->op == RESPOND) return respond_request(change);

    rc = *c->input.username ? eventora_user_by_name(db, c->input.username, &c->user)
                            : eventora_user_by_id(db, c->input.user_id, &c->user);
    if (rc == SQLITE_NOTFOUND) return reject(change, 404, "USER_NOT_FOUND");
    if (rc != SQLITE_OK) return rc;
    if (change->op == SEND) return send_request(change);
    rc = eventora_friend_remove(db, me, c->user.user_id, &change->revoked, &change->revoked_count);
    if (rc == SQLITE_NOTFOUND) return reject(change, 404, "FRIENDSHIP_NOT_FOUND");
    return rc;
}

static bool contact_fields(eventora_frame_t *out, int64_t id, const char *username, const char *name) {
    return number(out, "user_id", id) && eventora_frame_add_field(out, "username", username) &&
           eventora_frame_add_field(out, "full_name", name);
}

static bool presence_fields(eventora_frame_t *out, bool online, int64_t last_seen) {
    return eventora_frame_add_field(out, "online_status", online ? "ONLINE" : "OFFLINE") &&
           number(out, "last_seen", last_seen);
}

static bool notify_change(const change_t *change) {
    call_t *c = change->call;
    const eventora_identity_t *actor = &c->job->identity;
    int code = change->op == REMOVE ? 104 : c->accept ? 102 : 101;
    const char *name = code == 104 ? "PUSH_FRIEND_REMOVED" :
                       code == 102 ? "PUSH_FRIEND_ACC" : "PUSH_FRIEND_REQ";
    eventora_frame_t frame;
    eventora_frame_init(&frame);
    bool ok = eventora_frame_set_push(&frame, code, name) &&
              (code == 104 || number(&frame, "request_id", c->request_id)) &&
              contact_fields(&frame, actor->user_id, actor->username, change->actor_name);
    if (ok && code == 101) {
        ok = eventora_frame_add_field(&frame, "message", c->message) &&
             number(&frame, "created_at", change->now);
    }
    if (ok && code == 102) ok = eventora_frame_add_field(&frame, "online_status", "ONLINE");
    if (ok) ok = eventora_job_push(c->job, &frame, &c->user.user_id, 1);

    for (size_t i = 0; ok && i < change->revoked_count; ++i) {
        const eventora_revoked_t *row = &change->revoked[i];
        if (row->user_id == actor->user_id) continue;
        ok = eventora_frame_set_push(&frame, 114, "PUSH_INVITATION_REVOKED") &&
             number(&frame, "event_id", row->event_id) &&
             eventora_frame_add_field(&frame, "title", row->title) &&
             eventora_frame_add_field(&frame, "reason", "UNFRIENDED") &&
             eventora_job_push(c->job, &frame, &row->user_id, 1);
    }
    eventora_frame_destroy(&frame);
    return ok;
}

static bool change_friendship(call_t *c, operation_t op) {
    change_t change = {.call = c, .op = op};
    int rc = eventora_db_write(c->db, write_change, &change);
    /* Chỉ tạo thông báo sau COMMIT. Từ chối lời mời không báo cho người gửi. */
    bool silent = op == RESPOND && !c->accept;
    bool ok = rc != SQLITE_OK || silent || notify_change(&change);
    free(change.revoked);
    if (change.error) return reply(c, change.error, change.reason);
    if (rc != SQLITE_OK) return database_error(c, rc);
    if (!ok) return false;
    if (silent) return reply(c, 200, "OK");
    if (op == REMOVE) {
        return reply(c, 200, "OK") && number(&c->reply, "revoked_invitations", change.revoked_count);
    }
    if (!reply(c, c->accept ? 200 : 201, c->accept ? "OK" : "CREATED") ||
        !number(&c->reply, "request_id", c->request_id)) return false;
    if (op == SEND) return eventora_frame_add_field(&c->reply, "status", c->accept ? "ACCEPTED" : "PENDING");
    bool online = eventora_session_owner(c->job->sessions, c->user.user_id) != 0;
    return contact_fields(&c->reply, c->user.user_id, c->user.username, c->user.full_name) &&
           presence_fields(&c->reply, online, c->user.last_seen);
}

bool eventora_send_friend_request(call_t *c) {
    return change_friendship(c, SEND);
}

bool eventora_respond_friend_request(call_t *c) {
    return change_friendship(c, RESPOND);
}

bool eventora_unfriend(call_t *c) {
    return change_friendship(c, REMOVE);
}

static int64_t page_offset(const call_t *c) {
    if (c->page - 1 > INT64_MAX / c->page_size) return INT64_MAX;
    return (c->page - 1) * c->page_size;
}

static bool list_header(call_t *c, int64_t total, int64_t count) {
    return reply(c, 200, "OK") && number(&c->reply, "total", total) &&
           number(&c->reply, "page", c->page) && number(&c->reply, "page_size", c->page_size) &&
           number(&c->reply, "count", count);
}

static bool add_item(call_t *c, const eventora_contact_t *person, bool online,
                     const eventora_pending_t *request) {
    eventora_frame_t item;
    eventora_frame_init(&item);
    bool ok = eventora_frame_set_item(&item) &&
              (!request || number(&item, "request_id", request->request_id)) &&
              contact_fields(&item, person->id, person->username, person->full_name);
    if (ok && request) {
        ok = eventora_frame_add_field(&item, "message", request->message) &&
             number(&item, "created_at", request->created_at);
    } else if (ok) {
        ok = presence_fields(&item, online, person->last_seen);
    }
    if (ok) ok = eventora_tx_buf_append_frame(&c->items, &item, EVENTORA_EOL_CRLF) == EVENTORA_TX_OK;
    eventora_frame_destroy(&item);
    return ok;
}

static int compare_id(const void *a, const void *b) {
    int64_t left = *(const int64_t *)a, right = *(const int64_t *)b;
    return (left > right) - (left < right);
}

bool eventora_get_friends(call_t *c) {
    eventora_contact_t *rows = NULL;
    size_t n;
    int rc = eventora_contacts(c->db, c->job->identity.user_id, c->keyword, &rows, &n);
    if (rc != SQLITE_OK) {
        free(rows);
        return database_error(c, rc);
    }
    int64_t ids[EVENTORA_MAX_CLIENTS];
    size_t active = eventora_online_ids(c->job->sessions, ids);
    qsort(ids, active, sizeof(*ids), compare_id);
    /* SQLite đã sắp xếp username. Duyệt nhóm online trước, giữ nguyên thứ tự
     * tên trong mỗi nhóm và chỉ tính vị trí sau khi lọc. */
    int64_t total = 0, count = 0, offset = page_offset(c);
    bool ok = true;
    for (int group = 0; ok && group < (c->online_only ? 1 : 2); ++group) {
        for (size_t i = 0; ok && i < n; ++i) {
            bool online = bsearch(&rows[i].id, ids, active, sizeof(*ids), compare_id) != NULL;
            if (online != (group == 0)) continue;
            if (total++ >= offset && count < c->page_size) {
                ok = add_item(c, &rows[i], online, NULL);
                ++count;
            }
        }
    }
    free(rows);
    return ok && list_header(c, total, count);
}

bool eventora_get_friend_requests(call_t *c) {
    int64_t total, offset = page_offset(c);
    eventora_pending_t *page = calloc((size_t)c->page_size, sizeof(*page));
    if (!page) return false;
    int rc = eventora_pending_page(c->db, c->job->identity.user_id, c->outgoing,
                                   offset, c->page_size, page, &total);
    int64_t count = 0;
    bool ok = true;
    while (rc == SQLITE_OK && ok && count < c->page_size && count < total - offset) {
        ok = add_item(c, &page[count].contact, false, &page[count]);
        ++count;
    }
    free(page);
    return rc == SQLITE_OK ? ok && list_header(c, total, count) : database_error(c, rc);
}
