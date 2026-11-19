#include "eventora/server/account_queries.h"
#include "eventora/common/config.h"

#include <stdlib.h>

/* Chỉ chạy phần đọc và ghi SQLite trong giao dịch. Băm mật khẩu ở ngoài. */
int eventora_db_write(sqlite3 *db, eventora_transaction_fn fn, void *context) {
    for (unsigned attempt = 0; ; ++attempt) {
        int rc = sqlite3_exec(db, "BEGIN IMMEDIATE", NULL, NULL, NULL);
        if (rc == SQLITE_OK) {
            rc = fn(db, context);
            if (rc == SQLITE_OK) {
                rc = sqlite3_exec(db, "COMMIT", NULL, NULL, NULL);
            }
            if (rc != SQLITE_OK && !sqlite3_get_autocommit(db)) {
                sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
            }
        }
        if ((rc & 0xff) != SQLITE_BUSY || attempt >= EVENTORA_SQLITE_MAX_RETRIES) {
            return rc;
        }
    }
}

static int prepare_pair(sqlite3 *db, const char *sql, int64_t a, int64_t b, sqlite3_stmt **stmt) {
    int rc = sqlite3_prepare_v2(db, sql, -1, stmt, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(*stmt, 1, a);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(*stmt, 2, b);
    return rc;
}

int eventora_login_counts(sqlite3 *db, int64_t id, int64_t now, eventora_counts_t *counts) {
    const char *sql =
        "SELECT (SELECT count(*) FROM friendships WHERE addressee_id=?1 AND status='PENDING'),"
        "(SELECT count(*) FROM event_participants p JOIN events e USING(event_id)"
        " WHERE p.user_id=?1 AND p.status='INVITED' AND e.end_time>?2),"
        "(SELECT count(*) FROM event_participants p JOIN events e USING(event_id)"
        " WHERE e.creator_id=?1 AND p.status='REQUEST_PENDING' AND e.end_time>?2)";
    sqlite3_stmt *stmt = NULL;
    int rc = prepare_pair(db, sql, id, now, &stmt);
    if (rc == SQLITE_OK) rc = sqlite3_step(stmt);
    if (rc == SQLITE_ROW) {
        counts->requests = sqlite3_column_int64(stmt, 0);
        counts->invitations = sqlite3_column_int64(stmt, 1);
        counts->joins = sqlite3_column_int64(stmt, 2);
        rc = SQLITE_OK;
    }
    sqlite3_finalize(stmt);
    return rc;
}

int eventora_relation(sqlite3 *db, int64_t viewer, int64_t target, const char **relation,
                      int64_t *request_id) {
    *request_id = 0;
    if (viewer == target) {
        *relation = "SELF";
        return SQLITE_OK;
    }
    const char *sql =
        "SELECT request_id,requester_id,status='ACCEPTED' FROM friendships"
        " WHERE min(requester_id,addressee_id)=min(?1,?2)"
        " AND max(requester_id,addressee_id)=max(?1,?2)";
    sqlite3_stmt *stmt = NULL;
    int rc = prepare_pair(db, sql, viewer, target, &stmt);
    if (rc == SQLITE_OK) rc = sqlite3_step(stmt);
    if (rc == SQLITE_DONE) {
        *relation = "NONE";
        rc = SQLITE_OK;
    } else if (rc == SQLITE_ROW) {
        if (sqlite3_column_int(stmt, 2)) {
            *relation = "FRIEND";
        } else {
            *request_id = sqlite3_column_int64(stmt, 0);
            *relation = sqlite3_column_int64(stmt, 1) == viewer ? "REQUEST_SENT" : "REQUEST_RECEIVED";
        }
        rc = SQLITE_OK;
    }
    sqlite3_finalize(stmt);
    return rc;
}

int eventora_friend_ids(sqlite3 *db, int64_t id, int64_t **ids, size_t *count) {
    const char *sql =
        "SELECT CASE WHEN requester_id=?1 THEN addressee_id ELSE requester_id END"
        " FROM friendships WHERE status='ACCEPTED' AND (requester_id=?1 OR addressee_id=?1)"
        " ORDER BY 1";
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(stmt, 1, id);
    size_t cap = 0;
    *count = 0;
    while (rc == SQLITE_OK && (rc = sqlite3_step(stmt)) == SQLITE_ROW) {
        if (*count == cap) {
            cap = cap ? cap * 2 : 16;
            int64_t *next = realloc(*ids, cap * sizeof(**ids));
            if (!next) {
                rc = SQLITE_NOMEM;
                break;
            }
            *ids = next;
        }
        (*ids)[(*count)++] = sqlite3_column_int64(stmt, 0);
        rc = SQLITE_OK;
    }
    sqlite3_finalize(stmt);
    return rc == SQLITE_DONE ? SQLITE_OK : rc;
}
