#include "eventora/server/storage.h"
#include "eventora/common/config.h"

#include <stdbool.h>
#include <stddef.h>

static const unsigned char schema[] = {
#include "schema.inc"
};

static int check_schema(sqlite3 *db, bool initialize) {
    sqlite3_stmt *stmt = NULL;
    int rc = sqlite3_prepare_v2(db, "PRAGMA user_version", -1, &stmt, NULL);
    if (rc != SQLITE_OK) {
        return rc;
    }
    rc = sqlite3_step(stmt);
    int version = rc == SQLITE_ROW ? sqlite3_column_int(stmt, 0) : -1;
    sqlite3_finalize(stmt);
    if (rc != SQLITE_ROW) {
        return rc;
    }
    if (version == 0 && initialize) {
        /* DDL đã bao gồm BEGIN IMMEDIATE, user_version và COMMIT. */
        rc = sqlite3_exec(db, (const char *)schema, NULL, NULL, NULL);
        if (rc != SQLITE_OK) {
            if (!sqlite3_get_autocommit(db)) {
                sqlite3_exec(db, "ROLLBACK", NULL, NULL, NULL);
            }
            return rc;
        }
    } else if (version != 1) {
        return SQLITE_SCHEMA;
    }
    /* Không chấp nhận tệp chỉ có user_version nhưng thiếu bảng người dùng. */
    rc = sqlite3_prepare_v2(db, "SELECT user_id,username,password_hash,salt,pbkdf2_iterations,"
                            "full_name,email,bio,failed_login_count,locked_until,last_seen,"
                            "created_at,updated_at FROM users LIMIT 0", -1, &stmt, NULL);
    sqlite3_finalize(stmt);
    return rc;
}

static int configure(sqlite3 *db, bool initialize) {
    if (sqlite3_db_readonly(db, "main") != 0) {
        return SQLITE_READONLY;
    }
    sqlite3_extended_result_codes(db, 1);
    int rc = sqlite3_busy_timeout(db, EVENTORA_SQLITE_BUSY_TIMEOUT_MS);
    if (rc == SQLITE_OK) {
        rc = check_schema(db, initialize);
    }
    if (rc != SQLITE_OK) {
        return rc;
    }

    /* SQLite có thể giữ nguyên chế độ cũ dù câu PRAGMA chạy thành công. */
    sqlite3_stmt *stmt = NULL;
    const char *sql = initialize ? "PRAGMA journal_mode=WAL" : "PRAGMA journal_mode";
    rc = sqlite3_prepare_v2(db, sql, -1, &stmt, NULL);
    if (rc == SQLITE_OK) {
        rc = sqlite3_step(stmt);
        if (rc == SQLITE_ROW) {
            const char *mode = (const char *)sqlite3_column_text(stmt, 0);
            rc = mode && !sqlite3_stricmp(mode, "wal") ? SQLITE_OK : SQLITE_ERROR;
        }
    }
    sqlite3_finalize(stmt);
    if (rc == SQLITE_OK) {
        rc = sqlite3_exec(db, "PRAGMA foreign_keys=ON; PRAGMA synchronous=NORMAL;",
                          NULL, NULL, NULL);
    }
    return rc;
}

static int open_database(const char *path, bool initialize, sqlite3 **out) {
    *out = NULL;
    if (!path || !*path || sqlite3_libversion_number() < 3037000 || !sqlite3_threadsafe()) {
        return SQLITE_MISUSE;
    }
    sqlite3 *db = NULL;
    int flags = SQLITE_OPEN_READWRITE | (initialize ? SQLITE_OPEN_CREATE : 0);
    int rc = sqlite3_open_v2(path, &db, flags, NULL);
    if (rc == SQLITE_OK) {
        rc = configure(db, initialize);
    }
    if (rc != SQLITE_OK) {
        sqlite3_close(db);
        return rc;
    }
    *out = db;
    return SQLITE_OK;
}

int eventora_db_init(const char *path) {
    sqlite3 *db;
    int rc = open_database(path, true, &db);
    return rc == SQLITE_OK ? eventora_db_close(db) : rc;
}

int eventora_db_open(const char *path, sqlite3 **out) {
    return open_database(path, false, out);
}

int eventora_db_close(sqlite3 *db) {
    int rc = sqlite3_exec(db, "PRAGMA optimize", NULL, NULL, NULL);
    int closed = sqlite3_close(db);
    return closed == SQLITE_OK ? rc : closed;
}
