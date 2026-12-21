#include "eventora/client/client.h"
#include "eventora/server/server.h"
#include "test_framework.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <sys/socket.h>
#include <unistd.h>

EV_TEST(test_tcp_connect_accept_and_reconnect) {
    eventora_client_config_t cfg = eventora_client_config_default();
    int listener = eventora_server_listen(cfg.host, 0);
    EV_ASSERT_TRUE(listener >= 0);
    int flags = fcntl(listener, F_GETFL);
    EV_ASSERT_TRUE(flags >= 0 && (flags & O_NONBLOCK));
    int reuse = 0;
    socklen_t size = sizeof(reuse);
    EV_ASSERT_EQ_INT(getsockopt(listener, SOL_SOCKET, SO_REUSEADDR, &reuse, &size), 0);
    EV_ASSERT_TRUE(reuse != 0);

    struct sockaddr_in addr;
    socklen_t len = sizeof(addr);
    EV_ASSERT_EQ_INT(getsockname(listener, (struct sockaddr *)&addr, &len), 0);
    cfg.port = ntohs(addr.sin_port);
    EV_ASSERT_TRUE(cfg.port != 0);
    EV_ASSERT_EQ_INT(eventora_server_listen(cfg.host, cfg.port), -1);
    EV_ASSERT_EQ_INT(errno, EADDRINUSE);

    for (int i = 0; i < 2; ++i) {
        int client = eventora_client_connect(&cfg);
        EV_ASSERT_TRUE(client >= 0);
        int peer = eventora_server_accept(listener);
        EV_ASSERT_TRUE(peer >= 0);
        flags = fcntl(peer, F_GETFL);
        EV_ASSERT_TRUE(flags >= 0 && (flags & O_NONBLOCK));

        struct sockaddr_in remote;
        len = sizeof(remote);
        EV_ASSERT_EQ_INT(getpeername(peer, (struct sockaddr *)&remote, &len), 0);
        len = sizeof(addr);
        EV_ASSERT_EQ_INT(getsockname(client, (struct sockaddr *)&addr, &len), 0);
        EV_ASSERT_EQ_UINT(remote.sin_port, addr.sin_port);
        EV_ASSERT_EQ_UINT(remote.sin_addr.s_addr, addr.sin_addr.s_addr);
        close(client);
        close(peer);
    }
    close(listener);
    EV_ASSERT_EQ_INT(eventora_client_connect(&cfg), -1);
    EV_ASSERT_EQ_INT(errno, ECONNREFUSED);
}

EV_TEST(test_tcp_invalid_arguments) {
    EV_ASSERT_EQ_INT(eventora_server_listen("invalid", 0), -1);
    EV_ASSERT_EQ_INT(errno, EINVAL);
    EV_ASSERT_EQ_INT(eventora_server_accept(-1), -1);
    EV_ASSERT_EQ_INT(errno, EBADF);
    EV_ASSERT_EQ_INT(eventora_client_connect(NULL), -1);
    EV_ASSERT_EQ_INT(errno, EINVAL);
    eventora_client_config_t cfg = eventora_client_config_default();
    cfg.host = "127.0.0.999";
    EV_ASSERT_EQ_INT(eventora_client_connect(&cfg), -1);
    EV_ASSERT_EQ_INT(errno, EINVAL);
}

int main(void) {
    EV_RUN_TEST(test_tcp_connect_accept_and_reconnect);
    EV_RUN_TEST(test_tcp_invalid_arguments);
    EV_TEST_SUMMARY();
}
