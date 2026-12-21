#ifndef EVENTORA_SERVICE_REQUEST_H
#define EVENTORA_SERVICE_REQUEST_H

#include "eventora/server/push.h"
#include "eventora/server/account_queries.h"

#include <inttypes.h>
#include <stdio.h>

typedef struct {
    eventora_job_t *job;
    sqlite3 *db;
    const eventora_clock_t *clock;
    unsigned iterations;
    eventora_frame_t request;
    eventora_frame_t reply;
    eventora_tx_buf_t items;
    int64_t request_id;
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

bool eventora_send_friend_request(call_t *c);
bool eventora_respond_friend_request(call_t *c);
bool eventora_unfriend(call_t *c);
bool eventora_get_friends(call_t *c);
bool eventora_get_friend_requests(call_t *c);

#endif
