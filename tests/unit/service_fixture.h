#ifndef EVENTORA_TEST_SERVICE_FIXTURE_H
#define EVENTORA_TEST_SERVICE_FIXTURE_H

#define _POSIX_C_SOURCE 200809L
#include "eventora/server/push.h"
#include "eventora/server/storage.h"
#include "test_framework.h"

#include <stdlib.h>
#include <unistd.h>

enum { GUEST, AN, BINH, CHI, DAT };
static const char *const names[] = {"", "An_01", "Binh", "chi_03", "Dat"};
static const char *const full_names[] = {"", "Nguyễn An", "Trần Bình", "Chi 100%", "Đạt \\ Vũ"};

typedef struct {
    sqlite3 *db;
    const char *path;
    eventora_sessions_t *sessions;
    int64_t now;
} fixture_t;

static int64_t fake_now(void *ctx) {
    return *(int64_t *)ctx;
}

static inline bool execute_sql(fixture_t *f, const char *sql) {
    int rc = sqlite3_exec(f->db, sql, NULL, NULL, NULL);
    if (rc != SQLITE_OK) fprintf(stderr, "SQLite: %s\n", sqlite3_errmsg(f->db));
    return rc == SQLITE_OK;
}

static inline int64_t scalar(fixture_t *f, const char *sql) {
    sqlite3_stmt *stmt = NULL;
    int64_t value = INT64_MIN;
    if (sqlite3_prepare_v2(f->db, sql, -1, &stmt, NULL) == SQLITE_OK &&
        sqlite3_step(stmt) == SQLITE_ROW && sqlite3_column_type(stmt, 0) == SQLITE_INTEGER) {
        value = sqlite3_column_int64(stmt, 0);
    }
    sqlite3_finalize(stmt);
    return value;
}

static bool matches(const eventora_tx_buf_t *tx, const char *expected) {
    size_t n;
    const uint8_t *data = eventora_tx_buf_peek(tx, &n);
    if (!expected && !n) return true;
    if (expected && n == strlen(expected) + 2 && !memcmp(data, expected, n - 2) &&
        !memcmp(data + n - 2, "\r\n", 2)) return true;
    fprintf(stderr, "Nhận [%.*s], kỳ vọng [%s]\n", (int)n, data ? (const char *)data : "",
            expected ? expected : "");
    return false;
}

/* Gọi trực tiếp worker rồi kiểm tra toàn bộ khối phản hồi và từng hộp nhận.
 * Mỗi kết nối dùng mã khác user_id để phát hiện nhầm lẫn khi định tuyến. */
static bool exchange_with_pushes(fixture_t *f, int actor, const char *cmd, const char *expected,
                                 const char *const pushes[DAT + 1]) {
    eventora_job_t *job = eventora_job_new(cmd, strlen(cmd));
    if (!job) return false;
    job->identity.user_id = actor;
    strcpy(job->identity.username, names[actor]);
    job->conn_id = 100 + actor;
    job->sessions = f->sessions;
    eventora_clock_t clock = {fake_now, &f->now};
    eventora_handle_request_with_policy(job, f->db, &clock, 100);
    bool ok = matches(&job->reply, expected) && job->status == atoi(expected) &&
              sqlite3_get_autocommit(f->db);
    if (!pushes && job->pushes) ok = false;
    for (int user = AN; user <= DAT && ok; ++user) {
        eventora_peer_t peer;
        eventora_peer_init(&peer, 0, NULL, 100 + user, user);
        peer.identity.user_id = user;
        peer.sessions = f->sessions;
        ok = eventora_peer_queue_pushes(&peer, job) &&
             matches(&peer.tx, pushes ? pushes[user] : NULL);
        if (!ok) fprintf(stderr, "Sai thông báo cho %s\n", names[user]);
        eventora_peer_destroy(&peer);
    }
    if (!ok) fprintf(stderr, "Người gọi %s, lệnh [%s]\n", names[actor], cmd);
    eventora_job_free(job);
    return ok;
}

static bool exchange(fixture_t *f, int actor, const char *cmd, const char *expected,
                     int recipient, const char *push) {
    const char *pushes[DAT + 1] = {0};
    if (recipient < GUEST || recipient > DAT) return false;
    pushes[recipient] = push;
    return exchange_with_pushes(f, actor, cmd, expected, recipient ? pushes : NULL);
}

#define CHECK_REPLY(f, actor, cmd, expected) \
    EV_ASSERT_TRUE(exchange(f, actor, cmd, expected, 0, NULL))
#define CHECK_PUSH(f, actor, cmd, expected, recipient, push) \
    EV_ASSERT_TRUE(exchange(f, actor, cmd, expected, recipient, push))

static void run_fixture(void (*test)(fixture_t *)) {
    char path[] = "/tmp/eventora-service-XXXXXX";
    int fd = mkstemp(path);
    EV_ASSERT_TRUE(fd >= 0);
    close(fd);
    fixture_t f = {.path = path, .now = 1700000000};
    EV_ASSERT_EQ_INT(eventora_db_init(path), SQLITE_OK);
    EV_ASSERT_EQ_INT(eventora_db_open(path, &f.db), SQLITE_OK);
    f.sessions = eventora_sessions_create();
    EV_ASSERT_TRUE(f.sessions != NULL);
    for (int i = AN; i <= DAT; ++i) {
        eventora_user_t u = {.created_at = 1, .pbkdf2_iterations = 100};
        strcpy(u.username, names[i]);
        strcpy(u.full_name, full_names[i]);
        int64_t id;
        EV_ASSERT_EQ_INT(eventora_user_create(f.db, &u, &id), SQLITE_OK);
        EV_ASSERT_EQ_INT(id, i);
        eventora_session_replace(f.sessions, id, 100 + i);
    }
    test(&f);
    eventora_sessions_destroy(f.sessions);
    EV_ASSERT_EQ_INT(eventora_db_close(f.db), SQLITE_OK);
    EV_ASSERT_EQ_INT(unlink(path), 0);
}

/* Khi một kiểm tra dừng sớm, run_fixture vẫn thu hồi phiên và cơ sở dữ liệu. */
#define SERVICE_TEST(name) \
    static void name##_body(fixture_t *); \
    EV_TEST(name) { run_fixture(name##_body); } \
    static void name##_body(fixture_t *f)

#endif
