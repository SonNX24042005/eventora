#define _POSIX_C_SOURCE 200809L
#include "eventora/client/client.h"

#include "eventora/common/config.h"

#include "eventora/common/options.h"

#include <arpa/inet.h>
#include <netdb.h>
#include <string.h>
#include <errno.h>
#include <stddef.h>
#include <sys/socket.h>
#include <unistd.h>

eventora_client_config_t eventora_client_config_default(void) {
    eventora_client_config_t cfg = {0};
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
    return !cfg->ca_file || (cfg->tls && *cfg->ca_file);
}

bool eventora_client_options(eventora_client_config_t *cfg, int argc, char **argv) {
    eventora_options_t options;
    if (!eventora_parse_options(&options, argc, argv, false)) return false;
    *cfg = eventora_client_config_default();
    if (options.host) cfg->host = options.host;
    if (options.port) cfg->port = options.port;
    cfg->tls = options.tls;
    cfg->ca_file = options.ca;
    return eventora_client_config_validate(cfg);
}

int eventora_client_connect(const eventora_client_config_t *cfg) {
    if (!eventora_client_config_validate(cfg)) {
        errno = EINVAL;
        return -1;
    }
    struct in_addr ip;
    if (strspn(cfg->host, ".0123456789") == strlen(cfg->host) &&
        inet_pton(AF_INET, cfg->host, &ip) != 1) {
        errno = EINVAL;
        return -1;
    }
    struct addrinfo hints = {.ai_family = AF_INET, .ai_socktype = SOCK_STREAM, .ai_flags = AI_NUMERICSERV};
    char service[6];
    snprintf(service, sizeof(service), "%u", (unsigned)cfg->port);
    struct addrinfo *addresses;
    if (getaddrinfo(cfg->host, service, &hints, &addresses) != 0) {
        errno = EHOSTUNREACH;
        return -1;
    }
    int fd = -1, error = ECONNREFUSED;
    for (struct addrinfo *a = addresses; a; a = a->ai_next) {
        fd = socket(a->ai_family, a->ai_socktype, a->ai_protocol);
        if (fd >= 0 && connect(fd, a->ai_addr, a->ai_addrlen) == 0) break;
        error = errno;
        if (fd >= 0) close(fd);
        fd = -1;
    }
    freeaddrinfo(addresses);
    if (fd < 0) errno = error;
    return fd;
}

const char *eventora_client_version(void) {
    return EVENTORA_VERSION;
}
