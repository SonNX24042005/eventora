#define _GNU_SOURCE
#include "eventora/client/client.h"
#include "eventora/protocol/protocol.h"
#include "eventora/server/server.h"
#include "test_framework.h"

#include <arpa/inet.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <sys/wait.h>
#include <unistd.h>

static int run_server(int listener, eventora_client_config_t client, const char *path, bool accounts) {
    alarm(accounts ? 60 : 8);
    sigset_t signals;
    sigemptyset(&signals);
    sigaddset(&signals, SIGTERM);
    if (sigprocmask(SIG_BLOCK, &signals, NULL) < 0) {
        return 1;
    }
    int stop = signalfd(-1, &signals, SFD_NONBLOCK | SFD_CLOEXEC);
    if (stop < 0) {
        return 1;
    }
    eventora_server_config_t cfg = eventora_server_config_default();
    cfg.bind_addr = client.host;
    cfg.port = client.port;
    cfg.log_path = accounts ? "test.log" : "/dev/null";
    cfg.db_path = path;
    cfg.max_clients = accounts ? 32 : 2;
    int result = eventora_server_run(listener, stop, &cfg);
    close(stop);
    return result;
}

static bool expect_bytes(int fd, const char *expected) {
    char buf[128];
    size_t n = strlen(expected);
    return n <= sizeof(buf) && recv(fd, buf, n, MSG_WAITALL) == (ssize_t)n &&
           !memcmp(buf, expected, n);
}

static void exercise_clients(eventora_client_config_t cfg, pid_t child) {
    int a = eventora_client_connect(&cfg);
    EV_ASSERT_TRUE(a >= 0);
    EV_ASSERT_TRUE(eventora_send_all(a, "PI", 2, NULL));
    int b = eventora_client_connect(&cfg);
    EV_ASSERT_TRUE(b >= 0);
    EV_ASSERT_TRUE(eventora_send_all(b, "PING\n", 5, NULL));
    EV_ASSERT_TRUE(expect_bytes(b, "200|PONG\r\n"));
    int extra = eventora_client_connect(&cfg);
    EV_ASSERT_TRUE(extra >= 0);
    EV_ASSERT_TRUE(expect_bytes(extra, "503|SERVER_BUSY\r\n"));
    close(extra);

    /* Gửi nhiều hơn sức chứa inbox rồi đóng riêng chiều gửi. */
    EV_ASSERT_TRUE(eventora_send_all(a, "NG\n", 3, NULL));
    const char batch[] = "LOGIN\nPING|id=1\nPING\n";
    for (size_t i = 0; i < EVENTORA_MAX_INBOX_FRAMES; ++i) {
        EV_ASSERT_TRUE(eventora_send_all(a, batch, sizeof(batch) - 1, NULL));
    }
    EV_ASSERT_EQ_INT(shutdown(a, SHUT_WR), 0);
    EV_ASSERT_TRUE(expect_bytes(a, "200|PONG\r\n"));
    for (size_t i = 0; i < EVENTORA_MAX_INBOX_FRAMES; ++i) {
        EV_ASSERT_TRUE(expect_bytes(a,
            "400|INVALID_FIELD|field=username\r\n400|INVALID_FIELD|field=id\r\n200|PONG\r\n"));
    }
    char byte;
    EV_ASSERT_EQ_INT(recv(a, &byte, 1, 0), 0);
    close(a);
    int c = eventora_client_connect(&cfg);
    EV_ASSERT_TRUE(c >= 0);
    EV_ASSERT_TRUE(eventora_send_all(c, "PING\n", 5, NULL));
    EV_ASSERT_TRUE(expect_bytes(c, "200|PONG\r\n"));
    EV_ASSERT_EQ_INT(kill(child, SIGTERM), 0);
    const char end[] = "199|PUSH_SESSION_TERMINATED|reason=SERVER_SHUTDOWN\r\n";
    EV_ASSERT_TRUE(expect_bytes(b, end));
    EV_ASSERT_TRUE(expect_bytes(c, end));
    close(b);
    close(c);
}

EV_TEST(test_server_over_tcp) {
    eventora_client_config_t cfg = eventora_client_config_default();
    int listener = eventora_server_listen(cfg.host, 0);
    EV_ASSERT_TRUE(listener >= 0);
    struct sockaddr_in addr;
    socklen_t len = sizeof(addr);
    EV_ASSERT_EQ_INT(getsockname(listener, (struct sockaddr *)&addr, &len), 0);
    cfg.port = ntohs(addr.sin_port);
    char path[] = "/tmp/eventora-io-XXXXXX";
    int fd = mkstemp(path);
    EV_ASSERT_TRUE(fd >= 0);
    close(fd);
    pid_t child = fork();
    EV_ASSERT_TRUE(child >= 0);
    if (child == 0) {
        exit(run_server(listener, cfg, path, false));
    }
    close(listener);
    exercise_clients(cfg, child);
    if (g_ev_assertions_failed) {
        kill(child, SIGTERM);
    }
    int status;
    EV_ASSERT_EQ_INT(waitpid(child, &status, 0), child);
    EV_ASSERT_EQ_INT(unlink(path), 0);
    EV_ASSERT_TRUE(WIFEXITED(status) && WEXITSTATUS(status) == 0);
}

int main(int argc, char **argv) {
    /* Cổng cục bộ do hệ điều hành chọn cho test_accounts.py. */
    if (argc == 3 && !strcmp(argv[1], "--client")) {
        eventora_client_config_t cfg = eventora_client_config_default();
        cfg.port = (uint16_t)strtoul(argv[2], NULL, 10);
        int fd = eventora_client_connect(&cfg);
        if (fd < 0) return 1;
        bool ok = eventora_client_run_configured(&fd, &cfg, STDIN_FILENO, stdout);
        if (fd >= 0) close(fd);
        return ok ? 0 : 1;
    }
    if (argc == 2 && !strcmp(argv[1], "--serve")) {
        eventora_client_config_t cfg = eventora_client_config_default();
        int listener = eventora_server_listen(cfg.host, 0);
        struct sockaddr_in addr;
        socklen_t len = sizeof(addr);
        if (getsockname(listener, (struct sockaddr *)&addr, &len) < 0) return 1;
        cfg.port = ntohs(addr.sin_port);
        return run_server(listener, cfg, "test.db", true);
    }
    EV_RUN_TEST(test_server_over_tcp);
    EV_TEST_SUMMARY();
}
