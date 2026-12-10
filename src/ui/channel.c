#define _POSIX_C_SOURCE 200809L
#include "channel.h"

#include <errno.h>
#include <glib-unix.h>
#include <sys/socket.h>
#include <unistd.h>

/* Thay bàn phím và stdout của CLI bằng hai chiều của một socket nội bộ.
 * Luồng này sở hữu kết nối TCP và không giữ con trỏ tới widget nào. */
typedef struct {
    eventora_client_config_t config;
    int fd;
} worker_t;

static gpointer run_client(gpointer data) {
    worker_t *worker = data;
    int tcp = eventora_client_connect(&worker->config);
    if (tcp >= 0) {
        FILE *output = fdopen(worker->fd, "w");
        if (output) {
            eventora_client_run_configured(&tcp, &worker->config, worker->fd, output);
            fclose(output);
            worker->fd = -1;
        }
        if (tcp >= 0) close(tcp);
    }
    if (worker->fd >= 0) close(worker->fd);
    g_free((gpointer)worker->config.ca_file);
    g_free((gpointer)worker->config.host);
    g_free(worker);
    return NULL;
}

void ui_channel_close(ui_channel_t *c) {
    if (c->watch) g_source_remove(c->watch);
    c->watch = 0;
    if (c->fd >= 0) close(c->fd);
    c->fd = -1;
}

static gboolean on_input(gint fd, GIOCondition condition, gpointer data) {
    (void)condition;
    ui_channel_t *c = data;
    eventora_rx_buf_t *rx = &c->incoming;
    ssize_t n = recv(fd, eventora_rx_buf_write_ptr(rx), eventora_rx_buf_avail(rx), MSG_DONTWAIT);
    if (n < 0 && (errno == EAGAIN || errno == EINTR)) return G_SOURCE_CONTINUE;
    if (n > 0) {
        eventora_rx_buf_commit(rx, (size_t)n);
        char line[EVENTORA_MAX_FRAME_SIZE];
        while (c->watch) {
            size_t len;
            eventora_frame_status_t status = eventora_rx_buf_pop_line(rx, line, sizeof(line), &len);
            if (status == EVENTORA_FRAME_INCOMPLETE) return G_SOURCE_CONTINUE;
            eventora_frame_t frame;
            eventora_frame_init(&frame);
            bool ok = status == EVENTORA_FRAME_OK &&
                eventora_frame_decode_server_msg(line, len, &frame) == EVENTORA_FRAME_OK;
            if (ok) c->receive(c->context, &frame);
            eventora_frame_destroy(&frame);
            if (!ok) break;
        }
    }
    if (c->watch) {
        ui_channel_close(c);
        c->receive(c->context, NULL);
    }
    return G_SOURCE_REMOVE;
}

static bool start_client(ui_channel_t *c) {
    int pair[2];
    if (socketpair(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC, 0, pair) != 0) return false;
    worker_t *worker = g_new0(worker_t, 1);
    worker->fd = pair[1];
    worker->config = c->config;
    worker->config.host = g_strdup(c->config.host);
    worker->config.ca_file = g_strdup(c->config.ca_file);
    c->fd = pair[0];
    eventora_rx_buf_init(&c->incoming);
    c->watch = g_unix_fd_add(c->fd, G_IO_IN | G_IO_HUP | G_IO_ERR, on_input, c);
    g_thread_unref(g_thread_new("eventora-client", run_client, worker));
    return true;
}

bool ui_channel_send(ui_channel_t *c, const eventora_frame_t *request) {
    char line[EVENTORA_MAX_FRAME_SIZE];
    size_t n;
    if (eventora_frame_encode(request, EVENTORA_EOL_LF, line, sizeof(line), &n) != EVENTORA_FRAME_OK)
        return false;
    if (c->fd < 0 && !start_client(c)) return false;
    /* Chỉ một lệnh đang chờ. Đóng kênh nếu không gửi được ngay để tránh treo GTK. */
    return send(c->fd, line, n, MSG_DONTWAIT | MSG_NOSIGNAL) == (ssize_t)n;
}
