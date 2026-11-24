#include "eventora/client/client.h"
#include "eventora/server/push.h"
#include "eventora/server/server.h"
#include "test_framework.h"

#include <arpa/inet.h>
#include <unistd.h>

/* Dữ liệu mẫu ở mục 5 của PROTOCOL_SPEC.md. Chỉ kiểm tra đường truyền,
 * không giả lập thành công các lệnh nghiệp vụ chưa được cài đặt. */
static const char *const examples[] = {
    "101|PUSH_FRIEND_REQ|request_id=31|user_id=5|username=an_nguyen|full_name=Nguyễn An|message=Chào Bình, kết bạn nhé!|created_at=1795410000",
    "102|PUSH_FRIEND_ACC|request_id=31|user_id=7|username=binh_tran|full_name=Trần Bình|online_status=ONLINE",
    "103|PUSH_FRIEND_STATUS|user_id=7|username=binh_tran|status=OFFLINE|last_seen=1795415000",
    "104|PUSH_FRIEND_REMOVED|user_id=5|username=an_nguyen|full_name=Nguyễn An",
    "110|PUSH_EVENT_INVITE|event_id=20|title=Sinh nhật Bình|start_time=1796562000|inviter_id=7|inviter_name=Trần Bình|pre_approved=1",
    "111|PUSH_JOIN_REQ|event_id=15|title=Đá bóng \\| giao hữu|requester_id=9|username=chi_le|full_name=Lê Chi|message=|referred_by=5",
    "112|PUSH_JOIN_DECIDED|event_id=15|title=Đá bóng \\| giao hữu|result=ACCEPTED",
    "113|PUSH_INVITATION_RESPONDED|event_id=20|title=Sinh nhật Bình|user_id=5|username=an_nguyen|full_name=Nguyễn An|result=ACCEPTED",
    "114|PUSH_INVITATION_REVOKED|event_id=20|title=Sinh nhật Bình|reason=UNFRIENDED",
    "120|PUSH_EVENT_UPDATED|event_id=12|title=Họp lớp K68|changed_fields=location,max_participants",
    "121|PUSH_EVENT_CANCELLED|event_id=12|title=Họp lớp K68",
    "199|PUSH_SESSION_TERMINATED|reason=LOGGED_IN_ELSEWHERE",
};

#define EXAMPLE_COUNT (sizeof(examples) / sizeof(examples[0]))

static bool add_example(eventora_job_t *job, const char *line) {
    eventora_frame_t frame;
    eventora_frame_init(&frame);
    int64_t users[] = {3, 1, 2, 2};
    bool ok = eventora_frame_decode_server_msg(line, strlen(line), &frame) == EVENTORA_FRAME_OK &&
              eventora_job_push(job, &frame, users, sizeof(users) / sizeof(users[0]));
    eventora_frame_destroy(&frame);
    return ok;
}

static void check_push(const eventora_frame_t *frame, void *ctx) {
    size_t *received = ctx;
    EV_ASSERT_TRUE(*received < EXAMPLE_COUNT);
    EV_ASSERT_EQ_INT(frame->kind, EVENTORA_FRAME_KIND_PUSH);
    char wire[512];
    size_t n;
    EV_ASSERT_EQ_INT(eventora_frame_encode(frame, EVENTORA_EOL_LF, wire, sizeof(wire), &n),
                     EVENTORA_FRAME_OK);
    wire[n - 1] = 0;
    EV_ASSERT_EQ_STR(wire, examples[*received]);
    ++*received;
}

EV_TEST(test_all_push_frames_over_tcp) {
    eventora_client_config_t cfg = eventora_client_config_default();
    int listener = eventora_server_listen(cfg.host, 0);
    EV_ASSERT_TRUE(listener >= 0);
    struct sockaddr_in addr;
    socklen_t len = sizeof(addr);
    EV_ASSERT_EQ_INT(getsockname(listener, (struct sockaddr *)&addr, &len), 0);
    cfg.port = ntohs(addr.sin_port);
    int fd = eventora_client_connect(&cfg);
    EV_ASSERT_TRUE(fd >= 0);
    struct pollfd sock = {.fd = eventora_server_accept(listener)};
    EV_ASSERT_TRUE(sock.fd >= 0);
    close(listener);

    eventora_peer_t peer;
    eventora_peer_init(&peer, 0, NULL, 42, 0);
    peer.identity.user_id = 2;
    peer.sessions = eventora_sessions_create();
    EV_ASSERT_TRUE(peer.sessions != NULL);
    eventora_session_replace(peer.sessions, 2, 42);
    eventora_job_t *job = eventora_job_new("", 0);
    EV_ASSERT_TRUE(job != NULL);
    job->identity.user_id = 1;
    job->status = 201;
    for (size_t i = 0; i < EXAMPLE_COUNT - 1; ++i) {
        EV_ASSERT_TRUE(add_example(job, examples[i]));
    }
    EV_ASSERT_FALSE(add_example(job, "200|PONG"));
    EV_ASSERT_FALSE(add_example(job, examples[EXAMPLE_COUNT - 1]));
    EV_ASSERT_TRUE(eventora_peer_queue_pushes(&peer, job));
    EV_ASSERT_TRUE(peer.dirty);
    eventora_job_free(job);
    EV_ASSERT_TRUE(eventora_peer_step(&peer, &sock, 1));
    /* 199 chỉ đến kết nối vừa bị thay thế, kể cả khi phiên đã đổi chủ. */
    eventora_session_replace(peer.sessions, 2, 43);
    EV_ASSERT_TRUE(eventora_peer_replaced(&peer, 2));
    EV_ASSERT_FALSE(eventora_peer_step(&peer, &sock, 2));
    close(sock.fd);

    size_t received = 0;
    FILE *out = tmpfile();
    EV_ASSERT_TRUE(out != NULL);
    EV_ASSERT_TRUE(eventora_client_run_with_push(&fd, &cfg, -1, out, check_push, &received));
    EV_ASSERT_EQ_UINT(received, EXAMPLE_COUNT);
    EV_ASSERT_EQ_INT(ftell(out), 0);
    fclose(out);
    close(fd);
    eventora_sessions_destroy(peer.sessions);
    eventora_peer_destroy(&peer);
}

EV_TEST(test_only_current_recipients_and_whole_blocks) {
    eventora_sessions_t *sessions = eventora_sessions_create();
    EV_ASSERT_TRUE(sessions != NULL);
    eventora_job_t *job = eventora_job_new("", 0);
    EV_ASSERT_TRUE(job != NULL);
    job->identity.user_id = 1;
    job->status = 200;
    EV_ASSERT_TRUE(add_example(job, examples[0]));
    eventora_peer_t peer;
    eventora_peer_init(&peer, 0, NULL, 6, 0);
    peer.sessions = sessions;
    /* Khách, chính người gửi, người ngoài danh sách, phiên đã bị thay. */
    EV_ASSERT_TRUE(eventora_peer_queue_pushes(&peer, job));
    peer.identity.user_id = 1;
    eventora_session_replace(sessions, 1, 6);
    EV_ASSERT_TRUE(eventora_peer_queue_pushes(&peer, job));
    eventora_session_remove(sessions, 1, 6);
    peer.identity.user_id = 4;
    eventora_session_replace(sessions, 4, 6);
    EV_ASSERT_TRUE(eventora_peer_queue_pushes(&peer, job));
    eventora_session_remove(sessions, 4, 6);
    peer.identity.user_id = 2;
    eventora_session_replace(sessions, 2, 7);
    EV_ASSERT_TRUE(eventora_peer_queue_pushes(&peer, job));
    eventora_session_replace(sessions, 2, 6);
    peer.state = EVENTORA_DRAINING;
    EV_ASSERT_TRUE(eventora_peer_queue_pushes(&peer, job));
    peer.state = EVENTORA_OPEN;
    job->status = 500;
    EV_ASSERT_TRUE(eventora_peer_queue_pushes(&peer, job));
    EV_ASSERT_EQ_UINT(eventora_tx_buf_len(&peer.tx), 0);
    EV_ASSERT_FALSE(peer.dirty);

    job->status = 200;
    const char block[] = "200|OK|total=2|page=1|page_size=20|count=2\r\nITEM|user_id=1\r\nITEM|user_id=3\r\n";
    eventora_job_t *list = eventora_job_new("GET_FRIENDS", 11);
    EV_ASSERT_TRUE(list != NULL);
    list->conn_id = peer.conn_id;
    list->identity = peer.identity;
    EV_ASSERT_EQ_INT(eventora_tx_buf_append(&list->reply, block, sizeof(block) - 1), EVENTORA_TX_OK);
    peer.scheduled = true;
    EV_ASSERT_TRUE(eventora_peer_complete(&peer, list, 0));
    eventora_job_free(list);
    EV_ASSERT_TRUE(eventora_peer_queue_pushes(&peer, job));
    char expected[512];
    int written = snprintf(expected, sizeof(expected), "%s%s\r\n", block, examples[0]);
    size_t n;
    const uint8_t *data = eventora_tx_buf_peek(&peer.tx, &n);
    EV_ASSERT_EQ_UINT(n, written);
    EV_ASSERT_TRUE(!memcmp(data, expected, n));
    eventora_peer_destroy(&peer);

    /* Mô phỏng client còn quá ít chỗ để xếp một khung hoàn chỉnh. */
    eventora_peer_init(&peer, 0, NULL, 8, 1);
    peer.sessions = sessions;
    peer.identity.user_id = 3;
    eventora_session_replace(sessions, 3, 8);
    peer.tx.max_size = 8;
    EV_ASSERT_FALSE(eventora_peer_queue_pushes(&peer, job));
    EV_ASSERT_EQ_UINT(eventora_tx_buf_len(&peer.tx), 0);
    eventora_peer_destroy(&peer);
    eventora_peer_init(&peer, 0, NULL, 6, 0);
    peer.sessions = sessions;
    peer.identity.user_id = 2;
    EV_ASSERT_TRUE(eventora_peer_queue_pushes(&peer, job));
    EV_ASSERT_EQ_UINT(eventora_tx_buf_len(&peer.tx), strlen(examples[0]) + 2);
    eventora_peer_destroy(&peer);
    eventora_job_free(job);
    eventora_sessions_destroy(sessions);
}

EV_TEST(test_invalid_push_is_not_queued) {
    eventora_job_t *job = eventora_job_new("", 0);
    EV_ASSERT_TRUE(job != NULL);
    eventora_frame_t frame;
    eventora_frame_init(&frame);
    EV_ASSERT_TRUE(eventora_frame_set_push(&frame, 121, "PUSH_EVENT_CANCELLED"));
    EV_ASSERT_TRUE(eventora_job_push(job, &frame, NULL, 0));
    EV_ASSERT_FALSE(eventora_job_push(job, &frame, NULL, 1));
    /* Mỗi dấu phân cách cần thêm một byte khi mã hóa. */
    char title[EVENTORA_MAX_FRAME_SIZE / 2];
    memset(title, '|', sizeof(title));
    EV_ASSERT_TRUE(eventora_frame_add_field_n(&frame, "title", title, sizeof(title)));
    int64_t recipient = 2;
    EV_ASSERT_FALSE(eventora_job_push(job, &frame, &recipient, 1));
    EV_ASSERT_TRUE(job->pushes == NULL);
    eventora_frame_destroy(&frame);
    eventora_job_free(job);
}

int main(void) {
    EV_RUN_TEST(test_all_push_frames_over_tcp);
    EV_RUN_TEST(test_only_current_recipients_and_whole_blocks);
    EV_RUN_TEST(test_invalid_push_is_not_queued);
    EV_TEST_SUMMARY();
}
