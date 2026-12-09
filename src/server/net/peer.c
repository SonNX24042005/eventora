#include "eventora/server/peer.h"
#include "eventora/common/tls.h"
#include <openssl/err.h>

#include <errno.h>
#include <string.h>
#include <sys/socket.h>

void eventora_peer_init(eventora_peer_t *peer, int64_t now_ms, eventora_pool_t *pool,
                        uint64_t conn_id, size_t slot) {
    peer->tls = NULL;
    peer->tls_write_len = 0;
    peer->tls_write_wait = 0;
    peer->tls_read_wants_write = false;
    eventora_rx_buf_init(&peer->rx);
    eventora_tx_buf_init(&peer->tx, EVENTORA_MAX_TX_BUFFER);
    peer->deadline_ms = now_ms + EVENTORA_ANON_IDLE_TIMEOUT_SEC * 1000;
    peer->started_ms = 0;
    peer->remote = (struct sockaddr_storage){0};
    peer->close_reason = "CONNECTION_LOST";
    peer->conn_id = conn_id;
    peer->slot = slot;
    peer->state = EVENTORA_OPEN;
    peer->pool = pool;
    peer->sessions = NULL;
    peer->identity = (eventora_identity_t){0};
    peer->head = peer->queued = 0;
    peer->scheduled = peer->dirty = false;
}

static eventora_job_t *pop_job(eventora_peer_t *peer) {
    eventora_job_t *job = peer->inbox[peer->head];
    peer->head = (peer->head + 1) % EVENTORA_MAX_INBOX_FRAMES;
    --peer->queued;
    return job;
}

void eventora_peer_destroy(eventora_peer_t *peer) {
    while (peer->queued) {
        eventora_job_free(pop_job(peer));
    }
    SSL_free(peer->tls);
    eventora_tx_buf_destroy(&peer->tx);
}

static void begin_close(eventora_peer_t *peer, eventora_peer_state_t state, int64_t now_ms) {
    peer->state = state;
    peer->deadline_ms = now_ms + EVENTORA_CLOSE_DRAIN_TIMEOUT_SEC * 1000;
}

void eventora_peer_shutdown(eventora_peer_t *peer, int64_t now_ms) {
    if (peer->state == EVENTORA_HANDSHAKE) {
        peer->close_reason = "SERVER_SHUTDOWN";
        peer->state = EVENTORA_DRAINING;
        peer->deadline_ms = now_ms;
        return;
    }
    if (peer->state == EVENTORA_OPEN || peer->state == EVENTORA_EOF) {
        peer->close_reason = "SERVER_SHUTDOWN";
        begin_close(peer, EVENTORA_SHUTDOWN, now_ms);
        peer->dirty = true;
    }
}

static bool queue_reply(eventora_tx_buf_t *tx, int code, const char *reason,
                        const char *key, const char *value) {
    eventora_frame_t reply;
    eventora_frame_init(&reply);
    bool ok = code < 200 ? eventora_frame_set_push(&reply, code, reason)
                         : eventora_frame_set_response(&reply, code, reason);
    if (ok && key != NULL) {
        ok = eventora_frame_add_field(&reply, key, value);
    }
    if (ok) {
        ok = eventora_tx_buf_append_frame(tx, &reply, EVENTORA_EOL_CRLF) == EVENTORA_TX_OK;
    }
    eventora_frame_destroy(&reply);
    return ok;
}

/* Khi đóng chủ động, bỏ cả những lệnh đã nhận sau QUIT hoặc lần sai cuối. */
static void stop_commands(eventora_peer_t *peer, int64_t now_ms) {
    begin_close(peer, EVENTORA_DRAINING, now_ms);
    peer->scheduled = false;
    peer->dirty = true;
    while (peer->queued) eventora_job_free(pop_job(peer));
}

bool eventora_peer_replaced(eventora_peer_t *peer, int64_t now_ms) {
    stop_commands(peer, now_ms);
    peer->identity.user_id = 0;
    peer->close_reason = "LOGGED_IN_ELSEWHERE";
    return queue_reply(&peer->tx, 199, "PUSH_SESSION_TERMINATED", "reason", "LOGGED_IN_ELSEWHERE");
}

bool eventora_peer_complete(eventora_peer_t *peer, const eventora_job_t *job, int64_t now_ms) {
    if (job->conn_id != peer->conn_id || !peer->scheduled) {
        return true;
    }
    peer->scheduled = false;
    peer->dirty = true;
    peer->identity = job->identity;
    if (job->action == EV_LOGOUT || job->action == EV_QUIT) {
        peer->identity.user_id = 0;
        if (job->action == EV_LOGOUT) peer->identity.username[0] = 0;
    }
    if (job->renew_idle && (peer->state == EVENTORA_OPEN || peer->state == EVENTORA_EOF)) {
        unsigned seconds = peer->identity.user_id ? EVENTORA_AUTH_IDLE_TIMEOUT_SEC
                                                  : EVENTORA_ANON_IDLE_TIMEOUT_SEC;
        peer->deadline_ms = now_ms + seconds * 1000;
    }
    size_t len;
    const uint8_t *data = eventora_tx_buf_peek(&job->reply, &len);
    if (!len) {
        return queue_reply(&peer->tx, 500, "INTERNAL_ERROR", NULL, NULL);
    }
    if (eventora_tx_buf_append(&peer->tx, data, len) != EVENTORA_TX_OK) return false;
    if (job->action == EV_QUIT || job->action == EV_ATTEMPT_LIMIT) {
        stop_commands(peer, now_ms);
        peer->close_reason = job->action == EV_QUIT ? "QUIT" : "TOO_MANY_FAILED_ATTEMPTS";
        if (job->action == EV_ATTEMPT_LIMIT) {
            return queue_reply(&peer->tx, 199, "PUSH_SESSION_TERMINATED",
                               "reason", "TOO_MANY_FAILED_ATTEMPTS");
        }
    }
    return true;
}

static bool inbox_full(const eventora_peer_t *peer) {
    return peer->queued + peer->scheduled >= EVENTORA_MAX_INBOX_FRAMES;
}

/* Khi inbox đầy, các byte còn lại nằm trong rx cho tới lượt hoàn tất kế tiếp. */
static bool split_lines(eventora_peer_t *peer, int64_t now_ms) {
    char line[EVENTORA_MAX_FRAME_SIZE];
    while (!inbox_full(peer)) {
        size_t len;
        eventora_frame_status_t st =
            eventora_rx_buf_pop_line(&peer->rx, line, sizeof(line), &len);
        if (st == EVENTORA_FRAME_INCOMPLETE) {
            break;
        }
        if (st == EVENTORA_FRAME_TOO_LARGE) {
            peer->close_reason = "FRAME_TOO_LARGE";
            begin_close(peer, EVENTORA_OVERSIZE, now_ms);
            break;
        }
        eventora_job_t *job = eventora_job_new(line, len);
        if (!job) {
            return false;
        }
        job->conn_id = peer->conn_id;
        job->slot = peer->slot;
        peer->inbox[(peer->head + peer->queued) % EVENTORA_MAX_INBOX_FRAMES] = job;
        ++peer->queued;
    }
    return true;
}

/* Một bước bắt tay cho mỗi lượt poll. Không đọc lệnh khi TLS chưa sẵn sàng. */
static bool handshake(eventora_peer_t *peer, struct pollfd *socket, int64_t now) {
    ERR_clear_error();
    int rc = SSL_accept(peer->tls);
    if (rc != 1) {
        socket->events = eventora_tls_want(SSL_get_error(peer->tls, rc));
        if (!socket->events) peer->close_reason = "TLS_HANDSHAKE_FAILED";
        return socket->events != 0;
    }
    peer->state = EVENTORA_OPEN;
    peer->deadline_ms = now + EVENTORA_ANON_IDLE_TIMEOUT_SEC * 1000;
    socket->events = POLLIN;
    return true;
}

/* tx có thể được cấp phát lại hoặc nối thêm thông báo khi đang chờ poll.
 * Giữ nguyên số byte đầu đã đưa cho SSL_write tới khi ghi xong. */
static int64_t tls_send(void *ctx, const void *data, size_t len, int *error) {
    eventora_peer_t *peer = ctx;
    if (!peer->tls_write_len) peer->tls_write_len = len > 16384 ? 16384 : len;
    ERR_clear_error();
    int n = SSL_write(peer->tls, data, (int)peer->tls_write_len);
    if (n > 0) {
        peer->tls_write_len = 0;
        peer->tls_write_wait = 0;
        return n;
    }
    peer->tls_write_wait = eventora_tls_want(SSL_get_error(peer->tls, n));
    *error = peer->tls_write_wait ? EAGAIN : EIO;
    return -1;
}

static bool receive_lines(eventora_peer_t *peer, int fd) {
    eventora_rx_buf_t *rx = &peer->rx;
    size_t avail = eventora_rx_buf_avail(rx);
    size_t len = avail < 8192 ? avail : 8192;
    ssize_t n;
    if (peer->tls) {
        peer->tls_read_wants_write = false;
        ERR_clear_error();
        n = SSL_read(peer->tls, eventora_rx_buf_write_ptr(rx), (int)len);
        if (n <= 0) {
            int error = SSL_get_error(peer->tls, (int)n);
            peer->tls_read_wants_write = error == SSL_ERROR_WANT_WRITE;
            if (peer->tls_read_wants_write || error == SSL_ERROR_WANT_READ) return true;
            if (error != SSL_ERROR_ZERO_RETURN) return false;
            n = 0;
        }
    } else {
        n = recv(fd, eventora_rx_buf_write_ptr(rx), len, 0);
        if (n < 0) return errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK;
    }
    if (!n) {
        /* Client chỉ đóng chiều gửi. Còn lệnh đang chạy thì giữ hạn chờ của phiên. */
        peer->close_reason = "EOF";
        peer->state = EVENTORA_EOF;
        return true;
    }
    return eventora_rx_buf_commit(rx, (size_t)n);
}

static bool finish_replies(eventora_peer_t *peer, int64_t now_ms) {
    eventora_peer_state_t state = peer->state;
    begin_close(peer, EVENTORA_DRAINING, now_ms);
    if (state == EVENTORA_OVERSIZE) {
        return queue_reply(&peer->tx, 400, "FRAME_TOO_LARGE", NULL, NULL);
    }
    if (state == EVENTORA_IDLE || state == EVENTORA_SHUTDOWN) {
        return queue_reply(&peer->tx, 199, "PUSH_SESSION_TERMINATED", "reason",
                           state == EVENTORA_IDLE ? "IDLE_TIMEOUT" : "SERVER_SHUTDOWN");
    }
    return true;
}

bool eventora_peer_step(eventora_peer_t *peer, struct pollfd *socket, int64_t now_ms) {
    peer->dirty = false;
    if (socket->revents & (POLLERR | POLLNVAL | POLLHUP)) {
        return false;
    }
    if (now_ms >= peer->deadline_ms) {
        if (peer->state == EVENTORA_HANDSHAKE) peer->close_reason = "TLS_HANDSHAKE_TIMEOUT";
        if (peer->state != EVENTORA_OPEN) {
            return false;
        }
        peer->close_reason = "IDLE_TIMEOUT";
        begin_close(peer, EVENTORA_IDLE, now_ms);
    }
    if (peer->state == EVENTORA_HANDSHAKE) {
        if (!handshake(peer, socket, now_ms)) return false;
        if (peer->state == EVENTORA_HANDSHAKE) return true;
    }
    if (peer->state == EVENTORA_OPEN && !split_lines(peer, now_ms)) return false;
    bool readable = socket->revents & (peer->tls_read_wants_write ? POLLOUT : POLLIN);
    while (peer->state == EVENTORA_OPEN && !peer->tls_write_wait && !inbox_full(peer) &&
           (readable || (peer->tls && SSL_pending(peer->tls) > 0))) {
        if (!receive_lines(peer, socket->fd)) return false;
        if (peer->tls_read_wants_write) break;
        if (peer->state == EVENTORA_OPEN && !split_lines(peer, now_ms)) return false;
        /* Một bản ghi TLS có thể còn dữ liệu dù socket đã hết byte để đọc. */
        readable = false;
    }

    /* Tối đa một yêu cầu đang chạy trên mỗi phiên, kể cả khi đổi nhóm luồng. */
    if (!peer->scheduled && peer->queued) {
        /* Việc của kết nối vừa đóng có thể còn chiếm chỗ. Thử lại khi pool báo xong. */
        /* Chụp trạng thái lúc giao việc để lệnh đứng sau LOGIN thấy đúng phiên. */
        eventora_job_t *job = peer->inbox[peer->head];
        job->identity = peer->identity;
        job->sessions = peer->sessions;
        if (eventora_pool_submit(peer->pool, job)) {
            pop_job(peer);
            peer->started_ms = now_ms;
            peer->scheduled = true;
        }
    }
    if (peer->state != EVENTORA_OPEN && peer->state != EVENTORA_DRAINING &&
        !peer->scheduled && !peer->queued && !finish_replies(peer, now_ms)) {
        return false;
    }

    socket->events = peer->state == EVENTORA_OPEN && !inbox_full(peer) ? POLLIN : 0;
    if (peer->tls_read_wants_write && peer->state == EVENTORA_OPEN) {
        socket->events = POLLOUT;
        return true;
    }
    if (eventora_tx_buf_len(&peer->tx) != 0) {
        if (peer->tls_write_wait && !(socket->revents & peer->tls_write_wait)) {
            socket->events = peer->tls_write_wait;
            return true;
        }
        eventora_tx_flush_status_t status = peer->tls ?
            eventora_tx_buf_flush_with_fn(&peer->tx, tls_send, peer, NULL) :
            eventora_tx_buf_flush_fd(&peer->tx, socket->fd, NULL);
        if (status == EVENTORA_TX_FLUSH_ERROR) {
            return false;
        }
        if (status == EVENTORA_TX_FLUSH_WOULDBLOCK) {
            if (peer->tls) socket->events = peer->tls_write_wait;
            else socket->events |= POLLOUT;
        } else if (peer->tls && peer->state == EVENTORA_OPEN && !inbox_full(peer) &&
                   SSL_pending(peer->tls) > 0) {
            /* SSL_write có thể đã đọc thêm dữ liệu trong lúc chờ ghi. */
            peer->dirty = true;
        }
    }
    if (peer->tls && peer->state == EVENTORA_DRAINING && !socket->events) {
        ERR_clear_error();
        int rc = SSL_shutdown(peer->tls);
        if (rc < 0) socket->events = eventora_tls_want(SSL_get_error(peer->tls, rc));
    }
    return peer->scheduled || peer->queued || socket->events != 0;
}
