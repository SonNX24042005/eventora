#ifndef EVENTORA_SERVER_EVENT_QUERIES_H
#define EVENTORA_SERVER_EVENT_QUERIES_H

#include "eventora/server/storage.h"
#include <stdbool.h>
#include <stddef.h>

typedef struct {
    int64_t id, creator_id, start, end, capacity, created, updated;
    int64_t participants, invited, pending;
    char title[150 * 4 + 1], description[2000 * 4 + 1], location[255 * 4 + 1];
    char visibility[8], creator_name[100 * 4 + 1], relation[16];
} eventora_event_t;

typedef struct {
    int64_t id, invited_by, updated;
    char username[33], full_name[100 * 4 + 1], role[16], status[16], message[200 * 4 + 1];
} eventora_member_t;

typedef struct {
    int64_t viewer, event_id, now, from, to, limit, offset;
    const char *scope, *status;
    bool finished;
    char keyword[100 * 4 + 1];
} eventora_event_filter_t;

typedef struct {
    int64_t *ids;
    size_t count, capacity;
} eventora_recipients_t;

/* Các truy vấn được gọi trong cùng giao dịch đọc hoặc ghi của service. */
int eventora_event_get(sqlite3 *db, int64_t viewer, int64_t id, eventora_event_t *out);
int eventora_events_page(sqlite3 *db, const eventora_event_filter_t *q, int64_t *total,
                         bool (*append)(void *, const eventora_event_t *), void *ctx);
int eventora_members_page(sqlite3 *db, const eventora_event_filter_t *q, int64_t *total,
                          bool (*append)(void *, const eventora_member_t *), void *ctx);
/* Tra theo đúng một trong id và username. NONE là tài khoản chưa có quan hệ
 * với sự kiện, SQLITE_NOTFOUND là không có tài khoản. */
int eventora_member_get(sqlite3 *db, int64_t event_id, int64_t id, const char *username,
                        eventora_member_t *out);
int eventora_member_save(sqlite3 *db, int64_t event_id, const eventora_member_t *member);
int eventora_event_insert(sqlite3 *db, eventora_event_t *row);
int eventora_event_update(sqlite3 *db, const eventora_event_t *row);
int eventora_event_delete(sqlite3 *db, int64_t id);
int eventora_event_cleanup(sqlite3 *db, int64_t id, eventora_recipients_t *rejected,
                           eventora_recipients_t *revoked);
int eventora_event_recipients(sqlite3 *db, int64_t id, eventora_recipients_t *recipients);

#endif
