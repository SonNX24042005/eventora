#ifndef EVENTORA_SERVER_FRIEND_QUERIES_H
#define EVENTORA_SERVER_FRIEND_QUERIES_H

#include "eventora/server/storage.h"

#include <stdbool.h>
#include <stddef.h>

typedef struct {
    int64_t id, last_seen;
    char username[33], full_name[100 * 4 + 1];
} eventora_contact_t;

typedef struct {
    int64_t request_id, created_at;
    eventora_contact_t contact;
    char message[200 * 4 + 1];
} eventora_pending_t;

typedef struct {
    int64_t event_id, user_id;
    char title[150 * 4 + 1];
} eventora_revoked_t;

/* Các thao tác thay đổi quan hệ chạy trong giao dịch của bên gọi. */
int eventora_request_create(sqlite3 *db, int64_t from, int64_t to, const char *message,
                            int64_t now, int64_t *request_id);
int eventora_request_lookup(sqlite3 *db, int64_t request_id, int64_t *from, int64_t *to,
                            bool *accepted);
int eventora_request_decide(sqlite3 *db, int64_t request_id, bool accept, int64_t now);

/* Bên gọi giải phóng các mảng trả về bằng free(), kể cả khi giao dịch bị hủy. */
int eventora_friend_remove(sqlite3 *db, int64_t a, int64_t b,
                           eventora_revoked_t **revoked, size_t *count);
int eventora_contacts(sqlite3 *db, int64_t id, const char *keyword,
                      eventora_contact_t **contacts, size_t *count);
int eventora_pending_page(sqlite3 *db, int64_t id, bool outgoing, int64_t offset,
                          int64_t limit, eventora_pending_t *page, int64_t *total);

#endif
