#ifndef _WIN32
#define _POSIX_C_SOURCE 200809L
#endif

#include "eventora/protocol/protocol.h"

#include <errno.h>
#include <stdlib.h>
#include <string.h>

#ifndef _WIN32
#include <sys/socket.h>
#endif

static int64_t posix_socket_send_fn(void *ctx, const void *data, size_t len, int *out_errno) {
#ifndef _WIN32
    int fd = *(const int *)ctx;
    int flags = 0;
#ifdef MSG_NOSIGNAL
    flags = MSG_NOSIGNAL;
#endif
    ssize_t n = send(fd, data, len, flags);
    if (n < 0) {
        *out_errno = errno;
        return -1;
    }
    return (int64_t)n;
#else
    (void)ctx;
    (void)data;
    (void)len;
    *out_errno = ENOSYS;
    return -1;
#endif
}

/* ---- Bộ đệm nhận rx_buf ---- */

void eventora_rx_buf_init(eventora_rx_buf_t *rx) {
    if (rx == NULL) {
        return;
    }
    rx->len = 0U;
}

void eventora_rx_buf_reset(eventora_rx_buf_t *rx) {
    eventora_rx_buf_init(rx);
}

size_t eventora_rx_buf_pending_len(const eventora_rx_buf_t *rx) {
    return (rx != NULL) ? rx->len : 0U;
}

size_t eventora_rx_buf_avail(const eventora_rx_buf_t *rx) {
    if (rx == NULL || rx->len >= EVENTORA_MAX_FRAME_SIZE) {
        return 0U;
    }
    return EVENTORA_MAX_FRAME_SIZE - rx->len;
}

uint8_t *eventora_rx_buf_write_ptr(eventora_rx_buf_t *rx) {
    if (rx == NULL || rx->len >= EVENTORA_MAX_FRAME_SIZE) {
        return NULL;
    }
    return rx->data + rx->len;
}

bool eventora_rx_buf_commit(eventora_rx_buf_t *rx, size_t n) {
    if (rx == NULL || n > eventora_rx_buf_avail(rx)) {
        return false;
    }
    rx->len += n;
    return true;
}

bool eventora_rx_buf_has_line(const eventora_rx_buf_t *rx) {
    if (rx == NULL || rx->len == 0U) {
        return false;
    }
    return memchr(rx->data, '\n', rx->len) != NULL;
}

size_t eventora_rx_buf_push(eventora_rx_buf_t *rx, const void *data, size_t len) {
    if (rx == NULL || data == NULL || len == 0U) {
        return 0U;
    }
    size_t avail = eventora_rx_buf_avail(rx);
    size_t to_copy = (len < avail) ? len : avail;
    if (to_copy > 0U) {
        memcpy(rx->data + rx->len, data, to_copy);
        rx->len += to_copy;
    }
    return to_copy;
}

eventora_frame_status_t eventora_rx_buf_pop_line(eventora_rx_buf_t *rx,
                                                 char *out_buf,
                                                 size_t out_cap,
                                                 size_t *out_len) {
    if (out_len != NULL) {
        *out_len = 0U;
    }
    if (rx == NULL || out_buf == NULL || out_cap == 0U) {
        return EVENTORA_FRAME_MALFORMED;
    }
    if (rx->len == 0U) {
        return EVENTORA_FRAME_INCOMPLETE;
    }

    const uint8_t *nl = (const uint8_t *)memchr(rx->data, '\n', rx->len);
    if (nl == NULL) {
        if (rx->len >= EVENTORA_MAX_FRAME_SIZE) {
            rx->len = 0U;
            return EVENTORA_FRAME_TOO_LARGE;
        }
        return EVENTORA_FRAME_INCOMPLETE;
    }

    size_t nl_idx = (size_t)(nl - rx->data);
    size_t frame_bytes = nl_idx + 1U;
    size_t body_len = nl_idx;
    if (body_len > 0U && rx->data[body_len - 1U] == '\r') {
        body_len--;
    }

    if (body_len == 0U) {
        size_t rem = rx->len - frame_bytes;
        if (rem > 0U) {
            memmove(rx->data, rx->data + frame_bytes, rem);
        }
        rx->len = rem;
        out_buf[0] = '\0';
        return EVENTORA_FRAME_MALFORMED;
    }

    if (body_len >= out_cap) {
        if (out_len != NULL) {
            *out_len = body_len;
        }
        return EVENTORA_FRAME_TOO_LARGE;
    }

    memcpy(out_buf, rx->data, body_len);
    out_buf[body_len] = '\0';
    if (out_len != NULL) {
        *out_len = body_len;
    }

    size_t rem = rx->len - frame_bytes;
    if (rem > 0U) {
        memmove(rx->data, rx->data + frame_bytes, rem);
    }
    rx->len = rem;
    return EVENTORA_FRAME_OK;
}

/* ---- Bộ đệm gửi tx_buf ---- */

void eventora_tx_buf_init(eventora_tx_buf_t *tx, size_t max_size) {
    if (tx == NULL) {
        return;
    }
    tx->data = NULL;
    tx->cap = 0U;
    tx->head = 0U;
    tx->tail = 0U;
    tx->max_size = (max_size == 0U) ? EVENTORA_MAX_TX_BUFFER : max_size;
}

void eventora_tx_buf_destroy(eventora_tx_buf_t *tx) {
    if (tx == NULL) {
        return;
    }
    free(tx->data);
    tx->data = NULL;
    tx->cap = 0U;
    tx->head = 0U;
    tx->tail = 0U;
    tx->max_size = 0U;
}

size_t eventora_tx_buf_len(const eventora_tx_buf_t *tx) {
    if (tx == NULL || tx->tail <= tx->head) {
        return 0U;
    }
    return tx->tail - tx->head;
}

const uint8_t *eventora_tx_buf_peek(const eventora_tx_buf_t *tx, size_t *out_len) {
    size_t len = eventora_tx_buf_len(tx);
    if (out_len != NULL) {
        *out_len = len;
    }
    if (len == 0U) {
        return NULL;
    }
    return tx->data + tx->head;
}

void eventora_tx_buf_consume(eventora_tx_buf_t *tx, size_t n) {
    if (tx == NULL || n == 0U) {
        return;
    }
    size_t unread = eventora_tx_buf_len(tx);
    if (n >= unread) {
        tx->head = 0U;
        tx->tail = 0U;
    } else {
        tx->head += n;
    }
}

eventora_tx_status_t eventora_tx_buf_append(eventora_tx_buf_t *tx, const void *data, size_t len) {
    if (tx == NULL) {
        return EVENTORA_TX_ERR_INVALID;
    }
    if (len == 0U) {
        return EVENTORA_TX_OK;
    }
    if (data == NULL) {
        return EVENTORA_TX_ERR_INVALID;
    }
    size_t max_size = (tx->max_size == 0U) ? EVENTORA_MAX_TX_BUFFER : tx->max_size;
    size_t unread = eventora_tx_buf_len(tx);
    if (len > max_size || unread > max_size - len) {
        return EVENTORA_TX_ERR_OVERFLOW;
    }

    size_t tail_avail = (tx->cap >= tx->tail) ? (tx->cap - tx->tail) : 0U;
    if (len > tail_avail) {
        if (tx->head > 0U && unread > 0U) {
            memmove(tx->data, tx->data + tx->head, unread);
        }
        tx->head = 0U;
        tx->tail = unread;

        if (len > tx->cap - tx->tail) {
            size_t needed = unread + len;
            size_t new_cap = (tx->cap > 0U) ? tx->cap : 4096U;
            if (new_cap > max_size) {
                new_cap = max_size;
            }
            while (new_cap < needed) {
                if (new_cap > max_size / 2U) {
                    new_cap = max_size;
                    break;
                }
                new_cap *= 2U;
            }
            if (new_cap < needed) {
                new_cap = needed;
            }
            uint8_t *new_data = (uint8_t *)realloc(tx->data, new_cap);
            if (new_data == NULL) {
                return EVENTORA_TX_ERR_NOMEM;
            }
            tx->data = new_data;
            tx->cap = new_cap;
        }
    }

    memcpy(tx->data + tx->tail, data, len);
    tx->tail += len;
    return EVENTORA_TX_OK;
}

eventora_tx_status_t eventora_tx_buf_append_frame(eventora_tx_buf_t *tx,
                                                  const eventora_frame_t *frame,
                                                  eventora_eol_t eol) {
    if (tx == NULL || frame == NULL) {
        return EVENTORA_TX_ERR_INVALID;
    }
    char wire[EVENTORA_MAX_FRAME_SIZE];
    size_t wire_len = 0U;
    eventora_frame_status_t st = eventora_frame_encode(frame, eol, wire, sizeof(wire), &wire_len);
    if (st != EVENTORA_FRAME_OK) {
        return EVENTORA_TX_ERR_FRAME;
    }
    return eventora_tx_buf_append(tx, wire, wire_len);
}

eventora_tx_status_t eventora_tx_buf_append_frames(eventora_tx_buf_t *tx,
                                                   const eventora_frame_t *frames,
                                                   size_t count,
                                                   eventora_eol_t eol) {
    if (tx == NULL) {
        return EVENTORA_TX_ERR_INVALID;
    }
    if (count == 0U) {
        return EVENTORA_TX_OK;
    }
    if (frames == NULL) {
        return EVENTORA_TX_ERR_INVALID;
    }

    size_t max_size = (tx->max_size == 0U) ? EVENTORA_MAX_TX_BUFFER : tx->max_size;
    size_t unread = eventora_tx_buf_len(tx);
    if (unread >= max_size) {
        return EVENTORA_TX_ERR_OVERFLOW;
    }

    eventora_tx_buf_t staging;
    eventora_tx_buf_init(&staging, max_size - unread);

    char wire[EVENTORA_MAX_FRAME_SIZE];
    for (size_t i = 0U; i < count; i++) {
        size_t wire_len = 0U;
        eventora_frame_status_t st =
            eventora_frame_encode(&frames[i], eol, wire, sizeof(wire), &wire_len);
        if (st != EVENTORA_FRAME_OK) {
            eventora_tx_buf_destroy(&staging);
            return EVENTORA_TX_ERR_FRAME;
        }
        eventora_tx_status_t app_st = eventora_tx_buf_append(&staging, wire, wire_len);
        if (app_st != EVENTORA_TX_OK) {
            eventora_tx_buf_destroy(&staging);
            return app_st;
        }
    }

    size_t total_len = 0U;
    const uint8_t *block = eventora_tx_buf_peek(&staging, &total_len);
    eventora_tx_status_t res = eventora_tx_buf_append(tx, block, total_len);
    eventora_tx_buf_destroy(&staging);
    return res;
}

eventora_tx_flush_status_t eventora_tx_buf_flush_with_fn(eventora_tx_buf_t *tx,
                                                         eventora_send_fn send_fn,
                                                         void *ctx,
                                                         int *out_errno) {
    if (out_errno != NULL) {
        *out_errno = 0;
    }
    if (tx == NULL || send_fn == NULL) {
        if (out_errno != NULL) {
            *out_errno = EINVAL;
        }
        return EVENTORA_TX_FLUSH_ERROR;
    }

    while (eventora_tx_buf_len(tx) > 0U) {
        size_t unread = 0U;
        const uint8_t *ptr = eventora_tx_buf_peek(tx, &unread);
        int err = 0;
        int64_t sent = send_fn(ctx, ptr, unread, &err);
        if (sent > 0) {
            size_t adv = ((size_t)sent > unread) ? unread : (size_t)sent;
            eventora_tx_buf_consume(tx, adv);
            continue;
        }
        if (sent == 0) {
            if (out_errno != NULL) {
                *out_errno = (err != 0) ? err : EPIPE;
            }
            return EVENTORA_TX_FLUSH_ERROR;
        }
        if (err == EINTR) {
            continue;
        }
        if (err == EAGAIN || err == EWOULDBLOCK) {
            return EVENTORA_TX_FLUSH_WOULDBLOCK;
        }
        if (out_errno != NULL) {
            *out_errno = (err != 0) ? err : EIO;
        }
        return EVENTORA_TX_FLUSH_ERROR;
    }

    return EVENTORA_TX_FLUSH_DONE;
}

eventora_tx_flush_status_t eventora_tx_buf_flush_fd(eventora_tx_buf_t *tx,
                                                    int fd,
                                                    int *out_errno) {
    return eventora_tx_buf_flush_with_fn(tx, posix_socket_send_fn, &fd, out_errno);
}

/* ---- Hàm send_all cho client blocking ---- */

bool eventora_send_all_with_fn(const void *data,
                               size_t len,
                               eventora_send_fn send_fn,
                               void *ctx,
                               int *out_errno) {
    if (out_errno != NULL) {
        *out_errno = 0;
    }
    if (len == 0U) {
        return true;
    }
    if (data == NULL || send_fn == NULL) {
        if (out_errno != NULL) {
            *out_errno = EINVAL;
        }
        return false;
    }

    const uint8_t *ptr = (const uint8_t *)data;
    size_t sent_total = 0U;
    while (sent_total < len) {
        int err = 0;
        int64_t n = send_fn(ctx, ptr + sent_total, len - sent_total, &err);
        if (n > 0) {
            size_t adv = (size_t)n;
            if (adv > len - sent_total) {
                adv = len - sent_total;
            }
            sent_total += adv;
            continue;
        }
        if (n == 0) {
            if (out_errno != NULL) {
                *out_errno = (err != 0) ? err : EPIPE;
            }
            return false;
        }
        if (err == EINTR) {
            continue;
        }
        if (out_errno != NULL) {
            *out_errno = (err != 0) ? err : EIO;
        }
        return false;
    }

    return true;
}

bool eventora_send_all(int fd, const void *data, size_t len, int *out_errno) {
    return eventora_send_all_with_fn(data, len, posix_socket_send_fn, &fd, out_errno);
}
