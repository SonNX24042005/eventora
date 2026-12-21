#define _POSIX_C_SOURCE 200809L
#include "eventora/client/client.h"
#include "eventora/protocol/protocol.h"

#include <errno.h>
#include <limits.h>
#include <poll.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

typedef struct {
    const eventora_client_config_t *cfg;
    int *fd;
    bool authenticated;
    bool reconnect;
    bool terminated;
    eventora_push_fn on_push;
    void *push_ctx;
    int64_t next_ping;
    /* Mỗi lệnh giữ một byte để ghép đúng phản hồi khi gửi liên tiếp. */
    eventora_tx_buf_t pending;
} client_session_t;

static int64_t now_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static ssize_t read_into(int fd, eventora_rx_buf_t *buf) {
    ssize_t n;
    do {
        n = read(fd, eventora_rx_buf_write_ptr(buf), eventora_rx_buf_avail(buf));
    } while (n < 0 && errno == EINTR);
    if (n > 0) eventora_rx_buf_commit(buf, (size_t)n);
    return n;
}

enum { ORDINARY, LOGIN, LOGOUT, HEARTBEAT };

static bool send_one(client_session_t *s, const char *line, size_t len, uint8_t kind) {
    if (eventora_tx_buf_append(&s->pending, &kind, 1) != EVENTORA_TX_OK) {
        errno = ENOBUFS;
        return false;
    }
    int error;
    if (!eventora_send_all(*s->fd, line, len, &error)) {
        errno = error;
        return false;
    }
    unsigned interval = s->cfg ? s->cfg->ping_interval_sec : EVENTORA_CLIENT_PING_INTERVAL_SEC;
    s->next_ping = now_ms() + (int64_t)interval * 1000;
    return true;
}

static bool send_commands(client_session_t *s, eventora_rx_buf_t *input) {
    char line[EVENTORA_MAX_FRAME_SIZE];
    for (;;) {
        size_t len;
        eventora_frame_status_t st = eventora_rx_buf_pop_line(input, line, sizeof(line), &len);
        if (st == EVENTORA_FRAME_INCOMPLETE) return true;
        if (st == EVENTORA_FRAME_TOO_LARGE) {
            errno = EMSGSIZE;
            return false;
        }
        if (s->reconnect) {
            *s->fd = eventora_client_connect(s->cfg);
            if (*s->fd < 0) return false;
            s->reconnect = false;
        }
        uint8_t kind = len >= 6 && !memcmp(line, "LOGIN|", 6) ? LOGIN :
                       len == 6 && !memcmp(line, "LOGOUT", 6) ? LOGOUT : ORDINARY;
        line[len] = '\n';
        if (!send_one(s, line, len + 1, kind)) return false;
    }
}

static bool visible_reply(client_session_t *s, const eventora_frame_t *frame) {
    /* Chỉ phản hồi của lệnh mới lấy một phần tử khỏi hàng đợi. */
    if (frame->kind == EVENTORA_FRAME_KIND_PUSH) {
        if (frame->status_code == 199) {
            const eventora_field_t *reason = eventora_frame_find_field(frame, "reason");
            s->reconnect = s->cfg && !s->authenticated && reason &&
                           !strcmp(reason->value, "IDLE_TIMEOUT");
            s->authenticated = false;
            s->terminated = !s->reconnect;
        }
        if (!s->on_push) return true;
        s->on_push(frame, s->push_ctx);
        return false;
    }
    if (frame->kind != EVENTORA_FRAME_KIND_RESPONSE) return true;
    size_t n;
    const uint8_t *head = eventora_tx_buf_peek(&s->pending, &n);
    if (!n) return true;
    uint8_t kind = *head;
    eventora_tx_buf_consume(&s->pending, 1);
    if (frame->status_code == 200) {
        if (kind == LOGIN) s->authenticated = true;
        if (kind == LOGOUT) s->authenticated = false;
        if (kind == HEARTBEAT) return false;
    }
    return true;
}

static bool show_replies(client_session_t *s, eventora_rx_buf_t *rx, FILE *output) {
    char line[EVENTORA_MAX_FRAME_SIZE];
    for (;;) {
        size_t len;
        eventora_frame_status_t st = eventora_rx_buf_pop_line(rx, line, sizeof(line), &len);
        if (st == EVENTORA_FRAME_INCOMPLETE) return true;
        eventora_frame_t frame;
        eventora_frame_init(&frame);
        bool valid = st == EVENTORA_FRAME_OK &&
            eventora_frame_decode_server_msg(line, len, &frame) == EVENTORA_FRAME_OK;
        bool show = valid && visible_reply(s, &frame);
        eventora_frame_destroy(&frame);
        if (!valid) {
            errno = EPROTO;
            return false;
        }
        if (show && (fprintf(output, "%s\n", line) < 0 || fflush(output) != 0)) return false;
    }
}

static bool run(client_session_t *s, int input_fd, FILE *output) {
    eventora_rx_buf_t rx, input;
    eventora_rx_buf_init(&rx);
    eventora_rx_buf_init(&input);
    for (;;) {
        struct pollfd fds[] = {
            {.fd = *s->fd, .events = POLLIN},
            {.fd = input_fd, .events = POLLIN},
        };
        int timeout = -1;
        if (input_fd >= 0 && s->authenticated && !eventora_tx_buf_len(&s->pending)) {
            int64_t left = s->next_ping - now_ms();
            timeout = left <= 0 ? 0 : left > INT_MAX ? INT_MAX : (int)left;
        }
        int ready = poll(fds, 2, timeout);
        if (ready < 0) {
            if (errno == EINTR) continue;
            return false;
        }
        if (!ready && now_ms() >= s->next_ping) {
            if (!send_one(s, "PING\n", 5, HEARTBEAT)) return false;
        }
        if (fds[0].revents) {
            ssize_t n = read_into(*s->fd, &rx);
            if (n < 0 || !show_replies(s, &rx, output)) return false;
            if (n == 0 || s->reconnect || s->terminated) {
                if (eventora_rx_buf_pending_len(&rx) != 0) {
                    errno = EPROTO;
                    return false;
                }
                if (!s->reconnect || input_fd < 0) return true;
                close(*s->fd);
                *s->fd = -1;
                eventora_tx_buf_consume(&s->pending, eventora_tx_buf_len(&s->pending));
            }
        }
        if (fds[1].revents) {
            ssize_t n = read_into(input_fd, &input);
            if (n < 0) return false;
            if (n == 0 && eventora_rx_buf_pending_len(&input)) eventora_rx_buf_push(&input, "\n", 1);
            if (!send_commands(s, &input)) return false;
            if (n == 0) {
                if (*s->fd < 0) return true;
                input_fd = -1;
                if (shutdown(*s->fd, SHUT_WR) < 0) return false;
            }
        }
    }
}

bool eventora_client_run_with_push(int *fd, const eventora_client_config_t *cfg,
                                   int input_fd, FILE *output, eventora_push_fn on_push, void *ctx) {
    client_session_t s = {.cfg = cfg, .fd = fd, .on_push = on_push, .push_ctx = ctx};
    eventora_tx_buf_init(&s.pending, EVENTORA_MAX_TX_BUFFER);
    bool ok = run(&s, input_fd, output);
    eventora_tx_buf_destroy(&s.pending);
    return ok;
}

bool eventora_client_run_configured(int *fd, const eventora_client_config_t *cfg,
                                    int input_fd, FILE *output) {
    return eventora_client_run_with_push(fd, cfg, input_fd, output, NULL, NULL);
}

bool eventora_client_run(int fd, int input_fd, FILE *output) {
    return eventora_client_run_configured(&fd, NULL, input_fd, output);
}
