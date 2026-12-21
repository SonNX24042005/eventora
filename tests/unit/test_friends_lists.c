#include "service_fixture.h"

#define FRIENDS "GET_FRIENDS"
#define REQUESTS "GET_FRIEND_REQUESTS"
#define INVALID "400|INVALID_FIELD|field="
#define EMPTY "200|OK|total=0|page=1|page_size=20|count=0"
#define ONE "200|OK|total=1|page=1|page_size=20|count=1\r\n"
#define BINH_OFF "ITEM|user_id=2|username=Binh|full_name=Trần Bình|online_status=OFFLINE|last_seen=456"
#define CHI_ON "ITEM|user_id=3|username=chi_03|full_name=Chi 100%|online_status=ONLINE|last_seen=0"
#define DAT_ON "ITEM|user_id=4|username=Dat|full_name=Đạt \\\\ Vũ|online_status=ONLINE|last_seen=0"
#define SEED "INSERT INTO friendships(requester_id,addressee_id,status,message,created_at,updated_at) VALUES"

SERVICE_TEST(test_list_validation_order) {
    CHECK_REPLY(f, GUEST, FRIENDS "|keyword=", "401|AUTHENTICATION_REQUIRED");
    CHECK_REPLY(f, GUEST, REQUESTS "|direction=bad", "401|AUTHENTICATION_REQUIRED");
    const char *cases[][2] = {
        {FRIENDS "|direction=INCOMING", "direction"},
        {FRIENDS "|filter_status=OFFLINE|keyword=|page=0", "filter_status"},
        {FRIENDS "|keyword=  |page_size=0", "keyword"},
        {FRIENDS "|keyword=ab\\ncd", "keyword"},
        {FRIENDS "|page=0|page_size=51", "page"},
        {FRIENDS "|page=+1", "page"},
        {FRIENDS "|page_size=51", "page_size"},
        {REQUESTS "|keyword=abc", "keyword"},
        {REQUESTS "|direction=incoming|page=-1", "direction"},
        {REQUESTS "|direction=", "direction"},
        {REQUESTS "|page=9223372036854775808", "page"},
        {REQUESTS "|page_size=0", "page_size"},
        {REQUESTS "|page_size=1.0", "page_size"},
    };
    for (size_t i = 0; i < sizeof(cases) / sizeof(*cases); ++i) {
        const char *line = cases[i][0];
        char expected[80];
        snprintf(expected, sizeof(expected), INVALID "%s", cases[i][1]);
        CHECK_REPLY(f, AN, line, expected);
    }
    char keyword[256] = FRIENDS "|keyword=  ";
    for (int i = 0; i < 50; ++i) strcat(keyword, "ế");
    CHECK_REPLY(f, AN, keyword, EMPTY);
    strcat(keyword, "ế");
    CHECK_REPLY(f, AN, keyword, INVALID "keyword");
    CHECK_REPLY(f, AN, FRIENDS, EMPTY);
    CHECK_REPLY(f, AN, REQUESTS, EMPTY);
}

SERVICE_TEST(test_sort_presence_and_pagination) {
    EV_ASSERT_TRUE(execute_sql(f, SEED "(1,2,'ACCEPTED','',1,1),(3,1,'ACCEPTED','',1,1),"
                                       "(1,4,'ACCEPTED','',1,1),(2,4,'PENDING','',1,1)"));
    eventora_session_remove(f->sessions, BINH, 102);
    EV_ASSERT_EQ_INT(eventora_user_set_last_seen(f->db, BINH, 456), SQLITE_OK);
    CHECK_REPLY(f, AN, FRIENDS, "200|OK|total=3|page=1|page_size=20|count=3\r\n"
                CHI_ON "\r\n" DAT_ON "\r\n" BINH_OFF);
    CHECK_REPLY(f, AN, FRIENDS "|filter_status=ALL|page=2|page_size=2",
                "200|OK|total=3|page=2|page_size=2|count=1\r\n" BINH_OFF);
    CHECK_REPLY(f, AN, FRIENDS "|filter_status=ONLINE_ONLY|page=2|page_size=1",
                "200|OK|total=2|page=2|page_size=1|count=1\r\n" DAT_ON);
    CHECK_REPLY(f, AN, FRIENDS "|page=9223372036854775807|page_size=50",
                "200|OK|total=3|page=9223372036854775807|page_size=50|count=0");
    eventora_session_remove(f->sessions, CHI, 103);
    eventora_session_remove(f->sessions, DAT, 104);
    CHECK_REPLY(f, AN, FRIENDS "|filter_status=ONLINE_ONLY", EMPTY);
    CHECK_REPLY(f, AN, REQUESTS, EMPTY);
}

SERVICE_TEST(test_keyword_is_literal) {
    EV_ASSERT_TRUE(execute_sql(f, SEED "(2,1,'ACCEPTED','',1,1),(1,3,'ACCEPTED','',1,1),"
                                       "(4,1,'ACCEPTED','',1,1)"));
    eventora_session_remove(f->sessions, BINH, 102);
    EV_ASSERT_EQ_INT(eventora_user_set_last_seen(f->db, BINH, 456), SQLITE_OK);
    CHECK_REPLY(f, AN, FRIENDS "|keyword=  Bình ", ONE BINH_OFF);
    CHECK_REPLY(f, AN, FRIENDS "|keyword=binh|filter_status=ONLINE_ONLY", EMPTY);
    CHECK_REPLY(f, AN, FRIENDS "|keyword=CHI_03", ONE CHI_ON);
    CHECK_REPLY(f, AN, FRIENDS "|keyword=_", ONE CHI_ON);
    CHECK_REPLY(f, AN, FRIENDS "|keyword=%", ONE CHI_ON);
    CHECK_REPLY(f, AN, FRIENDS "|keyword=\\\\", ONE DAT_ON);
    CHECK_REPLY(f, AN, FRIENDS "|keyword=không có", EMPTY);
}

SERVICE_TEST(test_pending_direction_ties_and_empty_page) {
    EV_ASSERT_TRUE(execute_sql(f, SEED "(2,1,'PENDING','Bình | An',20,20),"
                                       "(3,1,'PENDING','',20,20),(1,4,'PENDING','Gửi',30,30),"
                                       "(4,3,'PENDING','Riêng',40,40)"));
    const char *incoming = "200|OK|total=2|page=1|page_size=20|count=2\r\n"
        "ITEM|request_id=2|user_id=3|username=chi_03|full_name=Chi 100%|message=|created_at=20\r\n"
        "ITEM|request_id=1|user_id=2|username=Binh|full_name=Trần Bình|message=Bình \\| An|created_at=20";
    CHECK_REPLY(f, AN, REQUESTS, incoming);
    CHECK_REPLY(f, AN, REQUESTS "|direction=INCOMING", incoming);
    CHECK_REPLY(f, AN, REQUESTS "|direction=OUTGOING", ONE
                "ITEM|request_id=3|user_id=4|username=Dat|full_name=Đạt \\\\ Vũ|message=Gửi|created_at=30");
    CHECK_REPLY(f, AN, REQUESTS "|page=2|page_size=1", "200|OK|total=2|page=2|page_size=1|count=1\r\n"
                "ITEM|request_id=1|user_id=2|username=Binh|full_name=Trần Bình|message=Bình \\| An|created_at=20");
    CHECK_REPLY(f, AN, REQUESTS "|page=9223372036854775807|page_size=50",
                "200|OK|total=2|page=9223372036854775807|page_size=50|count=0");
    EV_ASSERT_TRUE(execute_sql(f, "UPDATE friendships SET created_at=21 WHERE request_id=1"));
    CHECK_REPLY(f, AN, REQUESTS "|page_size=1", "200|OK|total=2|page=1|page_size=1|count=1\r\n"
                "ITEM|request_id=1|user_id=2|username=Binh|full_name=Trần Bình|message=Bình \\| An|created_at=21");
    CHECK_REPLY(f, AN, FRIENDS, EMPTY);
}

SERVICE_TEST(test_full_page_and_remainder) {
    EV_ASSERT_TRUE(execute_sql(f,
        "WITH RECURSIVE ids(i) AS (VALUES(1) UNION ALL SELECT i+1 FROM ids WHERE i<51)"
        " INSERT INTO users(username,full_name,password_hash,salt,pbkdf2_iterations,created_at,updated_at)"
        " SELECT printf('u%02d',i),'Bạn',zeroblob(32),zeroblob(16),100,1,1 FROM ids;"
        " INSERT INTO friendships(requester_id,addressee_id,status,created_at,updated_at)"
        " SELECT 1,user_id,'ACCEPTED',1,1 FROM users WHERE user_id>4"));
    char expected[8192] = "200|OK|total=51|page=1|page_size=50|count=50";
    for (int i = 1; i <= 50; ++i) {
        size_t n = strlen(expected);
        int length = snprintf(expected + n, sizeof(expected) - n,
                              "\r\nITEM|user_id=%d|username=u%02d|full_name=Bạn|online_status=OFFLINE|last_seen=0",
                              i + 4, i);
        EV_ASSERT_TRUE(length > 0 && (size_t)length < sizeof(expected) - n);
    }
    CHECK_REPLY(f, AN, FRIENDS "|page_size=50", expected);
    CHECK_REPLY(f, AN, FRIENDS "|page_size=50|page=2",
                "200|OK|total=51|page=2|page_size=50|count=1\r\n"
                "ITEM|user_id=55|username=u51|full_name=Bạn|online_status=OFFLINE|last_seen=0");
    EV_ASSERT_TRUE(execute_sql(f, "UPDATE friendships SET status='PENDING'"));
    CHECK_REPLY(f, AN, REQUESTS "|direction=OUTGOING|page=2|page_size=50",
                "200|OK|total=51|page=2|page_size=50|count=1\r\n"
                "ITEM|request_id=1|user_id=5|username=u01|full_name=Bạn|message=|created_at=1");
}

SERVICE_TEST(test_read_error_is_not_an_empty_list) {
    /* Mô phỏng lỗi truy vấn bằng bảng tạm che tên bảng thật trên kết nối này. */
    EV_ASSERT_TRUE(execute_sql(f, "CREATE TEMP TABLE friendships (missing INTEGER)"));
    CHECK_REPLY(f, AN, FRIENDS, "500|INTERNAL_ERROR");
    CHECK_REPLY(f, AN, REQUESTS, "500|INTERNAL_ERROR");
}

int main(void) {
    EV_RUN_TEST(test_list_validation_order);
    EV_RUN_TEST(test_sort_presence_and_pagination);
    EV_RUN_TEST(test_keyword_is_literal);
    EV_RUN_TEST(test_pending_direction_ties_and_empty_page);
    EV_RUN_TEST(test_full_page_and_remainder);
    EV_RUN_TEST(test_read_error_is_not_an_empty_list);
    EV_TEST_SUMMARY();
}
