#define _POSIX_C_SOURCE 200809L
#include "eventora/server/peer.h"
#include "eventora/server/storage.h"
#include "test_framework.h"

#include <stdlib.h>
#include <unistd.h>

#define REGISTER "REGISTER|username= An_01 |password= mật khẩu |full_name= Nguyễn An "
#define LOGIN "LOGIN|username=an_01|password= mật khẩu "
#define LOGIN_OK "200|OK|user_id=1|username=An_01|full_name=Nguyễn An|pending_friend_requests=0" \
                 "|pending_event_invitations=0|pending_join_requests=0"
#define BAD_LOGIN "LOGIN|username=An_01|password=sai"
#define BAD_CHANGE "CHANGE_PASSWORD|old_password=sai|new_password=NewPass#1"
#define LIMIT "\r\n199|PUSH_SESSION_TERMINATED|reason=TOO_MANY_FAILED_ATTEMPTS"

typedef struct {
    sqlite3 *db;
    const char *path;
    eventora_peer_t peer;
    int64_t now;
    unsigned iterations;
    char result[EVENTORA_MAX_FRAME_SIZE];
} fixture_t;

static int64_t fake_time(void *ctx) {
    return *(int64_t *)ctx;
}

/* Chạy trực tiếp bộ xử lý và thu cả phản hồi lẫn 199 nếu phiên bị đóng. */
static const char *request(fixture_t *f, const char *line) {
    eventora_peer_t *peer = &f->peer;
    if (peer->state != EVENTORA_OPEN) return NULL;
    eventora_job_t *job = eventora_job_new(line, strlen(line));
    if (!job) return NULL;
    job->conn_id = peer->conn_id;
    job->identity = peer->identity;
    job->sessions = peer->sessions;
    eventora_clock_t clock = {fake_time, &f->now};
    eventora_handle_request_with_policy(job, f->db, &clock, f->iterations);
    if (job->action == EV_LOGIN) {
        eventora_session_replace(job->sessions, job->identity.user_id, job->conn_id);
    } else if (job->action == EV_LOGOUT || job->action == EV_QUIT) {
        eventora_session_remove(job->sessions, job->identity.user_id, job->conn_id);
    }
    peer->scheduled = true;
    bool ok = eventora_peer_complete(peer, job, 0);
    eventora_job_free(job);
    size_t n;
    const uint8_t *bytes = eventora_tx_buf_peek(&peer->tx, &n);
    if (!ok || n < 2 || n >= sizeof(f->result) || memcmp(bytes + n - 2, "\r\n", 2)) return NULL;
    memcpy(f->result, bytes, n - 2);
    f->result[n - 2] = 0;
    eventora_tx_buf_consume(&peer->tx, n);
    return f->result;
}

static void run_case(void (*test)(fixture_t *)) {
    char path[] = "/tmp/eventora-auth-XXXXXX";
    int fd = mkstemp(path);
    EV_ASSERT_TRUE(fd >= 0);
    close(fd);
    fixture_t f = {.path = path, .now = 1700000000, .iterations = 100};
    EV_ASSERT_EQ_INT(eventora_db_init(path), SQLITE_OK);
    EV_ASSERT_EQ_INT(eventora_db_open(path, &f.db), SQLITE_OK);
    eventora_peer_init(&f.peer, 0, NULL, 1, 0);
    f.peer.sessions = eventora_sessions_create();
    EV_ASSERT_TRUE(f.peer.sessions != NULL);
    test(&f);
    eventora_sessions_destroy(f.peer.sessions);
    eventora_peer_destroy(&f.peer);
    EV_ASSERT_EQ_INT(eventora_db_close(f.db), SQLITE_OK);
    EV_ASSERT_EQ_INT(unlink(path), 0);
}

static void validation_order(fixture_t *f) {
    const char *cases[][2] = {
        {"LOGIN|password=a|password=b", "400|MALFORMED_FRAME"},
        {"UNKNOWN|extra=1", "400|UNKNOWN_COMMAND"},
        {"GET_PROFILE|user_id=0", "401|AUTHENTICATION_REQUIRED"},
        {"UPDATE_PROFILE", "401|AUTHENTICATION_REQUIRED"},
        {"CHANGE_PASSWORD|extra=1", "401|AUTHENTICATION_REQUIRED"},
        {"LOGOUT|extra=1", "401|AUTHENTICATION_REQUIRED"},
        {"REGISTER|extra=1", "400|INVALID_FIELD|field=extra"},
        {"LOGIN|username=x|password=", "400|INVALID_FIELD|field=username"},
        {"LOGIN|username=abc", "400|INVALID_FIELD|field=password"},
        {"REGISTER|username=abc|password=ếếếếếếế", "400|INVALID_FIELD|field=password"},
        {"REGISTER|username=abc|password=abcdefgh\xc2\x85", "400|INVALID_FIELD|field=password"},
        {"REGISTER|username=abc|password=12345678|full_name= ế ", "400|INVALID_FIELD|field=full_name"},
        {REGISTER "|email=a@.vn", "400|INVALID_FIELD|field=email"},
        {REGISTER, "201|CREATED|user_id=1"},
        {"REGISTER|username=AN_01|password=12345678|full_name=An", "409|USERNAME_ALREADY_EXISTS"},
        {"LOGIN|username=abc|password=no", "401|INVALID_CREDENTIALS"},
        {"LOGIN|username=an_01|password=mật khẩu", "401|INVALID_CREDENTIALS"},
        {LOGIN, LOGIN_OK},
        {"LOGIN|x=1", "400|ALREADY_AUTHENTICATED"},
        {"REGISTER", "400|ALREADY_AUTHENTICATED"},
        {"GET_PROFILE|username=abc|user_id=1", "400|INVALID_FIELD|field=username"},
        {"GET_PROFILE|user_id=9223372036854775808", "400|INVALID_FIELD|field=user_id"},
        {"GET_PROFILE|username=xyz", "404|USER_NOT_FOUND"},
        {"UPDATE_PROFILE", "400|NOTHING_TO_UPDATE"},
        {"CHANGE_PASSWORD|old_password=x|new_password=x", "400|INVALID_FIELD|field=new_password"},
        {"QUIT", "200|BYE"}
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(cases[0]); ++i) {
        EV_ASSERT_EQ_STR(request(f, cases[i][0]), cases[i][1]);
    }
    EV_ASSERT_EQ_INT(f->peer.state, EVENTORA_DRAINING);
    EV_ASSERT_EQ_INT(f->peer.identity.failures, 0);
}

static void profile_and_password(fixture_t *f) {
    EV_ASSERT_EQ_STR(request(f, REGISTER), "201|CREATED|user_id=1");
    eventora_user_t initial, current;
    EV_ASSERT_EQ_INT(eventora_user_by_id(f->db, 1, &initial), SQLITE_OK);
    EV_ASSERT_EQ_INT(initial.created_at, f->now);
    EV_ASSERT_EQ_INT(initial.pbkdf2_iterations, 100);
    f->iterations = 200;
    EV_ASSERT_EQ_STR(request(f, BAD_LOGIN), "401|INVALID_CREDENTIALS");
    EV_ASSERT_EQ_STR(request(f, LOGIN), LOGIN_OK);
    EV_ASSERT_EQ_INT(eventora_user_by_id(f->db, 1, &current), SQLITE_OK);
    EV_ASSERT_EQ_INT(current.failed_login_count, 0);
    EV_ASSERT_EQ_INT(current.pbkdf2_iterations, 200);
    EV_ASSERT_TRUE(memcmp(initial.salt, current.salt, sizeof(initial.salt)));
    f->now += 5;
    const char *profile = "200|OK|user_id=1|username=An_01|full_name=Nguyễn An|bio=Hà Nội\\nHuế"
                          "|created_at=1700000000|last_seen=0|relation=SELF|email=|online_status=ONLINE";
    EV_ASSERT_EQ_STR(request(f, "UPDATE_PROFILE|bio= Hà Nội\\nHuế |email= "), profile);
    EV_ASSERT_EQ_STR(request(f, "GET_PROFILE"), profile);
    EV_ASSERT_EQ_STR(request(f, BAD_CHANGE), "403|OLD_PASSWORD_INCORRECT");
    EV_ASSERT_EQ_INT(f->peer.identity.failures, 1);
    EV_ASSERT_EQ_STR(request(f, "CHANGE_PASSWORD|old_password= mật khẩu |new_password= mật khẩu "),
                     "422|PASSWORD_UNCHANGED");
    EV_ASSERT_EQ_STR(request(f, "CHANGE_PASSWORD|old_password= mật khẩu |new_password=NewPass#1"),
                     "200|OK");
    EV_ASSERT_EQ_INT(f->peer.identity.failures, 0);
    EV_ASSERT_EQ_STR(request(f, "LOGOUT"), "200|OK");
    EV_ASSERT_EQ_INT(eventora_user_by_id(f->db, 1, &initial), SQLITE_OK);
    EV_ASSERT_EQ_INT(initial.last_seen, f->now);
    EV_ASSERT_EQ_INT(initial.updated_at, f->now);
    EV_ASSERT_TRUE(memcmp(initial.salt, current.salt, sizeof(initial.salt)));
    EV_ASSERT_EQ_STR(request(f, LOGIN), "401|INVALID_CREDENTIALS");
    EV_ASSERT_EQ_STR(request(f, "LOGIN|username=an_01|password=NewPass#1"), LOGIN_OK);
}

static void lock_expiry(fixture_t *f) {
    EV_ASSERT_EQ_STR(request(f, REGISTER), "201|CREATED|user_id=1");
    for (int i = 0; i < 2; ++i) {
        for (int j = 0; j < 4; ++j) {
            EV_ASSERT_EQ_STR(request(f, BAD_LOGIN), "401|INVALID_CREDENTIALS");
        }
        EV_ASSERT_EQ_STR(request(f, BAD_LOGIN), "401|INVALID_CREDENTIALS" LIMIT);
        EV_ASSERT_EQ_INT(f->peer.state, EVENTORA_DRAINING);
        eventora_sessions_t *sessions = f->peer.sessions;
        eventora_peer_destroy(&f->peer);
        eventora_peer_init(&f->peer, 0, NULL, i + 2, 0);
        f->peer.sessions = sessions;
    }
    EV_ASSERT_EQ_STR(request(f, LOGIN), "403|ACCOUNT_LOCKED|retry_after=900");
    f->now += 899;
    EV_ASSERT_EQ_STR(request(f, BAD_LOGIN), "403|ACCOUNT_LOCKED|retry_after=1");
    EV_ASSERT_EQ_INT(f->peer.identity.failures, 0);
    ++f->now;
    EV_ASSERT_EQ_STR(request(f, LOGIN), LOGIN_OK);
    eventora_user_t user;
    EV_ASSERT_EQ_INT(eventora_user_by_id(f->db, 1, &user), SQLITE_OK);
    EV_ASSERT_EQ_INT(user.locked_until, 0);
    EV_ASSERT_EQ_INT(user.failed_login_count, 0);
    for (int i = 0; i < 4; ++i) {
        EV_ASSERT_EQ_STR(request(f, BAD_CHANGE), "403|OLD_PASSWORD_INCORRECT");
    }
    EV_ASSERT_EQ_STR(request(f, BAD_CHANGE), "403|OLD_PASSWORD_INCORRECT" LIMIT);
    EV_ASSERT_EQ_INT(f->peer.state, EVENTORA_DRAINING);
}

static void failed_writes(fixture_t *f) {
    EV_ASSERT_EQ_STR(request(f, REGISTER), "201|CREATED|user_id=1");
    sqlite3 *other;
    EV_ASSERT_EQ_INT(eventora_db_open(f->path, &other), SQLITE_OK);
    EV_ASSERT_EQ_INT(sqlite3_busy_timeout(f->db, 0), SQLITE_OK);
    EV_ASSERT_EQ_INT(sqlite3_exec(other, "BEGIN IMMEDIATE", NULL, NULL, NULL), SQLITE_OK);
    const char *result = request(f, LOGIN);
    EV_ASSERT_EQ_INT(eventora_db_close(other), SQLITE_OK);
    EV_ASSERT_EQ_STR(result, "503|SERVER_BUSY");
    EV_ASSERT_EQ_INT(f->peer.identity.user_id, 0);
    EV_ASSERT_EQ_STR(request(f, LOGIN), LOGIN_OK);
    /* Mô phỏng lệnh của phiên cũ đến sau khi kết nối 2 đã chiếm phiên. */
    eventora_session_replace(f->peer.sessions, 1, 2);
    EV_ASSERT_EQ_STR(request(f, "UPDATE_PROFILE|full_name=Khác"), "500|INTERNAL_ERROR");
    EV_ASSERT_EQ_STR(request(f, "LOGOUT"), "500|INTERNAL_ERROR");
    eventora_user_t user;
    EV_ASSERT_EQ_INT(eventora_user_by_id(f->db, 1, &user), SQLITE_OK);
    EV_ASSERT_EQ_STR(user.full_name, "Nguyễn An");
    EV_ASSERT_EQ_INT(user.last_seen, 0);
    EV_ASSERT_EQ_INT(eventora_session_owner(f->peer.sessions, 1), 2);
}

EV_TEST(test_validation_order) { run_case(validation_order); }

EV_TEST(test_profile_and_password) { run_case(profile_and_password); }

EV_TEST(test_lock_expiry) { run_case(lock_expiry); }

EV_TEST(test_failed_writes) { run_case(failed_writes); }

int main(void) {
    EV_RUN_TEST(test_validation_order);
    EV_RUN_TEST(test_profile_and_password);
    EV_RUN_TEST(test_lock_expiry);
    EV_RUN_TEST(test_failed_writes);
    EV_TEST_SUMMARY();
}
