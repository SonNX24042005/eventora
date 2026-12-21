#include "service_fixture.h"

#define BASE "title=Học TCP|location=Hà Nội|start_time=1700000100|end_time=1700001000|visibility="
#define CREATE "CREATE_EVENT|" BASE "PUBLIC"
#define DETAIL "GET_EVENT_DETAIL|event_id=1"
#define MEMBERS "GET_EVENT_MEMBERS|event_id=1"
#define UPDATE "UPDATE_EVENT|event_id=1"
#define DELETE_ONE "DELETE_EVENT|event_id=1"
#define IDENT "|event_id=1|title=Học TCP"
#define TIME_PLACE "|location=Hà Nội|start_time=1700000100|end_time=1700001000|visibility="
#define CREATOR "|creator_id=1|creator_name=Nguyễn An|participant_count="
#define OWNER "|max_participants=0|my_relation=OWNER"
#define TIMES "|created_at=1700000000|updated_at=1700000000"
#define COUNTS "|invited_count=0|pending_request_count=0"
#define BODY IDENT "|description=" TIME_PLACE "PUBLIC" CREATOR "0" OWNER TIMES COUNTS
#define SEED "INSERT INTO event_participants(event_id,user_id,role,status,invited_by,message,created_at,updated_at) VALUES "
#define ACCEPTED "(1,2,'PARTICIPANT','ACCEPTED',NULL,'',1,1700000000)"
#define REQUEST "(1,3,'PARTICIPANT','REQUEST_PENDING',NULL,'Mình tham gia',1,2)"
#define INVITE "(1,4,'PARTICIPANT','INVITED',1,'',1,3)"
#define EMPTY "200|OK|total=0|page=1|page_size=20|count=0"
#define ONE "200|OK|total=1|page=1|page_size=20|count=1\r\n"
#define DENIED "403|NOT_EVENT_ORGANIZER"
#define HIDDEN "404|EVENT_NOT_FOUND"
#define INVALID "400|INVALID_FIELD|field="
#define BAD_TIME "422|INVALID_EVENT_TIMES"
#define MAKE_EVENT() CHECK_REPLY(f, AN, CREATE, "201|CREATED" BODY)

SERVICE_TEST(test_validation) {
    const char *commands[] = {"GET_EVENTS", "GET_EVENT_DETAIL", "GET_EVENT_MEMBERS",
                              "CREATE_EVENT", "UPDATE_EVENT", "DELETE_EVENT"};
    for (size_t i = 0; i < sizeof(commands) / sizeof(*commands); ++i) {
        CHECK_REPLY(f, GUEST, commands[i], "401|AUTHENTICATION_REQUIRED");
    }
    const char *invalid[][2] = {
        {"GET_EVENTS|scope=OWN|page=0", "scope"}, {"GET_EVENTS|keyword=  ", "keyword"},
        {"GET_EVENTS|from_time=-1", "from_time"}, {"GET_EVENTS|to_time=0|from_time=1", "to_time"},
        {"GET_EVENTS|include_finished=true", "include_finished"}, {"GET_EVENTS|page=0", "page"},
        {"GET_EVENTS|page_size=51", "page_size"}, {"GET_EVENT_DETAIL", "event_id"},
        {"GET_EVENT_MEMBERS|event_id=0", "event_id"}, {MEMBERS "|status=REJECTED", "status"},
        {MEMBERS "|page_size=0", "page_size"}, {"CREATE_EVENT", "title"},
        {"CREATE_EVENT|title= aế ", "title"}, {"CREATE_EVENT|title=abc", "location"},
        {UPDATE "|title=Học\\nTCP", "title"}, {UPDATE "|location= a ", "location"},
        {UPDATE "|start_time=-1", "start_time"}, {UPDATE "|end_time=9223372036854775808", "end_time"},
        {UPDATE "|visibility=private", "visibility"}, {UPDATE "|max_participants=10001", "max_participants"},
        {UPDATE "|max_participants=-1", "max_participants"}, {UPDATE "|creator_id=2", "creator_id"},
        {"DELETE_EVENT|event_id=+1", "event_id"}
    };
    for (size_t i = 0; i < sizeof(invalid) / sizeof(*invalid); ++i) {
        char answer[80];
        snprintf(answer, sizeof(answer), INVALID "%s", invalid[i][1]);
        CHECK_REPLY(f, AN, invalid[i][0], answer);
    }
    CHECK_REPLY(f, AN, UPDATE, "400|NOTHING_TO_UPDATE");
    CHECK_REPLY(f, AN, UPDATE "|title=abc", HIDDEN);
    CHECK_REPLY(f, AN, MEMBERS, HIDDEN);
    CHECK_REPLY(f, AN, DELETE_ONE, HIDDEN);
}

SERVICE_TEST(test_create_boundaries) {
    const char *cases[][2] = {
        {"1700000000|end_time=0", "422|START_TIME_IN_PAST"},
        {"1763072001|end_time=1763072901", BAD_TIME},
        {"1700000100|end_time=1700000999", BAD_TIME},
        {"1700000100|end_time=1702592101", BAD_TIME}
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        char cmd[160];
        snprintf(cmd, sizeof(cmd), "CREATE_EVENT|title=abc|location=abc|visibility=PUBLIC|start_time=%s",
                 cases[i][0]);
        CHECK_REPLY(f, AN, cmd, cases[i][1]);
    }
    const char *fields[] = {"title", "location", "description", "keyword"};
    int limits[] = {150, 255, 2000, 100};
    for (int i = 0; i < 4; ++i) {
        char cmd[8192], answer[80];
        snprintf(cmd, sizeof(cmd), "%s|%s=", i == 3 ? "GET_EVENTS" : UPDATE, fields[i]);
        for (int k = 0; k < limits[i]; ++k) strcat(cmd, "ế");
        CHECK_REPLY(f, AN, cmd, i == 3 ? EMPTY : HIDDEN);
        strcat(cmd, "ế");
        snprintf(answer, sizeof(answer), INVALID "%s", fields[i]);
        CHECK_REPLY(f, AN, cmd, answer);
    }
    CHECK_REPLY(f, AN, "CREATE_EVENT|title=  Học TCP |description= A\\|B\\nC |location= Hà Nội "
                "|start_time=1763072000|end_time=1765664000|visibility=PRIVATE|max_participants=10000",
                "201|CREATED" IDENT "|description=A\\|B\\nC|location=Hà Nội|start_time=1763072000"
                "|end_time=1765664000|visibility=PRIVATE" CREATOR "0|max_participants=10000"
                "|my_relation=OWNER" TIMES COUNTS);
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM event_participants WHERE role='ORGANIZER'"
                                " AND user_id=1 AND status='ACCEPTED'"), 1);
    CHECK_REPLY(f, BINH, DETAIL, HIDDEN);
    CHECK_REPLY(f, BINH, MEMBERS "|status=INVITED", HIDDEN);
    CHECK_REPLY(f, BINH, UPDATE "|title=abc", HIDDEN);
    CHECK_REPLY(f, BINH, DELETE_ONE, HIDDEN);
    CHECK_REPLY(f, BINH, "GET_EVENTS", EMPTY);
}

SERVICE_TEST(test_list_and_members) {
    MAKE_EVENT();
    CHECK_REPLY(f, AN, DETAIL, "200|OK" BODY);
    EV_ASSERT_TRUE(execute_sql(f, SEED ACCEPTED "," REQUEST "," INVITE));
#define ITEM "ITEM" IDENT TIME_PLACE "PUBLIC" CREATOR "1|max_participants=0|my_relation="
    CHECK_REPLY(f, AN, "GET_EVENTS|scope=MINE|from_time=1700000100|to_time=1700000100",
                ONE ITEM "OWNER|pending_request_count=1");
    CHECK_REPLY(f, AN, "GET_EVENTS|scope=JOINED", EMPTY);
    CHECK_REPLY(f, BINH, "GET_EVENTS|scope=JOINED|keyword= tcp ", ONE ITEM "ACCEPTED");
    CHECK_REPLY(f, CHI, "GET_EVENTS|scope=REQUESTED", ONE ITEM "REQUEST_PENDING");
    CHECK_REPLY(f, DAT, "GET_EVENTS|scope=INVITED", ONE ITEM "INVITED");
    CHECK_REPLY(f, DAT, "GET_EVENTS|keyword=%", EMPTY);
    CHECK_REPLY(f, DAT, "GET_EVENTS|keyword=_", EMPTY);
    CHECK_REPLY(f, DAT, "GET_EVENTS|to_time=1700000099", EMPTY);
    CHECK_REPLY(f, DAT, "GET_EVENTS|page=9223372036854775807",
                "200|OK|total=1|page=9223372036854775807|page_size=20|count=0");
    CHECK_REPLY(f, DAT, DETAIL, "200|OK" IDENT "|description=" TIME_PLACE "PUBLIC" CREATOR
                "1|max_participants=0|my_relation=INVITED" TIMES);
    CHECK_REPLY(f, BINH, MEMBERS "|status=INVITED", DENIED);
    CHECK_REPLY(f, CHI, MEMBERS "|status=REQUEST_PENDING", DENIED);
    CHECK_REPLY(f, AN, MEMBERS "|status=INVITED", ONE "ITEM|user_id=4|username=Dat|full_name=Đạt \\\\ Vũ"
                "|role=PARTICIPANT|status=INVITED|updated_at=3|invited_by=1");
    CHECK_REPLY(f, AN, MEMBERS "|status=REQUEST_PENDING", ONE "ITEM|user_id=3|username=chi_03"
                "|full_name=Chi 100%|role=PARTICIPANT|status=REQUEST_PENDING|updated_at=2|message=Mình tham gia");
    CHECK_REPLY(f, DAT, MEMBERS "|page_size=1|page=2", "200|OK|total=2|page=2|page_size=1|count=1\r\n"
                "ITEM|user_id=2|username=Binh|full_name=Trần Bình|role=PARTICIPANT|status=ACCEPTED|updated_at=1700000000");
    f->now = 1700001000;
    CHECK_REPLY(f, AN, "GET_EVENTS", EMPTY);
    CHECK_REPLY(f, AN, "GET_EVENTS|include_finished=1", ONE ITEM "OWNER|pending_request_count=1");
    CHECK_REPLY(f, AN, DELETE_ONE, "200|OK");
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM event_participants"), 0);
}

SERVICE_TEST(test_owner_and_time_order) {
    MAKE_EVENT();
    CHECK_REPLY(f, BINH, UPDATE "|title=abc", DENIED);
    CHECK_REPLY(f, BINH, DELETE_ONE, DENIED);
    CHECK_REPLY(f, AN, UPDATE "|start_time=0", "422|START_TIME_IN_PAST");
    CHECK_REPLY(f, AN, UPDATE "|end_time=1700000999", BAD_TIME);
    f->now = 1700000100;
    CHECK_REPLY(f, AN, UPDATE "|start_time=1700000101", BAD_TIME);
    CHECK_REPLY(f, AN, UPDATE "|end_time=1700000100", BAD_TIME);
    CHECK_REPLY(f, AN, UPDATE "|title= Học TCP |location=Hà Nội|description=|max_participants=0"
                "|start_time=1700000100|visibility=PUBLIC", "200|OK" BODY);
    CHECK_REPLY(f, AN, UPDATE "|end_time=1700001100", "200|OK" IDENT "|description=|location=Hà Nội"
                "|start_time=1700000100|end_time=1700001100|visibility=PUBLIC" CREATOR "0" OWNER
                "|created_at=1700000000|updated_at=1700000100" COUNTS);
    EV_ASSERT_TRUE(execute_sql(f, SEED ACCEPTED ",(1,3,'PARTICIPANT','ACCEPTED',NULL,'',1,2)"));
    CHECK_REPLY(f, AN, UPDATE "|max_participants=1|start_time=0", "409|CAPACITY_LESS_THAN_CURRENT_MEMBERS");
    f->now = 1700001100;
    CHECK_REPLY(f, AN, UPDATE "|max_participants=1", "409|EVENT_ALREADY_FINISHED");
    CHECK_REPLY(f, BINH, UPDATE "|title=abc", DENIED);
}

SERVICE_TEST(test_update_and_cancel) {
    MAKE_EVENT();
    EV_ASSERT_TRUE(execute_sql(f, SEED ACCEPTED));
    ++f->now;
    CHECK_PUSH(f, AN, UPDATE "|max_participants=1|end_time=1700002000|start_time=1700000200"
               "|visibility=PRIVATE|location=Nhà A|description=Bài 100%|title=Mạng",
               "200|OK|event_id=1|title=Mạng|description=Bài 100%|location=Nhà A|start_time=1700000200"
               "|end_time=1700002000|visibility=PRIVATE" CREATOR "1|max_participants=1|my_relation=OWNER"
               "|created_at=1700000000|updated_at=1700000001" COUNTS, BINH,
               "120|PUSH_EVENT_UPDATED|event_id=1|title=Mạng|changed_fields=title,description,location,"
               "start_time,end_time,visibility,max_participants");
    CHECK_REPLY(f, BINH, "GET_EVENTS|keyword=%", ONE "ITEM|event_id=1|title=Mạng|location=Nhà A"
                "|start_time=1700000200|end_time=1700002000|visibility=PRIVATE" CREATOR
                "1|max_participants=1|my_relation=ACCEPTED");
    CHECK_PUSH(f, AN, DELETE_ONE, "200|OK", BINH, "121|PUSH_EVENT_CANCELLED|event_id=1|title=Mạng");
    CHECK_REPLY(f, AN, DETAIL, HIDDEN);
}

SERVICE_TEST(test_private_cleanup) {
    MAKE_EVENT();
    EV_ASSERT_TRUE(execute_sql(f, SEED REQUEST));
    CHECK_PUSH(f, AN, UPDATE "|visibility=PRIVATE", "200|OK" IDENT "|description=" TIME_PLACE
               "PRIVATE" CREATOR "0" OWNER TIMES COUNTS, CHI,
               "112|PUSH_JOIN_DECIDED|event_id=1|title=Học TCP|result=REJECTED|reason=EVENT_BECAME_PRIVATE");
    CHECK_REPLY(f, AN, UPDATE "|visibility=PUBLIC", "200|OK" BODY);
    EV_ASSERT_TRUE(execute_sql(f, SEED "(1,4,'PARTICIPANT','INVITED',2,'',1,3)"));
    CHECK_PUSH(f, AN, UPDATE "|visibility=PRIVATE", "200|OK" IDENT "|description=" TIME_PLACE
               "PRIVATE" CREATOR "0" OWNER TIMES COUNTS, DAT,
               "114|PUSH_INVITATION_REVOKED|event_id=1|title=Học TCP|reason=EVENT_BECAME_PRIVATE");
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM event_participants"), 1);
}

SERVICE_TEST(test_transaction_failures) {
    EV_ASSERT_TRUE(execute_sql(f, "CREATE TEMP TRIGGER fail BEFORE INSERT ON event_participants"
                                 " BEGIN SELECT RAISE(ABORT,'fail'); END"));
    CHECK_REPLY(f, AN, CREATE, "500|INTERNAL_ERROR");
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM events"), 0);
    EV_ASSERT_TRUE(execute_sql(f, "DROP TRIGGER fail"));
    MAKE_EVENT();
    EV_ASSERT_TRUE(execute_sql(f, SEED REQUEST));
    EV_ASSERT_TRUE(execute_sql(f, "CREATE TEMP TRIGGER fail BEFORE DELETE ON event_participants"
                                 " BEGIN SELECT RAISE(ABORT,'fail'); END"));
    CHECK_REPLY(f, AN, UPDATE "|visibility=PRIVATE", "500|INTERNAL_ERROR");
    CHECK_REPLY(f, AN, DELETE_ONE, "500|INTERNAL_ERROR");
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM events WHERE visibility='PUBLIC'"), 1);
    EV_ASSERT_EQ_INT(scalar(f, "SELECT count(*) FROM event_participants"), 2);
    EV_ASSERT_TRUE(execute_sql(f, "CREATE TEMP TABLE events (missing INTEGER)"));
    CHECK_REPLY(f, AN, "GET_EVENTS", "500|INTERNAL_ERROR");
    CHECK_REPLY(f, AN, DETAIL, "500|INTERNAL_ERROR");
}

int main(void) {
    EV_RUN_TEST(test_validation);
    EV_RUN_TEST(test_create_boundaries);
    EV_RUN_TEST(test_list_and_members);
    EV_RUN_TEST(test_owner_and_time_order);
    EV_RUN_TEST(test_update_and_cancel);
    EV_RUN_TEST(test_private_cleanup);
    EV_RUN_TEST(test_transaction_failures);
    EV_TEST_SUMMARY();
}
