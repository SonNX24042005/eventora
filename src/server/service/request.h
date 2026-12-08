#ifndef EVENTORA_SERVICE_REQUEST_H
#define EVENTORA_SERVICE_REQUEST_H

#include "eventora/server/push.h"
#include "eventora/server/account_queries.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

typedef struct {
    eventora_job_t *job;
    sqlite3 *db;
    const eventora_clock_t *clock;
    unsigned iterations;
    eventora_frame_t request;
    eventora_frame_t reply;
    eventora_tx_buf_t items;
    int64_t request_id, event_id;
    char message[200 * 4 + 1];
    char keyword[50 * 4 + 1];
    int64_t page, page_size;
    bool accept, outgoing, online_only;
    eventora_user_t input;
    eventora_user_t user;
    eventora_counts_t counts;
    int64_t *friends;
    size_t friend_count;
    const char *password;
    const char *new_password;
    bool verified;
    bool upgrade;
} call_t;

static inline bool reply(call_t *c, int status, const char *reason) {
    c->job->status = status;
    c->job->reason = reason;
    return eventora_frame_set_response(&c->reply, status, reason);
}

static inline bool number(eventora_frame_t *frame, const char *key, int64_t n) {
    char buf[32];
    snprintf(buf, sizeof(buf), "%" PRId64, n);
    return eventora_frame_add_field(frame, key, buf);
}

static inline bool database_error(call_t *c, int rc) {
    return (rc & 0xff) == SQLITE_BUSY ? reply(c, 503, "SERVER_BUSY")
                                     : reply(c, 500, "INTERNAL_ERROR");
}

static inline bool still_owner(const eventora_job_t *job) {
    return eventora_session_owner(job->sessions, job->identity.user_id) == job->conn_id;
}

static inline bool invalid(call_t *c, const char *key) {
    return reply(c, 400, "INVALID_FIELD") && eventora_frame_add_field(&c->reply, "field", key);
}

static inline bool read_text(const eventora_field_t *f, char *dest, size_t cap, size_t min, size_t max) {
    const char *text;
    size_t len, count;
    eventora_text_trim(f->value, f->value_len, &text, &len);
    if (len >= cap || !eventora_utf8_codepoint_count(text, len, &count) ||
        count < min || count > max) {
        return false;
    }
    memcpy(dest, text, len);
    dest[len] = 0;
    return true;
}

static inline bool read_unsigned(const char *text, int64_t *id) {
    if (!*text) return false;
    int64_t n = 0;
    for (; *text; ++text) {
        int digit = *text - '0';
        if (digit < 0 || digit > 9 || n > (INT64_MAX - digit) / 10) return false;
        n = n * 10 + digit;
    }
    *id = n;
    return true;
}

static inline bool read_id(const char *text, int64_t *id) {
    return read_unsigned(text, id) && *id > 0;
}

static inline int64_t page_offset(const call_t *c) {
    if (c->page - 1 > INT64_MAX / c->page_size) return INT64_MAX;
    return (c->page - 1) * c->page_size;
}

static inline bool list_header(call_t *c, int64_t total, int64_t count) {
    return reply(c, 200, "OK") && number(&c->reply, "total", total) &&
           number(&c->reply, "page", c->page) && number(&c->reply, "page_size", c->page_size) &&
           number(&c->reply, "count", count);
}

bool eventora_dispatch_event(call_t *c);
bool eventora_invite_to_event(call_t *c);
bool eventora_respond_event_invitation(call_t *c);
bool eventora_request_join_event(call_t *c);
bool eventora_decide_join_request(call_t *c);

bool eventora_send_friend_request(call_t *c);
bool eventora_respond_friend_request(call_t *c);
bool eventora_unfriend(call_t *c);
bool eventora_get_friends(call_t *c);
bool eventora_get_friend_requests(call_t *c);

#endif
