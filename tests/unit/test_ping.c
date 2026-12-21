#include "eventora/client/client.h"
#include "eventora/server/peer.h"
#include "test_framework.h"

#include <errno.h>
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>

typedef struct test_peer {
    int client;
    struct pollfd server;
    eventora_peer_t peer;
} test_peer_t;

static bool open_peer(test_peer_t *p) {
    int fds[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_NONBLOCK, 0, fds) != 0) {
        return false;
    }
    p->client = fds[0];
    p->server = (struct pollfd){.fd = fds[1], .events = POLLIN};
    eventora_pool_t *pool = eventora_pool_create(1, 1, NULL, eventora_handle_request);
    if (!pool) {
        close(p->client);
        close(p->server.fd);
        return false;
    }
    eventora_peer_init(&p->peer, 0, pool, 1, 0);
    return true;
}

static void close_peer(test_peer_t *p) {
    eventora_pool_destroy(p->peer.pool);
    eventora_peer_destroy(&p->peer);
    close(p->client);
    close(p->server.fd);
}

static bool step(test_peer_t *p, int64_t now_ms) {
    if (poll(&p->server, 1, 0) < 0 || !eventora_peer_step(&p->peer, &p->server, now_ms)) {
        return false;
    }
    struct pollfd done = {.fd = eventora_pool_fd(p->peer.pool), .events = POLLIN};
    while (p->peer.scheduled) {
        if (poll(&done, 1, 1000) != 1) {
            return false;
        }
        eventora_job_t *job = eventora_pool_collect(p->peer.pool);
        if (!job) {
            continue;
        }
        bool ok = eventora_peer_complete(&p->peer, job, now_ms);
        eventora_job_free(job);
        p->server.revents = 0;
        if (!ok || !eventora_peer_step(&p->peer, &p->server, now_ms)) {
            return false;
        }
    }
    return true;
}

static bool receive_exact(int fd, const char *expected) {
    char buf[256];
    size_t n = strlen(expected);
    return n <= sizeof(buf) && recv(fd, buf, sizeof(buf), MSG_DONTWAIT) == (ssize_t)n &&
           memcmp(buf, expected, n) == 0;
}

EV_TEST(test_split_ping_isolated_and_pipelined) {
    test_peer_t a, b;
    EV_ASSERT_TRUE(open_peer(&a));
    EV_ASSERT_TRUE(open_peer(&b));
    EV_ASSERT_TRUE(eventora_send_all(a.client, "PI", 2, NULL));
    EV_ASSERT_TRUE(step(&a, 1));
    EV_ASSERT_EQ_UINT(eventora_rx_buf_pending_len(&a.peer.rx), 2);
    EV_ASSERT_TRUE(eventora_send_all(b.client, "PING\nPING\r\nP", 12, NULL));
    EV_ASSERT_TRUE(step(&b, 2));
    EV_ASSERT_TRUE(receive_exact(b.client, "200|PONG\r\n200|PONG\r\n"));
    EV_ASSERT_TRUE(eventora_send_all(a.client, "NG\r", 3, NULL));
    EV_ASSERT_TRUE(step(&a, 3));
    struct pollfd client = {.fd = a.client, .events = POLLIN};
    EV_ASSERT_EQ_INT(poll(&client, 1, 0), 0);
    EV_ASSERT_TRUE(eventora_send_all(a.client, "\n", 1, NULL));
    EV_ASSERT_TRUE(step(&a, 4));
    EV_ASSERT_TRUE(receive_exact(a.client, "200|PONG\r\n"));
    EV_ASSERT_TRUE(eventora_send_all(b.client, "ING\n", 4, NULL));
    EV_ASSERT_EQ_INT(shutdown(b.client, SHUT_WR), 0);
    EV_ASSERT_TRUE(step(&b, 5));
    EV_ASSERT_TRUE(receive_exact(b.client, "200|PONG\r\n"));
    EV_ASSERT_FALSE(step(&b, 6));
    close_peer(&a);
    close_peer(&b);
}

EV_TEST(test_bad_frames_then_valid_ping) {
    test_peer_t p;
    EV_ASSERT_TRUE(open_peer(&p));
    const char input[] = "PING|x=1\n\r\nPING|bad\nNOPE\nPING\n";
    EV_ASSERT_TRUE(eventora_send_all(p.client, input, sizeof(input) - 1, NULL));
    EV_ASSERT_TRUE(step(&p, 10));
    EV_ASSERT_TRUE(receive_exact(p.client,
        "400|INVALID_FIELD|field=x\r\n400|MALFORMED_FRAME\r\n400|MALFORMED_FRAME\r\n"
        "400|UNKNOWN_COMMAND\r\n200|PONG\r\n"));
    memset(p.peer.rx.data, 'A', EVENTORA_MAX_FRAME_SIZE - 1);
    EV_ASSERT_TRUE(eventora_rx_buf_commit(&p.peer.rx, EVENTORA_MAX_FRAME_SIZE - 1));
    EV_ASSERT_TRUE(eventora_send_all(p.client, "A", 1, NULL));
    EV_ASSERT_FALSE(step(&p, 11));
    EV_ASSERT_TRUE(receive_exact(p.client, "400|FRAME_TOO_LARGE\r\n"));
    close_peer(&p);
}

EV_TEST(test_ping_extends_idle_deadline) {
    test_peer_t p;
    EV_ASSERT_TRUE(open_peer(&p));
    int64_t initial = p.peer.deadline_ms;
    EV_ASSERT_TRUE(eventora_send_all(p.client, "PING\n", 5, NULL));
    EV_ASSERT_TRUE(step(&p, initial - 1));
    EV_ASSERT_TRUE(receive_exact(p.client, "200|PONG\r\n"));
    EV_ASSERT_TRUE(step(&p, initial));
    EV_ASSERT_EQ_INT(p.peer.deadline_ms, initial - 1 + EVENTORA_ANON_IDLE_TIMEOUT_SEC * 1000);
    EV_ASSERT_FALSE(step(&p, p.peer.deadline_ms));
    EV_ASSERT_TRUE(receive_exact(p.client, "199|PUSH_SESSION_TERMINATED|reason=IDLE_TIMEOUT\r\n"));
    close_peer(&p);
}

EV_TEST(test_response_resumes_when_socket_writable) {
    test_peer_t p;
    EV_ASSERT_TRUE(open_peer(&p));
    char data[4096] = {0};
    while (send(p.server.fd, data, sizeof(data), 0) > 0) {}
    EV_ASSERT_TRUE(eventora_send_all(p.client, "PING\n", 5, NULL));
    EV_ASSERT_TRUE(step(&p, 1));
    EV_ASSERT_TRUE(p.server.events & POLLOUT);
    EV_ASSERT_EQ_UINT(eventora_tx_buf_len(&p.peer.tx), 10);
    while (recv(p.client, data, sizeof(data), 0) > 0) {}
    EV_ASSERT_TRUE(step(&p, 2));
    EV_ASSERT_FALSE(p.server.events & POLLOUT);
    EV_ASSERT_TRUE(receive_exact(p.client, "200|PONG\r\n"));
    close_peer(&p);
}

EV_TEST(test_full_inbox_pauses_reads_until_worker_finishes) {
    test_peer_t p;
    EV_ASSERT_TRUE(open_peer(&p));
    for (size_t i = 0; i <= EVENTORA_MAX_INBOX_FRAMES; ++i) {
        EV_ASSERT_EQ_UINT(eventora_rx_buf_push(&p.peer.rx, "PING\n", 5), 5);
    }
    EV_ASSERT_TRUE(eventora_peer_step(&p.peer, &p.server, 1));
    EV_ASSERT_TRUE(p.peer.scheduled);
    EV_ASSERT_EQ_UINT(p.peer.queued, EVENTORA_MAX_INBOX_FRAMES - 1);
    EV_ASSERT_FALSE(p.server.events & POLLIN);
    EV_ASSERT_EQ_UINT(eventora_rx_buf_pending_len(&p.peer.rx), 5);
    EV_ASSERT_TRUE(step(&p, 2));
    EV_ASSERT_TRUE(p.server.events & POLLIN);
    EV_ASSERT_EQ_UINT(eventora_rx_buf_pending_len(&p.peer.rx), 0);
    for (size_t i = 0; i <= EVENTORA_MAX_INBOX_FRAMES; ++i) {
        char reply[10];
        EV_ASSERT_EQ_INT(recv(p.client, reply, sizeof(reply), 0), sizeof(reply));
        EV_ASSERT_TRUE(memcmp(reply, "200|PONG\r\n", sizeof(reply)) == 0);
    }
    close_peer(&p);
}

static void *reply_after_eof(void *ctx) {
    int fd = *(int *)ctx;
    char commands[11];
    ssize_t n = recv(fd, commands, sizeof(commands), MSG_WAITALL);
    const char replies[] = "200|PONG\r\n200|PONG\r\n";
    bool ok = n == 10 && memcmp(commands, "PING\nPING\n", 10) == 0 &&
              eventora_send_all(fd, replies, sizeof(replies) - 1, NULL);
    close(fd);
    return ok ? ctx : NULL;
}

EV_TEST(test_client_sends_lines_and_drains_responses) {
    int pair[2], input[2];
    EV_ASSERT_EQ_INT(socketpair(AF_UNIX, SOCK_STREAM, 0, pair), 0);
    EV_ASSERT_EQ_INT(pipe(input), 0);
    FILE *out = tmpfile();
    EV_ASSERT_TRUE(out != NULL);
    EV_ASSERT_EQ_INT(write(input[1], "PING\r\nPING", 10), 10);
    close(input[1]);
    pthread_t server;
    EV_ASSERT_EQ_INT(pthread_create(&server, NULL, reply_after_eof, &pair[1]), 0);
    EV_ASSERT_TRUE(eventora_client_run(pair[0], input[0], out));
    void *result;
    EV_ASSERT_EQ_INT(pthread_join(server, &result), 0);
    EV_ASSERT_TRUE(result != NULL);
    rewind(out);
    char buf[64] = {0};
    EV_ASSERT_EQ_UINT(fread(buf, 1, sizeof(buf), out), 18);
    EV_ASSERT_EQ_STR(buf, "200|PONG\n200|PONG\n");
    fclose(out);
    close(input[0]);
    close(pair[0]);
}

EV_TEST(test_client_rejects_incomplete_or_malformed_replies) {
    const char *bad[] = {"200|PO", "BAD\n", "\r\n"};
    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); ++i) {
        int pair[2], input[2];
        EV_ASSERT_EQ_INT(socketpair(AF_UNIX, SOCK_STREAM, 0, pair), 0);
        EV_ASSERT_EQ_INT(pipe(input), 0);
        FILE *out = tmpfile();
        EV_ASSERT_TRUE(out != NULL);
        EV_ASSERT_TRUE(eventora_send_all(pair[1], bad[i], strlen(bad[i]), NULL));
        EV_ASSERT_EQ_INT(shutdown(pair[1], SHUT_WR), 0);
        EV_ASSERT_FALSE(eventora_client_run(pair[0], input[0], out));
        EV_ASSERT_EQ_INT(errno, EPROTO);
        EV_ASSERT_EQ_INT(ftell(out), 0);
        fclose(out);
        close(input[0]);
        close(input[1]);
        close(pair[0]);
        close(pair[1]);
    }
}

static void *expect_heartbeat(void *ctx) {
    int fd = *(int *)ctx;
    const char login[] = "LOGIN|username=test|password=sample\n";
    const char response[] = "121|PUSH_EVENT_CANCELLED|event_id=2|title=Họp\r\n"
                            "200|OK|user_id=1\r\n";
    const char heartbeat[] = "114|PUSH_INVITATION_REVOKED|event_id=3|title=Họp|reason=UNFRIENDED\r\n"
                             "200|PONG\r\n";
    char input[sizeof(login)];
    bool ok = recv(fd, input, sizeof(login) - 1, MSG_WAITALL) == sizeof(login) - 1 &&
              !memcmp(input, login, sizeof(login) - 1) &&
              eventora_send_all(fd, response, sizeof(response) - 1, NULL) &&
              recv(fd, input, 5, MSG_WAITALL) == 5 && memcmp(input, "PING\n", 5) == 0 &&
              eventora_send_all(fd, heartbeat, sizeof(heartbeat) - 1, NULL);
    close(fd);
    return ok ? ctx : NULL;
}

EV_TEST(test_client_heartbeat_after_login) {
    int pair[2], input[2];
    EV_ASSERT_EQ_INT(socketpair(AF_UNIX, SOCK_STREAM, 0, pair), 0);
    EV_ASSERT_EQ_INT(pipe(input), 0);
    FILE *out = tmpfile();
    EV_ASSERT_TRUE(out != NULL);
    const char login[] = "LOGIN|username=test|password=sample\n";
    EV_ASSERT_EQ_INT(write(input[1], login, sizeof(login) - 1), sizeof(login) - 1);
    pthread_t server;
    EV_ASSERT_EQ_INT(pthread_create(&server, NULL, expect_heartbeat, &pair[1]), 0);
    eventora_client_config_t cfg = eventora_client_config_default();
    cfg.ping_interval_sec = 1;
    EV_ASSERT_TRUE(eventora_client_run_configured(&pair[0], &cfg, input[0], out));
    void *result;
    EV_ASSERT_EQ_INT(pthread_join(server, &result), 0);
    EV_ASSERT_TRUE(result != NULL);
    rewind(out);
    /* Push không lấy mất phản hồi LOGIN hoặc PONG của nhịp giữ kết nối. */
    const char expected[] = "121|PUSH_EVENT_CANCELLED|event_id=2|title=Họp\n"
                            "200|OK|user_id=1\n"
                            "114|PUSH_INVITATION_REVOKED|event_id=3|title=Họp|reason=UNFRIENDED\n";
    char buf[sizeof(expected)] = {0};
    EV_ASSERT_EQ_UINT(fread(buf, 1, sizeof(buf), out), sizeof(expected) - 1);
    EV_ASSERT_EQ_STR(buf, expected);
    fclose(out);
    close(input[0]);
    close(input[1]);
    close(pair[0]);
}

EV_TEST(test_half_close_waits_for_pending_command) {
    test_peer_t p;
    EV_ASSERT_TRUE(open_peer(&p));
    EV_ASSERT_TRUE(eventora_send_all(p.client, "PING\n", 5, NULL));
    EV_ASSERT_EQ_INT(shutdown(p.client, SHUT_WR), 0);
    p.server.revents = POLLIN;
    EV_ASSERT_TRUE(eventora_peer_step(&p.peer, &p.server, 1));
    EV_ASSERT_TRUE(eventora_peer_step(&p.peer, &p.server, 2));
    EV_ASSERT_EQ_INT(p.peer.state, EVENTORA_EOF);
    /* Giả lập worker hoàn tất muộn hơn thời hạn xả socket. */
    int64_t later = 3 + EVENTORA_CLOSE_DRAIN_TIMEOUT_SEC * 1000;
    EV_ASSERT_FALSE(step(&p, later));
    EV_ASSERT_TRUE(receive_exact(p.client, "200|PONG\r\n"));
    EV_ASSERT_EQ_INT(p.peer.deadline_ms, later + EVENTORA_CLOSE_DRAIN_TIMEOUT_SEC * 1000);
    close_peer(&p);
}

EV_TEST(test_idle_deadline_for_authenticated_peer) {
    test_peer_t p;
    EV_ASSERT_TRUE(open_peer(&p));
    p.peer.identity.user_id = 7;
    EV_ASSERT_TRUE(eventora_send_all(p.client, "PING\n", 5, NULL));
    EV_ASSERT_TRUE(step(&p, 1));
    EV_ASSERT_EQ_INT(p.peer.deadline_ms, 1 + EVENTORA_AUTH_IDLE_TIMEOUT_SEC * 1000);
    EV_ASSERT_TRUE(receive_exact(p.client, "200|PONG\r\n"));
    EV_ASSERT_FALSE(step(&p, p.peer.deadline_ms));
    EV_ASSERT_TRUE(receive_exact(p.client, "199|PUSH_SESSION_TERMINATED|reason=IDLE_TIMEOUT\r\n"));
    close_peer(&p);
}

int main(void) {
    EV_RUN_TEST(test_client_heartbeat_after_login);
    EV_RUN_TEST(test_idle_deadline_for_authenticated_peer);
    EV_RUN_TEST(test_half_close_waits_for_pending_command);
    EV_RUN_TEST(test_split_ping_isolated_and_pipelined);
    EV_RUN_TEST(test_bad_frames_then_valid_ping);
    EV_RUN_TEST(test_ping_extends_idle_deadline);
    EV_RUN_TEST(test_response_resumes_when_socket_writable);
    EV_RUN_TEST(test_full_inbox_pauses_reads_until_worker_finishes);
    EV_RUN_TEST(test_client_sends_lines_and_drains_responses);
    EV_RUN_TEST(test_client_rejects_incomplete_or_malformed_replies);
    EV_TEST_SUMMARY();
}
