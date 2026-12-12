#include "service_fixture.h"

#define INVITE "INVITE_TO_EVENT|event_id=1"
#define RESPOND "RESPOND_EVENT_INVITATION|event_id=1"
#define REQUEST "REQUEST_JOIN_EVENT|event_id=1"
#define DECIDE "DECIDE_JOIN_REQUEST|event_id=1"
#define INVALID "400|INVALID_FIELD|field="
#define HIDDEN "404|EVENT_NOT_FOUND"
#define FULL "409|EVENT_CAPACITY_REACHED"
#define FINISHED "409|EVENT_ALREADY_FINISHED"
#define EVENT "|event_id=1|title=Học \\| TCP"
#define FROM_AN "110|PUSH_EVENT_INVITE" EVENT "|start_time=1700000100" \
                "|inviter_id=1|inviter_name=Nguyễn An|pre_approved=1"
#define FROM_BINH "110|PUSH_EVENT_INVITE" EVENT "|start_time=1700000100" \
                  "|inviter_id=2|inviter_name=Trần Bình|pre_approved=0"
#define ASK_CHI "111|PUSH_JOIN_REQ" EVENT "|requester_id=3|username=chi_03|full_name=Chi 100%|message="
#define ANSWER_CHI "113|PUSH_INVITATION_RESPONDED" EVENT "|user_id=3|username=chi_03|full_name=Chi 100%|result="
#define APPROVED "112|PUSH_JOIN_DECIDED" EVENT "|result=ACCEPTED"
#define INVITED "201|CREATED|event_id=1|user_id=3|status=INVITED"
#define PENDING "201|CREATED|event_id=1|status=REQUEST_PENDING"
#define JOINED "200|OK|event_id=1|status=ACCEPTED"
#define INVITE_CHI INVITE "|user_id=3"
#define APPROVE_CHI DECIDE "|username=CHI_03|action=ACCEPT"
#define CHI_ACCEPTED "200|OK|event_id=1|user_id=3|status=ACCEPTED"
#define CHI_ROW "SELECT count(*) FROM event_participants WHERE event_id=1 AND user_id=3"
#define SETUP() EV_ASSERT_TRUE(execute_sql(f, \
    "INSERT INTO events(creator_id,title,location,start_time,end_time,visibility,created_at,updated_at)" \
    " VALUES(1,'Học | TCP','Phòng B1',1700000100,1700001000,'PUBLIC',1,1);" \
    "INSERT INTO event_participants(event_id,user_id,role,status,created_at,updated_at)" \
    " VALUES(1,1,'ORGANIZER','ACCEPTED',1,1),(1,2,'PARTICIPANT','ACCEPTED',1,1);" \
    "INSERT INTO friendships(requester_id,addressee_id,status,created_at,updated_at)" \
    " VALUES(3,1,'ACCEPTED',1,1),(2,3,'ACCEPTED',1,1),(1,4,'PENDING',1,1)"))

SERVICE_TEST(test_fields_and_targets) {
    const char *commands[] = {INVITE, RESPOND, REQUEST, DECIDE};
    for (size_t i = 0; i < sizeof(commands) / sizeof(*commands); ++i) {
        CHECK_REPLY(f, GUEST, commands[i], "401|AUTHENTICATION_REQUIRED");
    }
    const char *invalid[][2] = {
        {"INVITE_TO_EVENT", "event_id"}, {INVITE, "user_id"},
        {INVITE "|user_id=2|username=Binh", "username"}, {INVITE "|username=a-", "username"},
        {INVITE "|user_id=+1", "user_id"}, {RESPOND, "action"}, {RESPOND "|action=accept", "action"},
        {RESPOND "|action=ACCEPT|user_id=1", "user_id"}, {"REQUEST_JOIN_EVENT|event_id=0", "event_id"},
        {"REQUEST_JOIN_EVENT|event_id=9223372036854775808", "event_id"},
        {REQUEST "|message=a\\nb", "message"}, {REQUEST "|message=x\\ty", "message"},
        {DECIDE "|user_id=3", "action"}, {DECIDE "|action=ACCEPT", "user_id"},
        {DECIDE "|action=REJECT|username=Chi|user_id=1", "username"},
        {DECIDE "|action=APPROVE|user_id=1", "action"}
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        char expected[80];
        snprintf(expected, sizeof(expected), INVALID "%s", invalid[i][1]);
        CHECK_REPLY(f, AN, invalid[i][0], expected);
    }
    CHECK_REPLY(f, AN, INVITE "|user_id=1", "400|CANNOT_TARGET_SELF");
    CHECK_REPLY(f, AN, INVITE "|username= an_01 ", "400|CANNOT_TARGET_SELF");
    CHECK_REPLY(f, AN, INVITE "|user_id=99", HIDDEN);
    CHECK_REPLY(f, AN, DECIDE "|username=missing|action=ACCEPT", HIDDEN);
    CHECK_REPLY(f, AN, RESPOND "|action=ACCEPT", HIDDEN);
    CHECK_REPLY(f, AN, REQUEST, HIDDEN);
}

SERVICE_TEST(test_access_and_error_priority) {
    SETUP();
    CHECK_REPLY(f, DAT, INVITE "|user_id=99", "404|USER_NOT_FOUND");
    CHECK_REPLY(f, DAT, DECIDE "|action=ACCEPT|username=missing", "404|USER_NOT_FOUND");
    CHECK_REPLY(f, BINH, DECIDE "|action=REJECT|user_id=3", "403|NOT_EVENT_ORGANIZER");
    CHECK_REPLY(f, AN, DECIDE "|action=REJECT|user_id=1", "404|JOIN_REQUEST_NOT_FOUND");
    CHECK_REPLY(f, DAT, INVITE "|user_id=3", "403|NOT_AUTHORIZED_TO_INVITE");
    CHECK_REPLY(f, AN, INVITE "|user_id=4", "403|NOT_FRIENDS");
    CHECK_REPLY(f, AN, REQUEST, "409|ALREADY_MEMBER");
    CHECK_REPLY(f, BINH, REQUEST, "409|ALREADY_MEMBER");
    CHECK_PUSH(f, AN, INVITE "|username= CHI_03 ", INVITED, CHI, FROM_AN);
    CHECK_REPLY(f, CHI, INVITE "|user_id=2", "403|NOT_AUTHORIZED_TO_INVITE");
    f->now = 1700001000;
    CHECK_REPLY(f, AN, INVITE "|user_id=4", "403|NOT_FRIENDS");
    CHECK_REPLY(f, AN, INVITE "|user_id=3", FINISHED);
    CHECK_REPLY(f, AN, DECIDE "|action=ACCEPT|user_id=3", "404|JOIN_REQUEST_NOT_FOUND");
    CHECK_REPLY(f, BINH, RESPOND "|action=ACCEPT", "404|INVITATION_NOT_FOUND");
    CHECK_REPLY(f, CHI, RESPOND "|action=REJECT", FINISHED);
    CHECK_REPLY(f, BINH, REQUEST, FINISHED);
}

SERVICE_TEST(test_private_event) {
    SETUP();
    EV_ASSERT_TRUE(execute_sql(f, "UPDATE events SET visibility='PRIVATE'"));
    CHECK_REPLY(f, CHI, REQUEST, HIDDEN);
    CHECK_REPLY(f, CHI, RESPOND "|action=ACCEPT", HIDDEN);
    CHECK_REPLY(f, CHI, INVITE "|user_id=99", HIDDEN);
    CHECK_REPLY(f, CHI, DECIDE "|user_id=99|action=REJECT", HIDDEN);
    CHECK_REPLY(f, BINH, INVITE "|user_id=3", "403|NOT_AUTHORIZED_TO_INVITE");
    CHECK_PUSH(f, AN, INVITE "|user_id=3", INVITED, CHI, FROM_AN);
    CHECK_PUSH(f, CHI, RESPOND "|action=REJECT", "200|OK|event_id=1|status=DECLINED",
               AN, ANSWER_CHI "DECLINED");
    CHECK_REPLY(f, CHI, REQUEST, HIDDEN);
    CHECK_PUSH(f, AN, INVITE "|user_id=3", INVITED, CHI, FROM_AN);
    CHECK_PUSH(f, CHI, REQUEST, JOINED, AN, ANSWER_CHI "ACCEPTED");
    CHECK_REPLY(f, CHI, REQUEST, "409|ALREADY_MEMBER");
    CHECK_REPLY(f, CHI, RESPOND "|action=ACCEPT", "404|INVITATION_NOT_FOUND");
}

SERVICE_TEST(test_owner_upgrades_referral) {
    SETUP();
    CHECK_PUSH(f, BINH, INVITE_CHI, INVITED, CHI, FROM_BINH);
    ++f->now;
    CHECK_REPLY(f, BINH, INVITE_CHI, "409|INVITATION_PENDING");
    EV_ASSERT_EQ_INT(scalar(f, CHI_ROW " AND invited_by=2 AND updated_at=1700000000"), 1);

    CHECK_PUSH(f, AN, INVITE_CHI, INVITED, CHI, FROM_AN);
    ++f->now;
    CHECK_REPLY(f, AN, INVITE_CHI, "409|INVITATION_PENDING");
    CHECK_REPLY(f, BINH, INVITE_CHI, "409|INVITATION_PENDING");
    EV_ASSERT_EQ_INT(scalar(f, CHI_ROW " AND status='INVITED' AND invited_by=1"
                               " AND created_at=1700000000 AND updated_at=1700000001"), 1);
    /* Sau khi nâng cấp, chỉ An nhận phản hồi và Chi được vào ngay. */
    CHECK_PUSH(f, CHI, RESPOND "|action=ACCEPT", JOINED, AN, ANSWER_CHI "ACCEPTED");
    CHECK_REPLY(f, AN, INVITE_CHI, "409|ALREADY_MEMBER");
    CHECK_REPLY(f, BINH, INVITE_CHI, "409|ALREADY_MEMBER");
    CHECK_REPLY(f, CHI, RESPOND "|action=REJECT", "404|INVITATION_NOT_FOUND");
    EV_ASSERT_EQ_INT(scalar(f, CHI_ROW " AND status='ACCEPTED' AND invited_by=1"), 1);
}

SERVICE_TEST(test_referral_needs_approval) {
    SETUP();
    CHECK_PUSH(f, BINH, INVITE_CHI, INVITED, CHI, FROM_BINH);
    const char *const pushes[DAT + 1] = {
        [AN] = ASK_CHI "|referred_by=2",
        [BINH] = ANSWER_CHI "PENDING_APPROVAL"
    };
    EV_ASSERT_TRUE(exchange_with_pushes(f, CHI, RESPOND "|action=ACCEPT",
                                        "200|OK|event_id=1|status=REQUEST_PENDING", pushes));
    EV_ASSERT_EQ_INT(scalar(f, CHI_ROW " AND status='REQUEST_PENDING' AND invited_by=2 AND message=''"), 1);
    CHECK_REPLY(f, CHI, RESPOND "|action=ACCEPT", "404|INVITATION_NOT_FOUND");
    CHECK_REPLY(f, BINH, INVITE_CHI, "409|JOIN_REQUEST_PENDING");
    CHECK_REPLY(f, BINH, APPROVE_CHI, "403|NOT_EVENT_ORGANIZER");
    CHECK_PUSH(f, AN, APPROVE_CHI, CHI_ACCEPTED, CHI, APPROVED);
    CHECK_REPLY(f, AN, DECIDE "|user_id=3|action=REJECT", "404|JOIN_REQUEST_NOT_FOUND");
    EV_ASSERT_EQ_INT(scalar(f, CHI_ROW " AND status='ACCEPTED' AND invited_by=2"), 1);
}

SERVICE_TEST(test_join_from_referral_and_owner_rejection) {
    SETUP();
    CHECK_PUSH(f, BINH, INVITE_CHI, INVITED, CHI, FROM_BINH);
    const char *const pushes[DAT + 1] = {
        [AN] = ASK_CHI "Đi \\| cùng|referred_by=2",
        [BINH] = ANSWER_CHI "PENDING_APPROVAL"
    };
    EV_ASSERT_TRUE(exchange_with_pushes(f, CHI, REQUEST "|message= Đi \\| cùng ", PENDING, pushes));
    CHECK_REPLY(f, CHI, REQUEST "|message=Thay đổi", "409|JOIN_REQUEST_PENDING");
    EV_ASSERT_EQ_INT(scalar(f, CHI_ROW " AND invited_by=2 AND message='Đi | cùng'"), 1);
    CHECK_PUSH(f, AN, DECIDE "|user_id=3|action=REJECT", "200|OK|event_id=1|user_id=3|status=REJECTED",
               CHI, "112|PUSH_JOIN_DECIDED" EVENT "|result=REJECTED");
    CHECK_REPLY(f, CHI, REQUEST, "409|JOIN_REQUEST_REJECTED");
    CHECK_REPLY(f, BINH, INVITE_CHI, "409|JOIN_REQUEST_REJECTED");
    CHECK_REPLY(f, AN, APPROVE_CHI, "404|JOIN_REQUEST_NOT_FOUND");
    EV_ASSERT_EQ_INT(scalar(f, CHI_ROW " AND status='REJECTED' AND invited_by=2"), 1);

    CHECK_PUSH(f, AN, INVITE_CHI, INVITED, CHI, FROM_AN);
    EV_ASSERT_EQ_INT(scalar(f, CHI_ROW " AND status='INVITED' AND invited_by=1 AND message=''"), 1);
    CHECK_PUSH(f, CHI, REQUEST, JOINED, AN, ANSWER_CHI "ACCEPTED");
}

SERVICE_TEST(test_full_event_preserves_referral) {
    SETUP();
    EV_ASSERT_TRUE(execute_sql(f, "UPDATE events SET max_participants=1"));
    CHECK_PUSH(f, BINH, INVITE_CHI, INVITED, CHI, FROM_BINH);
    ++f->now;
    CHECK_REPLY(f, CHI, RESPOND "|action=ACCEPT", FULL);
    CHECK_REPLY(f, CHI, REQUEST "|message=Xin vào", FULL);
    EV_ASSERT_EQ_INT(scalar(f, CHI_ROW " AND status='INVITED' AND invited_by=2"
                               " AND message='' AND updated_at=1700000000"), 1);
    CHECK_PUSH(f, CHI, RESPOND "|action=REJECT", "200|OK|event_id=1|status=DECLINED",
               BINH, ANSWER_CHI "DECLINED");
    /* Chi tự từ chối nên Bình vẫn có quyền giới thiệu lại. */
    CHECK_PUSH(f, BINH, INVITE_CHI, INVITED, CHI, FROM_BINH);
}

SERVICE_TEST(test_approval_of_non_friend_at_last_place) {
    SETUP();
    EV_ASSERT_TRUE(execute_sql(f, "UPDATE events SET max_participants=2"));
    CHECK_PUSH(f, CHI, REQUEST, PENDING, AN, ASK_CHI);
    CHECK_PUSH(f, DAT, REQUEST, PENDING, AN,
               "111|PUSH_JOIN_REQ" EVENT "|requester_id=4|username=Dat|full_name=Đạt \\\\ Vũ|message=");
    /* An và Đạt chưa kết bạn. Hai yêu cầu chờ không giữ chỗ cuối. */
    CHECK_REPLY(f, AN, INVITE "|user_id=4", "403|NOT_FRIENDS");
    f->now = 1700000999;
    CHECK_PUSH(f, AN, DECIDE "|username=dat|action=ACCEPT", "200|OK|event_id=1|user_id=4|status=ACCEPTED",
               DAT, APPROVED);
    CHECK_REPLY(f, AN, APPROVE_CHI, FULL);
    EV_ASSERT_EQ_INT(scalar(f, CHI_ROW " AND status='REQUEST_PENDING' AND updated_at=1700000000"), 1);
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM event_participants WHERE event_id=1"
                               " AND role='PARTICIPANT' AND status='ACCEPTED'"), 2);
    ++f->now;
    CHECK_REPLY(f, AN, APPROVE_CHI, FINISHED);
}

SERVICE_TEST(test_failed_approval_rolls_back) {
    SETUP();
    CHECK_PUSH(f, CHI, REQUEST "|message=Xin vào", PENDING, AN, ASK_CHI "Xin vào");
    /* Lỗi xảy ra sau khi sửa dòng. Giao dịch phải hoàn tác trước khi báo lỗi. */
    EV_ASSERT_TRUE(execute_sql(f, "CREATE TRIGGER fail_approval AFTER UPDATE ON event_participants"
                                  " BEGIN SELECT RAISE(FAIL,'test'); END"));
    ++f->now;
    CHECK_REPLY(f, AN, APPROVE_CHI, "500|INTERNAL_ERROR");
    EV_ASSERT_EQ_INT(scalar(f, CHI_ROW " AND status='REQUEST_PENDING' AND invited_by IS NULL"
                               " AND message='Xin vào' AND updated_at=1700000000"), 1);
    EV_ASSERT_TRUE(execute_sql(f, "DROP TRIGGER fail_approval"));
    CHECK_PUSH(f, AN, APPROVE_CHI, CHI_ACCEPTED, CHI, APPROVED);
    EV_ASSERT_EQ_INT(scalar(f, CHI_ROW " AND status='ACCEPTED' AND updated_at=1700000001"), 1);
}

SERVICE_TEST(test_participation_is_scoped_to_event) {
    SETUP();
    EV_ASSERT_TRUE(execute_sql(f,
        "INSERT INTO events(creator_id,title,location,start_time,end_time,visibility,created_at,updated_at)"
        " VALUES(2,'Học UDP','Phòng B2',1700000100,1700001000,'PUBLIC',1,1);"
        "INSERT INTO event_participants(event_id,user_id,role,status,created_at,updated_at)"
        " VALUES(2,2,'ORGANIZER','ACCEPTED',1,1)"));
    CHECK_PUSH(f, AN, INVITE_CHI, INVITED, CHI, FROM_AN);
    CHECK_PUSH(f, CHI, "REQUEST_JOIN_EVENT|event_id=2", "201|CREATED|event_id=2|status=REQUEST_PENDING",
               BINH, "111|PUSH_JOIN_REQ|event_id=2|title=Học UDP|requester_id=3"
                     "|username=chi_03|full_name=Chi 100%|message=");
    /* Cùng một người, nhưng lời mời và yêu cầu thuộc hai sự kiện khác nhau. */
    CHECK_REPLY(f, AN, APPROVE_CHI, "404|JOIN_REQUEST_NOT_FOUND");
    CHECK_REPLY(f, CHI, "RESPOND_EVENT_INVITATION|event_id=2|action=ACCEPT", "404|INVITATION_NOT_FOUND");
    CHECK_PUSH(f, BINH, "DECIDE_JOIN_REQUEST|event_id=2|user_id=3|action=REJECT",
               "200|OK|event_id=2|user_id=3|status=REJECTED",
               CHI, "112|PUSH_JOIN_DECIDED|event_id=2|title=Học UDP|result=REJECTED");
    CHECK_PUSH(f, CHI, RESPOND "|action=ACCEPT", JOINED, AN, ANSWER_CHI "ACCEPTED");
    EV_ASSERT_EQ_INT(scalar(f, CHI_ROW " AND status='ACCEPTED' AND invited_by=1"), 1);
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM event_participants WHERE event_id=2 AND user_id=3"
                               " AND status='REJECTED' AND invited_by IS NULL"), 1);
}

SERVICE_TEST(test_capacity_and_rejection) {
    SETUP();
    CHECK_PUSH(f, DAT, REQUEST, PENDING, AN,
               "111|PUSH_JOIN_REQ" EVENT "|requester_id=4|username=Dat|full_name=Đạt \\\\ Vũ|message=");
    EV_ASSERT_TRUE(execute_sql(f, "UPDATE events SET max_participants=1"));
    CHECK_REPLY(f, CHI, REQUEST, FULL);
    CHECK_PUSH(f, AN, INVITE "|user_id=3", INVITED, CHI, FROM_AN);
    CHECK_REPLY(f, CHI, RESPOND "|action=ACCEPT", FULL);
    CHECK_REPLY(f, CHI, REQUEST, FULL);
    CHECK_REPLY(f, AN, DECIDE "|user_id=4|action=ACCEPT", FULL);
    CHECK_REPLY(f, DAT, REQUEST, "409|JOIN_REQUEST_PENDING");
    CHECK_PUSH(f, AN, DECIDE "|user_id=4|action=REJECT", "200|OK|event_id=1|user_id=4|status=REJECTED",
               DAT, "112|PUSH_JOIN_DECIDED" EVENT "|result=REJECTED");
    CHECK_REPLY(f, DAT, REQUEST, "409|JOIN_REQUEST_REJECTED");
    CHECK_PUSH(f, CHI, RESPOND "|action=REJECT", "200|OK|event_id=1|status=DECLINED",
               AN, ANSWER_CHI "DECLINED");
    EV_ASSERT_TRUE(execute_sql(f, "UPDATE events SET max_participants=2"));
    CHECK_PUSH(f, CHI, REQUEST "|message=  Đi \\| cùng  ", PENDING, AN, ASK_CHI "Đi \\| cùng");
    EV_ASSERT_EQ_INT(scalar(f, "SELECT invited_by IS NULL FROM event_participants WHERE user_id=3"), 1);
    EV_ASSERT_TRUE(execute_sql(f, "UPDATE events SET max_participants=1"));
    CHECK_REPLY(f, AN, INVITE "|user_id=3", FULL);
    EV_ASSERT_TRUE(execute_sql(f, "UPDATE events SET max_participants=2"));
    ++f->now;
    CHECK_PUSH(f, AN, INVITE_CHI, CHI_ACCEPTED, CHI, APPROVED);
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM event_participants WHERE user_id=3"
                               " AND created_at=1700000000 AND updated_at=1700000001"), 1);
}

SERVICE_TEST(test_message_and_rollback) {
    SETUP();
    char text[801] = {0}, cmd[900], push[1100];
    for (int i = 0; i < 200; ++i) strcat(text, "ế");
    snprintf(cmd, sizeof(cmd), REQUEST "|message=%sế", text);
    CHECK_REPLY(f, CHI, cmd, INVALID "message");
    EV_ASSERT_TRUE(execute_sql(f, "CREATE TRIGGER fail_join BEFORE INSERT ON event_participants"
                                  " BEGIN SELECT RAISE(ABORT,'test'); END"));
    CHECK_REPLY(f, CHI, REQUEST, "500|INTERNAL_ERROR");
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM event_participants WHERE user_id=3"), 0);
    EV_ASSERT_TRUE(execute_sql(f, "DROP TRIGGER fail_join"));
    snprintf(cmd, sizeof(cmd), REQUEST "|message= %s ", text);
    snprintf(push, sizeof(push), "%s%s", ASK_CHI, text);
    CHECK_PUSH(f, CHI, cmd, PENDING, AN, push);
    EV_ASSERT_EQ_INT(scalar(f, "SELECT length(message) FROM event_participants WHERE user_id=3"), 200);
    eventora_session_replace(f->sessions, AN, 999);
    CHECK_REPLY(f, AN, DECIDE "|user_id=3|action=ACCEPT", "500|INTERNAL_ERROR");
    eventora_session_replace(f->sessions, AN, 101);
    f->now = 1700001000;
    CHECK_REPLY(f, AN, DECIDE "|user_id=3|action=REJECT", FINISHED);
}

int main(void) {
    EV_RUN_TEST(test_fields_and_targets);
    EV_RUN_TEST(test_access_and_error_priority);
    EV_RUN_TEST(test_private_event);
    EV_RUN_TEST(test_owner_upgrades_referral);
    EV_RUN_TEST(test_referral_needs_approval);
    EV_RUN_TEST(test_join_from_referral_and_owner_rejection);
    EV_RUN_TEST(test_full_event_preserves_referral);
    EV_RUN_TEST(test_approval_of_non_friend_at_last_place);
    EV_RUN_TEST(test_failed_approval_rolls_back);
    EV_RUN_TEST(test_participation_is_scoped_to_event);
    EV_RUN_TEST(test_capacity_and_rejection);
    EV_RUN_TEST(test_message_and_rollback);
    EV_TEST_SUMMARY();
}
