#ifndef EVENTORA_SERVER_POOL_H
#define EVENTORA_SERVER_POOL_H

#include "eventora/protocol/protocol.h"
#include "eventora/server/sessions.h"
#include <sqlite3.h>

typedef enum {
    EV_KEEP, EV_LOGIN, EV_LOGOUT, EV_QUIT, EV_ATTEMPT_LIMIT, EV_DISCONNECT
} eventora_action_t;

/* Worker chỉ nhận bản sao lệnh và mã kết nối, không giữ fd hay con trỏ phiên. */
typedef struct eventora_job {
    struct eventora_job *next;
    uint64_t conn_id;
    size_t slot;
    eventora_tx_buf_t reply;
    bool renew_idle;
    eventora_sessions_t *sessions;
    eventora_identity_t identity;
    eventora_action_t action;
    struct eventora_push *pushes;
    struct eventora_push *last_push;
    int64_t last_seen;
    int status;
    const char *reason;
    const char *command;
    char log_username[33];
    size_t len;
    char line[];
} eventora_job_t;

typedef struct eventora_pool eventora_pool_t;
typedef void (*eventora_handler_t)(eventora_job_t *job, sqlite3 *db);

eventora_job_t *eventora_job_new(const char *line, size_t len);
void eventora_job_free(eventora_job_t *job);

/* Mỗi worker sở hữu một kết nối riêng. db_path = NULL cho kiểm thử không dùng SQLite. */
eventora_pool_t *eventora_pool_create(size_t workers, size_t auth_workers,
                                      const char *db_path, eventora_handler_t handle);
int eventora_pool_fd(const eventora_pool_t *pool);
/* Khi thành công, pool nhận quyền sở hữu job cho tới khi collect trả lại. */
bool eventora_pool_submit(eventora_pool_t *pool, eventora_job_t *job);
eventora_job_t *eventora_pool_collect(eventora_pool_t *pool);
void eventora_pool_destroy(eventora_pool_t *pool);

#endif
