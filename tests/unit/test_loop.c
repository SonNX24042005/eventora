#define _GNU_SOURCE
#include "test_framework.h"
#include "eventora/client/client.h"
#include "eventora/common/tls.h"
#include "eventora/server/server.h"
#include "eventora/server/peer.h"
#include <arpa/inet.h>
#include <fcntl.h>
#include <pthread.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/signalfd.h>
#include <unistd.h>

/* Thay hàm xử lý nghiệp vụ khi liên kết riêng unit_loop. Vòng lặp chỉ cần
 * kết quả của worker để kiểm tra đổi chủ phiên, giới hạn tải và đóng kết nối. */
void eventora_handle_request(eventora_job_t *job, sqlite3 *db) {
    (void)db;
    job->status = 200;
    if (job->action == EV_DISCONNECT) return;
    job->reason = "OK";
    job->command = "TEST";
    if (!strcmp(job->line, "LOGIN")) {
        job->identity.user_id = 7;
        job->action = EV_LOGIN;
    } else if (!strcmp(job->line, "LOGOUT")) {
        job->action = EV_LOGOUT;
    } else if (!strcmp(job->line, "QUIT")) {
        job->action = EV_QUIT;
    }
    const char *reply = job->action == EV_QUIT ? "200|BYE\r\n" : "200|OK\r\n";
    eventora_tx_buf_append(&job->reply, reply, strlen(reply));
}

static eventora_server_config_t cfg;
static int listener, stop_pipe[2], result;

static void *serve(void *arg) {
    (void)arg;
    result = eventora_server_run(listener, stop_pipe[0], &cfg);
    return NULL;
}

static bool exchange(int fd, const char *request, const char *expected) {
    if (request && write(fd, request, strlen(request)) != (ssize_t)strlen(request)) return false;
    char line[128];
    size_t n = strlen(expected);
    return n <= sizeof(line) && recv(fd, line, n, MSG_WAITALL) == (ssize_t)n && !memcmp(line, expected, n);
}

static void test_plain(eventora_client_config_t *client) {
    int first = eventora_client_connect(client);
    EV_ASSERT_TRUE(exchange(first, "LOGIN\n", "200|OK\r\n"));
    int second = eventora_client_connect(client);
    EV_ASSERT_TRUE(exchange(second, "PING\n", "200|OK\r\n"));
    int extra = eventora_client_connect(client);
    EV_ASSERT_TRUE(exchange(extra, NULL, "503|SERVER_BUSY\r\n"));
    close(extra);
    EV_ASSERT_TRUE(exchange(second, "LOGIN\n", "200|OK\r\n"));
    EV_ASSERT_TRUE(exchange(first, NULL, "199|PUSH_SESSION_TERMINATED|reason=LOGGED_IN_ELSEWHERE\r\n"));
    close(first);
    EV_ASSERT_TRUE(exchange(second, "LOGOUT\nLOGIN\n", "200|OK\r\n200|OK\r\n"));
    close(second);
}

/* Đầu bên kia đọc và ghi trực tiếp bằng OpenSSL. */
static void test_tls(eventora_client_config_t *client) {
    int fd = eventora_client_connect(client);
    EV_ASSERT_TRUE(fd >= 0);
    EV_ASSERT_TRUE(eventora_tls_client_new(fd, client->host, "missing.pem") == NULL);
    SSL *ssl = eventora_tls_client_new(fd, "localhost", cfg.cert_file);
    EV_ASSERT_TRUE(ssl != NULL);
    EV_ASSERT_EQ_STR(SSL_get_servername(ssl, TLSEXT_NAMETYPE_host_name), "localhost");
    SSL_free(ssl);
    ssl = eventora_tls_client_new(fd, client->host, cfg.cert_file);
    EV_ASSERT_TRUE(ssl != NULL);
    EV_ASSERT_EQ_INT(SSL_connect(ssl), 1);
    EV_ASSERT_EQ_INT(SSL_write(ssl, "QUIT\n", 5), 5);
    char line[32] = {0};
    EV_ASSERT_EQ_INT(SSL_read(ssl, line, sizeof(line) - 1), 9);
    EV_ASSERT_EQ_STR(line, "200|BYE\r\n");
    SSL_shutdown(ssl);
    SSL_free(ssl);
    close(fd);
}

/* Phía đối diện chỉ đọc PING và phát một bản tin cố định. */
static void *fake_tls_peer(void *arg) {
    SSL *ssl = arg;
    char command[5];
    if (SSL_accept(ssl) == 1 && SSL_read(ssl, command, sizeof(command)) == 5 &&
        !memcmp(command, "PING\n", 5)) {
        SSL_write(ssl, "200|PONG\r\n", 10);
        if (SSL_shutdown(ssl) == 0) SSL_shutdown(ssl);
    }
    shutdown(SSL_get_fd(ssl), SHUT_RDWR);
    return NULL;
}

EV_TEST(test_client_tls) {
    int pair[2], input[2];
    EV_ASSERT_EQ_INT(socketpair(AF_UNIX, SOCK_STREAM, 0, pair), 0);
    EV_ASSERT_EQ_INT(pipe(input), 0);
    EV_ASSERT_EQ_INT(write(input[1], "PING\n", 5), 5);
    close(input[1]);
    FILE *output = tmpfile();
    EV_ASSERT_TRUE(output != NULL);
    eventora_client_config_t client = eventora_client_config_default();
    client.host = "127.0.0.1";
    client.tls = true;
    client.ca_file = "missing.pem";
    int flags = fcntl(pair[0], F_GETFL);
    EV_ASSERT_FALSE(eventora_client_run_configured(&pair[0], &client, input[0], output));
    EV_ASSERT_EQ_INT(fcntl(pair[0], F_GETFL), flags);
    client.ca_file = cfg.cert_file;
    SSL_CTX *ctx = eventora_tls_server_context(cfg.cert_file, cfg.key_file);
    EV_ASSERT_TRUE(ctx != NULL);
    SSL *ssl = SSL_new(ctx);
    EV_ASSERT_TRUE(ssl && SSL_set_fd(ssl, pair[1]));
    pthread_t worker;
    EV_ASSERT_EQ_INT(pthread_create(&worker, NULL, fake_tls_peer, ssl), 0);
    bool ok = eventora_client_run_configured(&pair[0], &client, input[0], output);
    pthread_join(worker, NULL);
    EV_ASSERT_TRUE(ok);
    EV_ASSERT_EQ_INT(fcntl(pair[0], F_GETFL), flags);
    rewind(output);
    char line[32];
    EV_ASSERT_TRUE(fgets(line, sizeof(line), output) != NULL);
    line[strcspn(line, "\r\n")] = 0;
    EV_ASSERT_EQ_STR(line, "200|PONG");
    fclose(output);
    SSL_free(ssl);
    SSL_CTX_free(ctx);
    close(input[0]);
    close(pair[0]);
    close(pair[1]);
}

EV_TEST(test_loop) {
    cfg.bind_addr = "127.0.0.1";
    cfg.log_path = "/dev/null";
    cfg.max_clients = 2;
    EV_ASSERT_EQ_INT(eventora_server_run(-1, -1, &cfg), 1);
    EV_ASSERT_EQ_INT(pipe(stop_pipe), 0);
    listener = eventora_server_listen(cfg.bind_addr, 0);
    EV_ASSERT_TRUE(listener >= 0);
    struct sockaddr_in address;
    socklen_t size = sizeof(address);
    EV_ASSERT_EQ_INT(getsockname(listener, (struct sockaddr *)&address, &size), 0);
    eventora_client_config_t client = eventora_client_config_default();
    client.port = cfg.port = ntohs(address.sin_port);
    client.host = cfg.bind_addr;
    char path[] = "/tmp/eventora-loop-XXXXXX";
    int db = mkstemp(path);
    EV_ASSERT_TRUE(db >= 0);
    close(db);
    cfg.db_path = path;
    pthread_t worker;
    EV_ASSERT_EQ_INT(pthread_create(&worker, NULL, serve, NULL), 0);
    if (cfg.tls) test_tls(&client);
    else test_plain(&client);
    int last = -1;
    if (!cfg.tls) {
        last = eventora_client_connect(&client);
        EV_ASSERT_TRUE(exchange(last, "PING\n", "200|OK\r\n"));
    }
    struct signalfd_siginfo stop = {.ssi_signo = SIGTERM};
    EV_ASSERT_EQ_INT(write(stop_pipe[1], &stop, sizeof(stop)), sizeof(stop));
    EV_ASSERT_EQ_INT(pthread_join(worker, NULL), 0);
    EV_ASSERT_EQ_INT(result, 0);
    if (last >= 0) {
        EV_ASSERT_TRUE(exchange(last, NULL, "199|PUSH_SESSION_TERMINATED|reason=SERVER_SHUTDOWN\r\n"));
        close(last);
    }
    close(stop_pipe[0]);
    close(stop_pipe[1]);
    unlink(path);
    char sidecar[sizeof(path) + 4];
    snprintf(sidecar, sizeof(sidecar), "%s-shm", path);
    unlink(sidecar);
    snprintf(sidecar, sizeof(sidecar), "%s-wal", path);
    unlink(sidecar);
}

int main(int argc, char **argv) {
    signal(SIGPIPE, SIG_IGN);
    cfg = eventora_server_config_default();
    if (argc == 3) {
        cfg.tls = true;
        cfg.cert_file = argv[1];
        cfg.key_file = argv[2];
    }
    EV_RUN_TEST(test_loop);
    if (cfg.tls) EV_RUN_TEST(test_client_tls);
    EV_TEST_SUMMARY();
}
