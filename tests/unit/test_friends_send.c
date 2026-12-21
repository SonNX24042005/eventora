#include "service_fixture.h"

#define SEND "SEND_FRIEND_REQUEST"
#define PENDING "201|CREATED|request_id=1|status=PENDING"
#define FROM_AN "101|PUSH_FRIEND_REQ|request_id=1|user_id=1|username=An_01|full_name=Nguyễn An"
#define INVALID "400|INVALID_FIELD|field="

SERVICE_TEST(test_send_error_priority) {
    CHECK_REPLY(f, GUEST, SEND "|user_id=2|user_id=3", "400|MALFORMED_FRAME");
    CHECK_REPLY(f, GUEST, SEND "|bad=x", "401|AUTHENTICATION_REQUIRED");
    const char *cases[][2] = {
        {SEND "|bad=x", INVALID "bad"},
        {SEND, INVALID "user_id"},
        {SEND "|user_id=1|username=An_01", INVALID "username"},
        {SEND "|user_id=0", INVALID "user_id"},
        {SEND "|user_id=+2", INVALID "user_id"},
        {SEND "|user_id=9223372036854775808", INVALID "user_id"},
        {SEND "|username=A!", INVALID "username"},
        {SEND "|username=An_01|message=a\\nb", INVALID "message"},
        {SEND "|user_id=99|message=a\\tb", INVALID "message"},
        {SEND "|username= an_01 ", "400|CANNOT_TARGET_SELF"},
        {SEND "|user_id=1", "400|CANNOT_TARGET_SELF"},
        {SEND "|username=missing", "404|USER_NOT_FOUND"},
        {SEND "|user_id=9223372036854775807", "404|USER_NOT_FOUND"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        CHECK_REPLY(f, AN, cases[i][0], cases[i][1]);
    }
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM friendships"), 0);
}

SERVICE_TEST(test_all_pair_states) {
    CHECK_PUSH(f, AN, SEND "|username= bINh |message=  Chào \\| Bình \\\\ nhé  ", PENDING, BINH,
               FROM_AN "|message=Chào \\| Bình \\\\ nhé|created_at=1700000000");
    CHECK_REPLY(f, AN, SEND "|user_id=2|message=khác", "409|FRIEND_REQUEST_PENDING");
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM friendships WHERE requester_id=1 AND addressee_id=2"
                               " AND message='Chào | Bình \\ nhé' AND status='PENDING'"
                               " AND created_at=1700000000 AND updated_at=created_at"), 1);
    f->now += 25;
    CHECK_PUSH(f, BINH, SEND "|user_id=1", "200|OK|request_id=1|status=ACCEPTED", AN,
               "102|PUSH_FRIEND_ACC|request_id=1|user_id=2|username=Binh|full_name=Trần Bình"
               "|online_status=ONLINE");
    CHECK_REPLY(f, AN, SEND "|username=Binh", "409|ALREADY_FRIENDS");
    CHECK_REPLY(f, BINH, SEND "|user_id=1", "409|ALREADY_FRIENDS");
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM friendships"), 1);
    EV_ASSERT_EQ_INT(scalar(f, "SELECT updated_at FROM friendships WHERE request_id=1"
                               " AND requester_id=1 AND status='ACCEPTED' AND created_at=1700000000"),
                     f->now);
}

SERVICE_TEST(test_unicode_message_limits) {
    char message[200 * (sizeof("ế") - 1) + 1] = {0}, cmd[800], push[900];
    for (int i = 0; i < 200; ++i) strcat(message, "ế");
    snprintf(cmd, sizeof(cmd), SEND "|user_id=2|message=%sế", message);
    CHECK_REPLY(f, AN, cmd, INVALID "message");
    snprintf(cmd, sizeof(cmd), SEND "|user_id=2|message= %s ", message);
    snprintf(push, sizeof(push), FROM_AN "|message=%s|created_at=1700000000", message);
    CHECK_PUSH(f, AN, cmd, PENDING, BINH, push);
    EV_ASSERT_EQ_INT(scalar(f, "SELECT length(message) FROM friendships"), 200);
    CHECK_REPLY(f, AN, SEND "|user_id=2|message=x\\ry", INVALID "message");
}

SERVICE_TEST(test_offline_recipient_and_empty_message) {
    eventora_session_remove(f->sessions, BINH, 102);
    CHECK_PUSH(f, AN, SEND "|user_id=2|message=  ", PENDING, BINH, NULL);
    eventora_session_replace(f->sessions, BINH, 102);
    CHECK_REPLY(f, BINH, "GET_FRIEND_REQUESTS",
                "200|OK|total=1|page=1|page_size=20|count=1\r\n"
                "ITEM|request_id=1|user_id=1|username=An_01|full_name=Nguyễn An"
                "|message=|created_at=1700000000");
}

SERVICE_TEST(test_busy_and_replaced_session) {
    sqlite3 *writer;
    EV_ASSERT_EQ_INT(eventora_db_open(f->path, &writer), SQLITE_OK);
    EV_ASSERT_EQ_INT(sqlite3_busy_timeout(f->db, 0), SQLITE_OK);
    EV_ASSERT_EQ_INT(sqlite3_exec(writer, "BEGIN IMMEDIATE", NULL, NULL, NULL), SQLITE_OK);
    bool busy = exchange(f, AN, SEND "|user_id=2", "503|SERVER_BUSY", 0, NULL);
    EV_ASSERT_EQ_INT(eventora_db_close(writer), SQLITE_OK);
    EV_ASSERT_TRUE(busy);
    eventora_session_replace(f->sessions, AN, 900);
    CHECK_REPLY(f, AN, SEND "|user_id=2", "500|INTERNAL_ERROR");
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM friendships"), 0);
    eventora_session_replace(f->sessions, AN, 101);
    CHECK_PUSH(f, AN, SEND "|user_id=2", PENDING, BINH, FROM_AN "|message=|created_at=1700000000");
}

int main(void) {
    EV_RUN_TEST(test_send_error_priority);
    EV_RUN_TEST(test_all_pair_states);
    EV_RUN_TEST(test_unicode_message_limits);
    EV_RUN_TEST(test_offline_recipient_and_empty_message);
    EV_RUN_TEST(test_busy_and_replaced_session);
    EV_TEST_SUMMARY();
}
