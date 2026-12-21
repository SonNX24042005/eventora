#include "service_fixture.h"

#define REMOVE "UNFRIEND"
#define ACCEPTED "INSERT INTO friendships(requester_id,addressee_id,status,created_at,updated_at)" \
                 " VALUES(2,1,'ACCEPTED',1,1);"
#define REMOVED "104|PUSH_FRIEND_REMOVED|user_id=1|username=An_01|full_name=Nguyễn An"

static const char events[] =
    "INSERT INTO events(creator_id,title,location,start_time,end_time,visibility,created_at,updated_at)"
    " VALUES(1,'Họp | nhóm','Huế',2000000000,2000001800,'PUBLIC',1,1),"
    " (2,'Gặp mặt','Huế',2000000000,2000001800,'PUBLIC',1,1),"
    " (3,'Đá bóng','Huế',2000000000,2000001800,'PUBLIC',1,1);"
    "INSERT INTO event_participants(event_id,user_id,role,status,invited_by,created_at,updated_at)"
    " VALUES(1,2,'PARTICIPANT','INVITED',1,1,1),"
    " (2,1,'PARTICIPANT','INVITED',2,1,1),"
    " (1,3,'PARTICIPANT','INVITED',1,1,1),"
    " (2,3,'PARTICIPANT','INVITED',2,1,1),"
    " (3,1,'PARTICIPANT','REQUEST_PENDING',2,1,1),"
    " (3,2,'PARTICIPANT','ACCEPTED',1,1,1);";

SERVICE_TEST(test_remove_error_priority) {
    CHECK_REPLY(f, GUEST, REMOVE, "401|AUTHENTICATION_REQUIRED");
    CHECK_REPLY(f, AN, REMOVE, "400|INVALID_FIELD|field=user_id");
    CHECK_REPLY(f, AN, REMOVE "|user_id=1|username=Binh", "400|INVALID_FIELD|field=username");
    CHECK_REPLY(f, AN, REMOVE "|username=abc|message=h", "400|INVALID_FIELD|field=message");
    CHECK_REPLY(f, AN, REMOVE "|user_id= 2", "400|INVALID_FIELD|field=user_id");
    CHECK_REPLY(f, AN, REMOVE "|username= AN_01 ", "400|CANNOT_TARGET_SELF");
    CHECK_REPLY(f, AN, REMOVE "|user_id=1", "400|CANNOT_TARGET_SELF");
    CHECK_REPLY(f, AN, REMOVE "|username=NoSuchUser", "404|USER_NOT_FOUND");
    CHECK_REPLY(f, AN, REMOVE "|user_id=2", "404|FRIENDSHIP_NOT_FOUND");
    EV_ASSERT_TRUE(execute_sql(f, "INSERT INTO friendships(requester_id,addressee_id,status,created_at,"
                                  "updated_at) VALUES(1,2,'PENDING',1,1)"));
    CHECK_REPLY(f, AN, REMOVE "|user_id=2", "404|FRIENDSHIP_NOT_FOUND");
    CHECK_REPLY(f, BINH, REMOVE "|username=An_01", "404|FRIENDSHIP_NOT_FOUND");
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM friendships WHERE status='PENDING'"), 1);
}

SERVICE_TEST(test_remove_without_invites) {
    EV_ASSERT_TRUE(execute_sql(f, ACCEPTED));
    CHECK_PUSH(f, AN, REMOVE "|username= bInh ", "200|OK|revoked_invitations=0", BINH, REMOVED);
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM friendships"), 0);
    CHECK_REPLY(f, BINH, REMOVE "|user_id=1", "404|FRIENDSHIP_NOT_FOUND");
    CHECK_REPLY(f, AN, "GET_FRIENDS", "200|OK|total=0|page=1|page_size=20|count=0");
    CHECK_REPLY(f, BINH, "GET_FRIENDS", "200|OK|total=0|page=1|page_size=20|count=0");
}

SERVICE_TEST(test_revoke_only_pending_between_pair) {
    EV_ASSERT_TRUE(execute_sql(f, ACCEPTED));
    EV_ASSERT_TRUE(execute_sql(f, events));
    CHECK_PUSH(f, AN, REMOVE "|user_id=2", "200|OK|revoked_invitations=2", BINH,
               REMOVED "\r\n114|PUSH_INVITATION_REVOKED|event_id=1|title=Họp \\| nhóm|reason=UNFRIENDED");
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM friendships"), 0);
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM event_participants"), 4);
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM event_participants"
                               " WHERE user_id=3 AND status='INVITED'"), 2);
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM event_participants WHERE event_id=3 AND"
                               " ((user_id=1 AND status='REQUEST_PENDING') OR"
                               " (user_id=2 AND status='ACCEPTED'))"), 2);
}

SERVICE_TEST(test_revoke_with_offline_friend) {
    EV_ASSERT_TRUE(execute_sql(f, ACCEPTED));
    EV_ASSERT_TRUE(execute_sql(f, events));
    eventora_session_remove(f->sessions, AN, 101);
    CHECK_PUSH(f, BINH, REMOVE "|username=An_01", "200|OK|revoked_invitations=2", AN, NULL);
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM friendships"), 0);
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM event_participants WHERE status='INVITED'"), 2);
}

SERVICE_TEST(test_unfriend_and_revocations_rollback_together) {
    EV_ASSERT_TRUE(execute_sql(f, ACCEPTED));
    EV_ASSERT_TRUE(execute_sql(f, events));
    EV_ASSERT_TRUE(execute_sql(f, "CREATE TRIGGER stop_revoke AFTER DELETE ON event_participants"
                                  " BEGIN SELECT RAISE(ABORT,'test'); END"));
    CHECK_REPLY(f, AN, REMOVE "|user_id=2", "500|INTERNAL_ERROR");
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM friendships WHERE status='ACCEPTED'"), 1);
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM event_participants WHERE status='INVITED'"), 4);
}

int main(void) {
    EV_RUN_TEST(test_remove_error_priority);
    EV_RUN_TEST(test_remove_without_invites);
    EV_RUN_TEST(test_revoke_only_pending_between_pair);
    EV_RUN_TEST(test_revoke_with_offline_friend);
    EV_RUN_TEST(test_unfriend_and_revocations_rollback_together);
    EV_TEST_SUMMARY();
}
