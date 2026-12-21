#define _POSIX_C_SOURCE 200809L
#include "eventora/server/storage.h"
#include "eventora/server/peer.h"
#include "test_framework.h"

#include <pthread.h>
#include <stdlib.h>
#include <unistd.h>

static const eventora_user_t sample = {
    .username = "Son_01", .full_name = "Nguyễn Sơn", .bio = "Học mạng\nLớp A",
    .password_hash = {3, 0, 7, [31] = 255}, .salt = {9, 0, 4, [15] = 128},
    .pbkdf2_iterations = EVENTORA_PBKDF2_ITERATIONS, .created_at = 1800000000
};

static int scalar(sqlite3 *db, const char *sql) {
    sqlite3_stmt *stmt = NULL;
    int value = -1;
    if (sqlite3_prepare_v2(db, sql, -1, &stmt, NULL) == SQLITE_OK &&
        sqlite3_step(stmt) == SQLITE_ROW) {
        value = sqlite3_column_int(stmt, 0);
    }
    sqlite3_finalize(stmt);
    return value;
}

static int make_file(char *path) {
    int fd = mkstemp(path);
    return fd < 0 ? -1 : close(fd);
}

EV_TEST(test_schema_and_persistent_users) {
    char path[] = "/tmp/eventora-users-XXXXXX";
    EV_ASSERT_EQ_INT(make_file(path), 0);
    EV_ASSERT_EQ_INT(eventora_db_init(path), SQLITE_OK);
    sqlite3 *db;
    EV_ASSERT_EQ_INT(eventora_db_open(path, &db), SQLITE_OK);
    EV_ASSERT_EQ_INT(scalar(db, "PRAGMA user_version"), 1);
    EV_ASSERT_EQ_INT(scalar(db, "SELECT journal_mode='wal' FROM pragma_journal_mode"), 1);
    EV_ASSERT_EQ_INT(scalar(db, "PRAGMA foreign_keys"), 1);
    EV_ASSERT_EQ_INT(scalar(db, "PRAGMA synchronous"), 1);
    EV_ASSERT_EQ_INT(scalar(db, "PRAGMA busy_timeout"), EVENTORA_SQLITE_BUSY_TIMEOUT_MS);
    EV_ASSERT_EQ_INT(scalar(db, "SELECT count(*) FROM sqlite_schema WHERE type='table' "
                                "AND name NOT LIKE 'sqlite_%'"), 4);
    EV_ASSERT_EQ_INT(scalar(db, "SELECT count(*) FROM sqlite_schema WHERE name LIKE '%session%'"), 0);

    int64_t id = 0;
    EV_ASSERT_EQ_INT(eventora_user_create(db, &sample, &id), SQLITE_OK);
    EV_ASSERT_TRUE(id > 0);
    eventora_user_t user;
    EV_ASSERT_EQ_INT(eventora_user_by_name(db, "son_01", &user), SQLITE_OK);
    EV_ASSERT_EQ_INT(user.user_id, id);
    EV_ASSERT_EQ_STR(user.username, sample.username);
    EV_ASSERT_EQ_STR(user.full_name, sample.full_name);
    EV_ASSERT_EQ_STR(user.bio, sample.bio);
    EV_ASSERT_EQ_STR(user.email, "");
    EV_ASSERT_EQ_INT(scalar(db, "SELECT email IS NULL FROM users"), 1);
    EV_ASSERT_EQ_INT(user.updated_at, sample.created_at);
    EV_ASSERT_EQ_INT(user.failed_login_count, 0);
    EV_ASSERT_EQ_INT(user.locked_until, 0);
    EV_ASSERT_EQ_INT(user.last_seen, 0);
    strcpy(user.username, "SON_01");
    EV_ASSERT_EQ_INT(eventora_user_create(db, &user, NULL), SQLITE_CONSTRAINT_UNIQUE);
    strcpy(user.username, "x!");
    EV_ASSERT_EQ_INT(eventora_user_create(db, &user, NULL), SQLITE_CONSTRAINT_CHECK);
    memset(user.username, 'x', sizeof(user.username));
    EV_ASSERT_EQ_INT(eventora_user_create(db, &user, NULL), SQLITE_TOOBIG);
    strcpy(user.username, sample.username);
    EV_ASSERT_EQ_INT(eventora_user_update_login(db, id, 2, 1800001000), SQLITE_OK);
    EV_ASSERT_EQ_INT(eventora_user_set_last_seen(db, id, 1800000200), SQLITE_OK);
    strcpy(user.full_name, "An O'Neil");
    strcpy(user.email, "an@example.org");
    strcpy(user.bio, "Xin chào'); DROP TABLE users; --");
    user.updated_at = 1800000300;
    EV_ASSERT_EQ_INT(eventora_user_update_profile(db, &user), SQLITE_OK);
    user.password_hash[0] = 17;
    user.salt[0] = 33;
    ++user.pbkdf2_iterations;
    user.updated_at++;
    EV_ASSERT_EQ_INT(eventora_user_update_password(db, &user), SQLITE_OK);
    EV_ASSERT_EQ_INT(eventora_db_close(db), SQLITE_OK);

    EV_ASSERT_EQ_INT(eventora_db_init(path), SQLITE_OK);
    EV_ASSERT_EQ_INT(eventora_db_open(path, &db), SQLITE_OK);
    eventora_user_t saved;
    EV_ASSERT_EQ_INT(eventora_user_by_id(db, id, &saved), SQLITE_OK);
    EV_ASSERT_EQ_STR(saved.username, sample.username);
    EV_ASSERT_EQ_STR(saved.full_name, user.full_name);
    EV_ASSERT_EQ_STR(saved.email, user.email);
    EV_ASSERT_EQ_STR(saved.bio, user.bio);
    EV_ASSERT_EQ_INT(saved.created_at, sample.created_at);
    EV_ASSERT_EQ_INT(saved.updated_at, user.updated_at);
    EV_ASSERT_EQ_INT(saved.pbkdf2_iterations, user.pbkdf2_iterations);
    EV_ASSERT_EQ_INT(memcmp(saved.password_hash, user.password_hash, sizeof(user.password_hash)), 0);
    EV_ASSERT_EQ_INT(memcmp(saved.salt, user.salt, sizeof(user.salt)), 0);
    EV_ASSERT_EQ_INT(saved.failed_login_count, 2);
    EV_ASSERT_EQ_INT(saved.locked_until, 1800001000);
    EV_ASSERT_EQ_INT(saved.last_seen, 1800000200);
    EV_ASSERT_EQ_INT(eventora_user_by_name(db, "' OR 1=1 --", &saved), SQLITE_NOTFOUND);
    EV_ASSERT_EQ_INT(eventora_user_by_id(db, id + 1, &saved), SQLITE_NOTFOUND);
    EV_ASSERT_EQ_INT(eventora_user_set_last_seen(db, id + 1, 42), SQLITE_NOTFOUND);
    EV_ASSERT_EQ_INT(eventora_db_close(db), SQLITE_OK);
    EV_ASSERT_EQ_INT(unlink(path), 0);
}

EV_TEST(test_refuse_incompatible_schema_and_rollback_partial_ddl) {
    char path[] = "/tmp/eventora-schema-XXXXXX";
    EV_ASSERT_EQ_INT(make_file(path), 0);
    sqlite3 *db;
    EV_ASSERT_EQ_INT(eventora_db_init(""), SQLITE_MISUSE);
    EV_ASSERT_EQ_INT(eventora_db_open(path, &db), SQLITE_SCHEMA);
    EV_ASSERT_TRUE(db == NULL);
    EV_ASSERT_EQ_INT(sqlite3_open(path, &db), SQLITE_OK);
    EV_ASSERT_EQ_INT(sqlite3_exec(db, "CREATE TABLE events(x); INSERT INTO events VALUES(9);"
                                 "PRAGMA user_version=77;", NULL, NULL, NULL), SQLITE_OK);
    EV_ASSERT_EQ_INT(eventora_db_init(path), SQLITE_SCHEMA);
    EV_ASSERT_EQ_INT(scalar(db, "PRAGMA user_version"), 77);
    EV_ASSERT_EQ_INT(sqlite3_exec(db, "PRAGMA user_version=0", NULL, NULL, NULL), SQLITE_OK);
    EV_ASSERT_EQ_INT(eventora_db_init(path), SQLITE_ERROR);
    EV_ASSERT_EQ_INT(scalar(db, "PRAGMA user_version"), 0);
    EV_ASSERT_EQ_INT(scalar(db, "SELECT count(*) FROM sqlite_schema WHERE name='users'"), 0);
    EV_ASSERT_EQ_INT(scalar(db, "SELECT x FROM events"), 9);
    EV_ASSERT_EQ_INT(sqlite3_close(db), SQLITE_OK);
    EV_ASSERT_EQ_INT(unlink(path), 0);
    EV_ASSERT_TRUE(eventora_pool_create(1, 1, path, eventora_handle_request) == NULL);
    EV_ASSERT_TRUE(access(path, F_OK) != 0);
}

static int count_busy(void *context, int previous) {
    (void)previous;
    ++*(int *)context;
    return 0;
}

EV_TEST(test_locked_writer_retries) {
    char path[] = "/tmp/eventora-lock-XXXXXX";
    EV_ASSERT_EQ_INT(make_file(path), 0);
    EV_ASSERT_EQ_INT(eventora_db_init(path), SQLITE_OK);
    sqlite3 *a, *b;
    EV_ASSERT_EQ_INT(eventora_db_open(path, &a), SQLITE_OK);
    EV_ASSERT_EQ_INT(eventora_db_open(path, &b), SQLITE_OK);
    EV_ASSERT_EQ_INT(sqlite3_exec(a, "BEGIN IMMEDIATE", NULL, NULL, NULL), SQLITE_OK);
    int attempts = 0;
    EV_ASSERT_EQ_INT(sqlite3_busy_handler(b, count_busy, &attempts), SQLITE_OK);
    EV_ASSERT_EQ_INT(eventora_user_create(b, &sample, NULL), SQLITE_BUSY);
    EV_ASSERT_EQ_INT(attempts, 1 + EVENTORA_SQLITE_MAX_RETRIES);
    EV_ASSERT_EQ_INT(sqlite3_exec(a, "ROLLBACK", NULL, NULL, NULL), SQLITE_OK);
    EV_ASSERT_EQ_INT(eventora_user_create(b, &sample, NULL), SQLITE_OK);
    EV_ASSERT_EQ_INT(scalar(a, "SELECT count(*) FROM users"), 1);
    EV_ASSERT_EQ_INT(eventora_db_close(a), SQLITE_OK);
    EV_ASSERT_EQ_INT(eventora_db_close(b), SQLITE_OK);
    EV_ASSERT_EQ_INT(unlink(path), 0);
}

/* Làm cho cả bốn luồng cùng có việc trước khi thử tạo một tài khoản. */
static pthread_barrier_t start;
static uintptr_t connections[4];
static int results[4];

static void race_insert(eventora_job_t *job, sqlite3 *db) {
    connections[job->slot] = (uintptr_t)db;
    pthread_barrier_wait(&start);
    results[job->slot] = db && scalar(db, "PRAGMA foreign_keys") == 1
                         ? eventora_user_create(db, &sample, NULL) : SQLITE_ERROR;
}

EV_TEST(test_distinct_worker_connections_and_unique_username) {
    char path[] = "/tmp/eventora-pool-XXXXXX";
    EV_ASSERT_EQ_INT(make_file(path), 0);
    EV_ASSERT_EQ_INT(eventora_db_init(path), SQLITE_OK);
    EV_ASSERT_EQ_INT(pthread_barrier_init(&start, NULL, 4), 0);
    eventora_pool_t *pool = eventora_pool_create(2, 2, path, race_insert);
    EV_ASSERT_TRUE(pool != NULL);
    for (size_t i = 0; i < 4; ++i) {
        const char *line = i < 2 ? "REGISTER" : "PING";
        eventora_job_t *job = eventora_job_new(line, strlen(line));
        EV_ASSERT_TRUE(job != NULL);
        job->slot = i;
        EV_ASSERT_TRUE(eventora_pool_submit(pool, job));
    }
    eventora_pool_destroy(pool);
    pthread_barrier_destroy(&start);
    int created = 0;
    for (size_t i = 0; i < 4; ++i) {
        EV_ASSERT_TRUE(results[i] == SQLITE_OK || results[i] == SQLITE_CONSTRAINT_UNIQUE);
        created += results[i] == SQLITE_OK;
        for (size_t j = 0; j < i; ++j) {
            EV_ASSERT_TRUE(connections[i] != connections[j]);
        }
    }
    EV_ASSERT_EQ_INT(created, 1);
    EV_ASSERT_EQ_INT(unlink(path), 0);
}

int main(void) {
    EV_RUN_TEST(test_schema_and_persistent_users);
    EV_RUN_TEST(test_refuse_incompatible_schema_and_rollback_partial_ddl);
    EV_RUN_TEST(test_locked_writer_retries);
    EV_RUN_TEST(test_distinct_worker_connections_and_unique_username);
    EV_TEST_SUMMARY();
}
