#include "eventora/server/storage.h"
#include "eventora/common/config.h"

#include <string.h>

/* Mỗi thao tác ghi bên dưới là một câu SQL nguyên tử. Trong giao dịch do bên
 * gọi mở, chuyển SQLITE_BUSY cho bên gọi để thử lại toàn bộ giao dịch. */
static int step(sqlite3_stmt *stmt) {
    sqlite3 *db = sqlite3_db_handle(stmt);
    for (unsigned retry = 0; ; ++retry) {
        int rc = sqlite3_step(stmt);
        if ((rc & 0xff) != SQLITE_BUSY || retry >= EVENTORA_SQLITE_MAX_RETRIES ||
            !sqlite3_get_autocommit(db)) {
            return rc;
        }
        sqlite3_reset(stmt);
    }
}

static int finish_write(sqlite3_stmt *stmt, int rc, int64_t *id) {
    if (rc == SQLITE_OK) {
        rc = step(stmt);
        if (rc == SQLITE_DONE) {
            sqlite3 *db = sqlite3_db_handle(stmt);
            rc = sqlite3_changes(db) ? SQLITE_OK : SQLITE_NOTFOUND;
            if (rc == SQLITE_OK && id) {
                *id = sqlite3_last_insert_rowid(db);
            }
        }
    }
    sqlite3_finalize(stmt);
    return rc;
}

static int bind_text(sqlite3_stmt *stmt, int index, const char *text, size_t cap) {
    const char *end = memchr(text, 0, cap);
    if (!end) {
        return SQLITE_TOOBIG;
    }
    return sqlite3_bind_text(stmt, index, text, (int)(end - text), SQLITE_STATIC);
}

static int bind_profile(sqlite3_stmt *stmt, int index, const eventora_user_t *u) {
    int rc = bind_text(stmt, index, u->full_name, sizeof(u->full_name));
    if (rc == SQLITE_OK) {
        rc = u->email[0] ? bind_text(stmt, index + 1, u->email, sizeof(u->email))
                         : sqlite3_bind_null(stmt, index + 1);
    }
    return rc == SQLITE_OK ? bind_text(stmt, index + 2, u->bio, sizeof(u->bio)) : rc;
}

static int bind_password(sqlite3_stmt *stmt, const eventora_user_t *u) {
    int rc = sqlite3_bind_blob(stmt, 1, u->password_hash, sizeof(u->password_hash), SQLITE_STATIC);
    if (rc == SQLITE_OK) {
        rc = sqlite3_bind_blob(stmt, 2, u->salt, sizeof(u->salt), SQLITE_STATIC);
    }
    return rc == SQLITE_OK ? sqlite3_bind_int64(stmt, 3, u->pbkdf2_iterations) : rc;
}

int eventora_user_create(sqlite3 *db, const eventora_user_t *u, int64_t *id) {
    const char *sql = "INSERT INTO users(password_hash,salt,pbkdf2_iterations,full_name,email,"
                      "bio,username,created_at,updated_at) VALUES(?1,?2,?3,?4,?5,?6,?7,?8,?8)";
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc == SQLITE_OK) rc = bind_password(stmt, u);
    if (rc == SQLITE_OK) rc = bind_profile(stmt, 4, u);
    if (rc == SQLITE_OK) rc = bind_text(stmt, 7, u->username, sizeof(u->username));
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(stmt, 8, u->created_at);
    return finish_write(stmt, rc, id);
}

int eventora_user_update_profile(sqlite3 *db, const eventora_user_t *u) {
    const char *sql = "UPDATE users SET full_name=?1,email=?2,bio=?3,updated_at=?4 WHERE user_id=?5";
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc == SQLITE_OK) rc = bind_profile(stmt, 1, u);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(stmt, 4, u->updated_at);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(stmt, 5, u->user_id);
    return finish_write(stmt, rc, NULL);
}

int eventora_user_update_password(sqlite3 *db, const eventora_user_t *u) {
    const char *sql = "UPDATE users SET password_hash=?1,salt=?2,pbkdf2_iterations=?3,"
                      "updated_at=?4 WHERE user_id=?5";
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc == SQLITE_OK) rc = bind_password(stmt, u);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(stmt, 4, u->updated_at);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(stmt, 5, u->user_id);
    return finish_write(stmt, rc, NULL);
}

int eventora_user_update_login(sqlite3 *db, int64_t id, int64_t failures, int64_t locked_until) {
    const char *sql = "UPDATE users SET failed_login_count=?1,locked_until=?2 WHERE user_id=?3";
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(stmt, 1, failures);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(stmt, 2, locked_until);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(stmt, 3, id);
    return finish_write(stmt, rc, NULL);
}

int eventora_user_set_last_seen(sqlite3 *db, int64_t id, int64_t last_seen) {
    const char *sql = "UPDATE users SET last_seen=?1 WHERE user_id=?2";
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(stmt, 1, last_seen);
    if (rc == SQLITE_OK) rc = sqlite3_bind_int64(stmt, 2, id);
    return finish_write(stmt, rc, NULL);
}

static int read_text(sqlite3_stmt *stmt, int col, char *dst, size_t cap) {
    const unsigned char *text = sqlite3_column_text(stmt, col);
    size_t n = (size_t)sqlite3_column_bytes(stmt, col);
    if (!text || n >= cap || memchr(text, 0, n)) {
        return SQLITE_CORRUPT;
    }
    memcpy(dst, text, n + 1);
    return SQLITE_OK;
}

static int read_user(sqlite3_stmt *stmt, eventora_user_t *u) {
    if (read_text(stmt, 1, u->username, sizeof(u->username)) ||
        read_text(stmt, 5, u->full_name, sizeof(u->full_name)) ||
        (sqlite3_column_type(stmt, 6) != SQLITE_NULL &&
         read_text(stmt, 6, u->email, sizeof(u->email))) ||
        read_text(stmt, 7, u->bio, sizeof(u->bio))) {
        return SQLITE_CORRUPT;
    }
    const void *hash = sqlite3_column_blob(stmt, 2);
    const void *salt = sqlite3_column_blob(stmt, 3);
    if (!hash || !salt || sqlite3_column_bytes(stmt, 2) != sizeof(u->password_hash) ||
        sqlite3_column_bytes(stmt, 3) != sizeof(u->salt)) {
        return SQLITE_CORRUPT;
    }
    u->user_id = sqlite3_column_int64(stmt, 0);
    memcpy(u->password_hash, hash, sizeof(u->password_hash));
    memcpy(u->salt, salt, sizeof(u->salt));
    u->pbkdf2_iterations = sqlite3_column_int64(stmt, 4);
    u->failed_login_count = sqlite3_column_int64(stmt, 8);
    u->locked_until = sqlite3_column_int64(stmt, 9);
    u->last_seen = sqlite3_column_int64(stmt, 10);
    u->created_at = sqlite3_column_int64(stmt, 11);
    u->updated_at = sqlite3_column_int64(stmt, 12);
    return SQLITE_OK;
}

#define USER_SELECT "SELECT user_id,username,password_hash,salt,pbkdf2_iterations,full_name," \
                    "email,bio,failed_login_count,locked_until,last_seen,created_at,updated_at " \
                    "FROM users WHERE "

static int find_user(sqlite3 *db, const char *name, int64_t id, eventora_user_t *out) {
    *out = (eventora_user_t){0};
    sqlite3_stmt *stmt = NULL;
    const char *sql = name ? USER_SELECT "username=?1" : USER_SELECT "user_id=?1";
    int rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc == SQLITE_OK) {
        rc = name ? sqlite3_bind_text(stmt, 1, name, -1, SQLITE_STATIC)
                  : sqlite3_bind_int64(stmt, 1, id);
    }
    if (rc == SQLITE_OK) {
        rc = step(stmt);
        if (rc == SQLITE_ROW) {
            rc = read_user(stmt, out);
        } else if (rc == SQLITE_DONE) {
            rc = SQLITE_NOTFOUND;
        }
    }
    sqlite3_finalize(stmt);
    return rc;
}

int eventora_user_by_id(sqlite3 *db, int64_t id, eventora_user_t *out) {
    return find_user(db, NULL, id, out);
}

int eventora_user_by_name(sqlite3 *db, const char *username, eventora_user_t *out) {
    return find_user(db, username, 0, out);
}
