#ifndef EVENTORA_COMMON_TLS_H
#define EVENTORA_COMMON_TLS_H

#include <openssl/ssl.h>

#define EVENTORA_TLS_TIMEOUT_MS 10000

SSL_CTX *eventora_tls_server_context(const char *cert, const char *key);
SSL *eventora_tls_client_new(int fd, const char *host, const char *ca);

/* Chuyển kết quả SSL_get_error() thành sự kiện poll, 0 nếu không thể thử lại. */
short eventora_tls_want(int ssl_error);

#endif
