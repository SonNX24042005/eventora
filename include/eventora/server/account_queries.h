#ifndef EVENTORA_SERVER_ACCOUNT_QUERIES_H
#define EVENTORA_SERVER_ACCOUNT_QUERIES_H

#include "eventora/server/storage.h"
#include <stddef.h>

typedef struct {
    int64_t requests;
    int64_t invitations;
    int64_t joins;
} eventora_counts_t;

typedef int (*eventora_transaction_fn)(sqlite3 *db, void *context);
int eventora_db_write(sqlite3 *db, eventora_transaction_fn fn, void *context);
int eventora_login_counts(sqlite3 *db, int64_t id, int64_t now, eventora_counts_t *counts);
int eventora_relation(sqlite3 *db, int64_t viewer, int64_t target, const char **relation,
                      int64_t *request_id);
int eventora_friend_ids(sqlite3 *db, int64_t id, int64_t **ids, size_t *count);

#endif
