#ifndef EVENTORA_COMMON_OPTIONS_H
#define EVENTORA_COMMON_OPTIONS_H

#include <stdbool.h>
#include <stdint.h>

#define EVENTORA_CLIENT_OPTIONS "[--host <tên máy hoặc IPv4>] [--port <cổng>] [--tls [--ca <tệp PEM>]]"
#define EVENTORA_SERVER_OPTIONS "[--bind <IPv4>] [--port <cổng>] [--tls --cert <tệp PEM> --key <tệp PEM>]"

typedef struct {
    const char *host, *cert, *key, *ca;
    uint16_t port;
    bool tls;
} eventora_options_t;

/* Các chuỗi mượn từ argv. host và port bằng 0 khi dùng mặc định. */
bool eventora_parse_options(eventora_options_t *out, int argc, char **argv, bool server);

#endif
