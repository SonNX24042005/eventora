#include "eventora/client/client.h"

#include "eventora/common/config.h"

#include <arpa/inet.h>
#include <errno.h>
#include <stddef.h>
#include <sys/socket.h>
#include <unistd.h>

eventora_client_config_t eventora_client_config_default(void) {
    eventora_client_config_t cfg;
    cfg.host = "127.0.0.1";
    cfg.port = (uint16_t)EVENTORA_DEFAULT_PORT;
    cfg.ping_interval_sec = EVENTORA_CLIENT_PING_INTERVAL_SEC;
    return cfg;
}

bool eventora_client_config_validate(const eventora_client_config_t *cfg) {
    if (cfg == NULL) {
        return false;
    }
    if (cfg->host == NULL || cfg->host[0] == '\0') {
        return false;
    }
    if (cfg->port == 0U) {
        return false;
    }
    if (cfg->ping_interval_sec == 0U) {
        return false;
    }
    return true;
}

int eventora_client_connect(const eventora_client_config_t *cfg) {
    struct sockaddr_in addr = {.sin_family = AF_INET};
    if (!eventora_client_config_validate(cfg) ||
        inet_pton(AF_INET, cfg->host, &addr.sin_addr) != 1) {
        errno = EINVAL;
        return -1;
    }
    addr.sin_port = htons(cfg->port);

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        return -1;
    }
    if (connect(fd, (const struct sockaddr *)&addr, sizeof(addr)) < 0) {
        int error = errno;
        close(fd);
        errno = error;
        return -1;
    }
    return fd;
}

const char *eventora_client_version(void) {
    return EVENTORA_VERSION;
}
