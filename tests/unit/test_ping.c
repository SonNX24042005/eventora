#include "eventora/client/client.h"
#include "test_framework.h"

#include <errno.h>
#include <pthread.h>
#include <sys/socket.h>
#include <unistd.h>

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

int main(void) {
    EV_RUN_TEST(test_client_heartbeat_after_login);
    EV_RUN_TEST(test_client_sends_lines_and_drains_responses);
    EV_RUN_TEST(test_client_rejects_incomplete_or_malformed_replies);
    EV_TEST_SUMMARY();
}
