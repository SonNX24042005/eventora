#include "service_fixture.h"

#define RESPOND "RESPOND_FRIEND_REQUEST"
#define ACCEPT RESPOND "|request_id=1|action=ACCEPT"
#define REJECT RESPOND "|request_id=1|action=REJECT"
#define SEED "INSERT INTO friendships(requester_id,addressee_id,status,created_at,updated_at)" \
             " VALUES(1,2,'PENDING',1,1)"
#define ACCEPTED "200|OK|request_id=1|user_id=1|username=An_01|full_name=Nguyễn An|online_status="

SERVICE_TEST(test_response_error_priority) {
    CHECK_REPLY(f, GUEST, RESPOND "|action=INVALID", "401|AUTHENTICATION_REQUIRED");
    CHECK_REPLY(f, BINH, RESPOND, "400|INVALID_FIELD|field=request_id");
    CHECK_REPLY(f, BINH, RESPOND "|request_id=-1|action=X", "400|INVALID_FIELD|field=request_id");
    CHECK_REPLY(f, BINH, RESPOND "|request_id=0", "400|INVALID_FIELD|field=request_id");
    CHECK_REPLY(f, BINH, RESPOND "|request_id=1", "400|INVALID_FIELD|field=action");
    CHECK_REPLY(f, BINH, RESPOND "|request_id=1|action=accept", "400|INVALID_FIELD|field=action");
    CHECK_REPLY(f, BINH, ACCEPT "|user_id=2", "400|INVALID_FIELD|field=user_id");
    CHECK_REPLY(f, BINH, ACCEPT, "404|FRIEND_REQUEST_NOT_FOUND");
    EV_ASSERT_TRUE(execute_sql(f, SEED));
    CHECK_REPLY(f, AN, ACCEPT, "403|NOT_REQUEST_ADDRESSEE");
    CHECK_REPLY(f, CHI, REJECT, "403|NOT_REQUEST_ADDRESSEE");
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM friendships WHERE status='PENDING'"), 1);
}

SERVICE_TEST(test_only_addressee_can_accept_once) {
    EV_ASSERT_TRUE(execute_sql(f, SEED));
    CHECK_PUSH(f, BINH, ACCEPT, ACCEPTED "ONLINE|last_seen=0", AN,
               "102|PUSH_FRIEND_ACC|request_id=1|user_id=2|username=Binh|full_name=Trần Bình"
               "|online_status=ONLINE");
    CHECK_REPLY(f, AN, REJECT, "403|NOT_REQUEST_ADDRESSEE");
    CHECK_REPLY(f, CHI, ACCEPT, "403|NOT_REQUEST_ADDRESSEE");
    CHECK_REPLY(f, BINH, ACCEPT, "409|REQUEST_ALREADY_PROCESSED");
    CHECK_REPLY(f, BINH, REJECT, "409|REQUEST_ALREADY_PROCESSED");
    EV_ASSERT_EQ_INT(scalar(f, "SELECT updated_at FROM friendships WHERE status='ACCEPTED'"), f->now);
}

SERVICE_TEST(test_accept_when_sender_offline) {
    EV_ASSERT_TRUE(execute_sql(f, SEED));
    eventora_session_remove(f->sessions, AN, 101);
    EV_ASSERT_EQ_INT(eventora_user_set_last_seen(f->db, AN, 123), SQLITE_OK);
    CHECK_PUSH(f, BINH, ACCEPT, ACCEPTED "OFFLINE|last_seen=123", AN, NULL);
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM friendships WHERE status='ACCEPTED'"), 1);
}

SERVICE_TEST(test_reject_silently_and_resend) {
    EV_ASSERT_TRUE(execute_sql(f, SEED));
    CHECK_REPLY(f, BINH, REJECT, "200|OK");
    CHECK_REPLY(f, BINH, ACCEPT, "404|FRIEND_REQUEST_NOT_FOUND");
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM friendships"), 0);
    CHECK_PUSH(f, AN, "SEND_FRIEND_REQUEST|user_id=2", "201|CREATED|request_id=2|status=PENDING", BINH,
               "101|PUSH_FRIEND_REQ|request_id=2|user_id=1|username=An_01|full_name=Nguyễn An"
               "|message=|created_at=1700000000");
    CHECK_REPLY(f, BINH, REJECT, "404|FRIEND_REQUEST_NOT_FOUND");
    EV_ASSERT_EQ_INT(scalar(f, "SELECT request_id FROM friendships"), 2);
}

SERVICE_TEST(test_rollback_on_accept_failure) {
    EV_ASSERT_TRUE(execute_sql(f, SEED "; CREATE TRIGGER stop_accept AFTER UPDATE ON friendships"
                                  " BEGIN SELECT RAISE(ABORT,'test'); END"));
    CHECK_REPLY(f, BINH, ACCEPT, "500|INTERNAL_ERROR");
    EV_ASSERT_EQ_INT(scalar(f, "SELECT updated_at FROM friendships WHERE status='PENDING'"), 1);
}

int main(void) {
    EV_RUN_TEST(test_response_error_priority);
    EV_RUN_TEST(test_only_addressee_can_accept_once);
    EV_RUN_TEST(test_accept_when_sender_offline);
    EV_RUN_TEST(test_reject_silently_and_resend);
    EV_RUN_TEST(test_rollback_on_accept_failure);
    EV_TEST_SUMMARY();
}
