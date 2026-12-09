#define _GNU_SOURCE
#include "eventora/server/server.h"
#include "eventora/common/tls.h"
#include "eventora/server/push.h"
#include "eventora/server/log.h"
#include "eventora/server/storage.h"

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <sys/signalfd.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

enum { LISTENER, WAKE, STOP, FIRST_PEER, CAPACITY = FIRST_PEER + EVENTORA_MAX_CLIENTS };

typedef struct {
    struct pollfd sockets[CAPACITY];
    eventora_peer_t *peers[CAPACITY];
    nfds_t end;
    uint64_t next_id;
    int reserve;
    eventora_pool_t *pool;
    eventora_sessions_t *sessions;
    eventora_logger_t *logger;
    SSL_CTX *tls;
} reactor_t;

static int64_t monotonic_ms(void) {
    struct timespec ts;
    clock_gettime(CLOCK_MONOTONIC, &ts);
    return (int64_t)ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

static void log_peer(reactor_t *r, size_t slot, const char *command, const char *username,
                     int status, const char *reason, eventora_log_level_t level) {
    int fd = r->sockets[slot].fd;
    eventora_peer_t *peer = r->peers[slot];
    eventora_log_record_t record = {
        .level = level, .conn_id = peer->conn_id, .fd = fd, .command = command,
        .addr = (struct sockaddr *)&peer->remote,
        .elapsed_ms = status >= 200 && peer->started_ms ? monotonic_ms() - peer->started_ms : 0,
        .username = username && *username ? username : peer->identity.username,
        .status_code = status, .reason = reason
    };
    eventora_logger_log(r->logger, EVENTORA_LOG_NONBLOCK, &record);
}

static void drop_peer(reactor_t *r, size_t slot) {
    eventora_peer_t *peer = r->peers[slot];
    log_peer(r, slot, "DISCONNECT", NULL, 0, peer->close_reason, EVENTORA_LOG_INFO);
    if (peer->identity.user_id) {
        eventora_session_remove(r->sessions, peer->identity.user_id, peer->conn_id);
        /* Xóa phiên ngay, giao việc ghi last_seen cho worker kể cả khi socket đã hỏng. */
        eventora_job_t *job = eventora_job_new("", 0);
        if (job) {
            job->action = EV_DISCONNECT;
            job->identity = peer->identity;
            job->last_seen = time(NULL);
            job->conn_id = peer->conn_id;
            if (!eventora_pool_submit(r->pool, job)) {
                eventora_job_free(job);
                job = NULL;
            }
        }
        if (!job) log_peer(r, slot, "DISCONNECT", NULL, 503, "SERVER_BUSY", EVENTORA_LOG_ERROR);
    }
    close(r->sockets[slot].fd);
    r->sockets[slot].fd = -1;
    eventora_peer_destroy(peer);
    free(peer);
    r->peers[slot] = NULL;
}

static void deliver_pushes(reactor_t *r, const eventora_job_t *job) {
    if (!job->pushes) return;
    for (size_t i = FIRST_PEER; i < r->end; ++i) {
        if (r->peers[i] && !eventora_peer_queue_pushes(r->peers[i], job)) {
            log_peer(r, i, "PUSH", NULL, 0, "SLOW_CLIENT", EVENTORA_LOG_WARN);
            drop_peer(r, i);
        }
    }
}

/* Chỉ một luồng áp dụng kết quả và đổi chủ phiên. Không tái sử dụng fd để nhận dạng. */
static void apply_result(reactor_t *r, eventora_job_t *job, int64_t now) {
    int64_t id = job->identity.user_id;
    if (job->action == EV_DISCONNECT) {
        if (job->status != 200) {
            eventora_log_record_t error = {
                .level = EVENTORA_LOG_ERROR, .fd = -1, .conn_id = job->conn_id,
                .username = job->identity.username, .command = "DISCONNECT",
                .reason = "LAST_SEEN_FAILED", .status_code = 500
            };
            eventora_logger_log(r->logger, EVENTORA_LOG_NONBLOCK, &error);
        } else if (!eventora_session_owner(r->sessions, id)) {
            deliver_pushes(r, job);
        }
        return;
    }
    /* Thay đổi đã commit vẫn có hiệu lực nếu người gửi vừa rời mạng.
     * Riêng trạng thái trực tuyến phụ thuộc vào việc đổi chủ phiên bên dưới. */
    if (job->action == EV_KEEP) deliver_pushes(r, job);
    eventora_peer_t *peer = r->peers[job->slot];
    if (!peer || job->conn_id != peer->conn_id || !peer->scheduled) return;
    if (job->command && strcmp(job->command, "PING") != 0) {
        eventora_log_level_t level = job->status >= 500 ? EVENTORA_LOG_ERROR :
                                     job->status >= 400 ? EVENTORA_LOG_WARN : EVENTORA_LOG_INFO;
        log_peer(r, job->slot, job->command, job->log_username, job->status, job->reason, level);
    }
    if (job->action == EV_LOGIN) {
        uint64_t old = eventora_session_replace(r->sessions, id, job->conn_id);
        if (old) {
            for (size_t i = FIRST_PEER; i < r->end; ++i) {
                if (r->peers[i] && r->peers[i]->conn_id == old) {
                    if (!eventora_peer_replaced(r->peers[i], now)) drop_peer(r, i);
                    break;
                }
            }
        } else {
            deliver_pushes(r, job);
        }
    } else if ((job->action == EV_LOGOUT || job->action == EV_QUIT) && id) {
        eventora_session_remove(r->sessions, id, job->conn_id);
        deliver_pushes(r, job);
    }
    if (!eventora_peer_complete(peer, job, now)) {
        log_peer(r, job->slot, "SEND", NULL, 0, "SLOW_CLIENT", EVENTORA_LOG_WARN);
        drop_peer(r, job->slot);
    }
}

static void collect_replies(reactor_t *r, int64_t now) {
    eventora_job_t *job = eventora_pool_collect(r->pool);
    while (job) {
        eventora_job_t *next = job->next;
        apply_result(r, job, now);
        eventora_job_free(job);
        job = next;
    }
}

static void reject_busy(reactor_t *r, int fd, eventora_log_level_t level) {
    eventora_log_record_t record = {
        .level = level, .fd = fd, .status_code = 503, .reason = "SERVER_BUSY",
        .command = "ACCEPT"
    };
    eventora_logger_log(r->logger, EVENTORA_LOG_NONBLOCK, &record);
    if (fd >= 0 && r->tls) {
        /* Chưa bắt tay nên không thể gửi 503 qua kênh đã xác thực. */
        close(fd);
    } else if (fd >= 0) {
        const char busy[] = "503|SERVER_BUSY\r\n";
        send(fd, busy, sizeof(busy) - 1, MSG_NOSIGNAL);
        close(fd);
    }
}

static bool accept_ready(reactor_t *r, size_t max_clients) {
    int listener = r->sockets[LISTENER].fd;
    /* Giới hạn số lượt accept để không bỏ đói các kết nối hiện tại. */
    for (size_t i = 0; i < 32; ++i) {
        int fd = eventora_server_accept(listener);
        if (fd < 0) {
            if (errno == EAGAIN || errno == EWOULDBLOCK) {
                return true;
            }
            if (errno == EMFILE || errno == ENFILE) {
                close(r->reserve);
                int pending = eventora_server_accept(listener);
                /* Lần accept cuối của vòng lặp có thể gặp giới hạn dù hàng chờ đã rỗng. */
                if (pending >= 0 || (errno != EAGAIN && errno != EWOULDBLOCK)) {
                    reject_busy(r, pending, EVENTORA_LOG_CRITICAL);
                }
                r->reserve = open("/dev/null", O_RDONLY | O_CLOEXEC);
                return r->reserve >= 0;
            }
            return false;
        }

        /* Giữ nguyên vị trí trong poll suốt vòng đời của kết nối. */
        size_t slot = FIRST_PEER;
        while (slot < r->end && r->peers[slot]) {
            ++slot;
        }
        if (slot >= FIRST_PEER + max_clients) {
            reject_busy(r, fd, EVENTORA_LOG_WARN);
            continue;
        }
        eventora_peer_t *peer = malloc(sizeof(*peer));
        if (!peer) {
            reject_busy(r, fd, EVENTORA_LOG_CRITICAL);
            continue;
        }
        int64_t now = monotonic_ms();
        eventora_peer_init(peer, now, r->pool, ++r->next_id, slot);
        if (r->tls) {
            peer->tls = SSL_new(r->tls);
            if (!peer->tls || SSL_set_fd(peer->tls, fd) != 1) {
                eventora_peer_destroy(peer);
                free(peer);
                reject_busy(r, fd, EVENTORA_LOG_ERROR);
                continue;
            }
            peer->state = EVENTORA_HANDSHAKE;
            peer->deadline_ms = now + EVENTORA_TLS_TIMEOUT_MS;
        }
        socklen_t remote_size = sizeof(peer->remote);
        getpeername(fd, (struct sockaddr *)&peer->remote, &remote_size);
        peer->sessions = r->sessions;
        r->peers[slot] = peer;
        r->sockets[slot] = (struct pollfd){.fd = fd, .events = POLLIN};
        if (slot == r->end) {
            ++r->end;
        }
        log_peer(r, slot, "CONNECT", NULL, 0, "ACCEPTED", EVENTORA_LOG_INFO);
        if (isatty(STDOUT_FILENO)) {
            printf("Đã nhận kết nối TCP từ client (fd %d)\n", fd);
        }
    }
    return true;
}

static int next_timeout(const reactor_t *r) {
    int timeout = -1;
    int64_t now = monotonic_ms();
    for (size_t i = FIRST_PEER; i < r->end; ++i) {
        if (r->peers[i]) {
            if (r->peers[i]->dirty) return 0;
            int64_t left = r->peers[i]->deadline_ms - now;
            if (timeout < 0 || left < timeout) {
                timeout = left <= 0 ? 0 : (int)left;
            }
        }
    }
    return timeout;
}

static int run_loop(reactor_t *r, size_t max_clients) {
    while (r->sockets[LISTENER].fd >= 0 || r->end > FIRST_PEER) {
        if (poll(r->sockets, r->end, next_timeout(r)) < 0) {
            if (errno == EINTR) {
                continue;
            }
            return 1;
        }
        int64_t now = monotonic_ms();
        if (r->sockets[STOP].revents & POLLIN) {
            struct signalfd_siginfo info;
            if (read(r->sockets[STOP].fd, &info, sizeof(info)) != sizeof(info)) {
                continue;
            }
            if (r->sockets[LISTENER].fd >= 0) {
                close(r->sockets[LISTENER].fd);
                r->sockets[LISTENER].fd = -1;
                for (size_t i = FIRST_PEER; i < r->end; ++i) {
                    if (r->peers[i]) {
                        eventora_peer_shutdown(r->peers[i], now);
                    }
                }
            }
        }
        bool pool_ready = (r->sockets[WAKE].revents & POLLIN) != 0;
        if (pool_ready) {
            collect_replies(r, now);
        }
        for (size_t i = FIRST_PEER; i < r->end; ++i) {
            eventora_peer_t *peer = r->peers[i];
            if (!peer) {
                continue;
            }
            bool retry = pool_ready && peer->queued && !peer->scheduled;
            if (!retry && !peer->dirty && !r->sockets[i].revents && now < peer->deadline_ms) {
                continue;
            }
            if (!eventora_peer_step(peer, &r->sockets[i], now)) {
                drop_peer(r, i);
            }
        }
        while (r->end > FIRST_PEER && !r->peers[r->end - 1]) {
            --r->end;
        }
        if (r->sockets[LISTENER].fd >= 0 && r->sockets[LISTENER].revents) {
            if (!(r->sockets[LISTENER].revents & POLLIN) || !accept_ready(r, max_clients)) {
                return 1;
            }
        }
    }
    return 0;
}

int eventora_server_run(int listener, int stop_fd, const eventora_server_config_t *cfg) {
    if (listener < 0 || stop_fd < 0 || !eventora_server_config_validate(cfg) ||
        cfg->max_clients > EVENTORA_MAX_CLIENTS) {
        if (listener >= 0) {
            close(listener);
        }
        return 1;
    }
    reactor_t r = {.end = FIRST_PEER, .reserve = -1};
    if (cfg->tls) {
        r.tls = eventora_tls_server_context(cfg->cert_file, cfg->key_file);
        if (!r.tls) {
            fprintf(stderr, "Không thể khởi tạo TLS. Kiểm tra chứng chỉ và khóa riêng của server.\n");
            close(listener);
            return 1;
        }
    }
    int result = 1;
    r.sockets[LISTENER] = (struct pollfd){.fd = listener, .events = POLLIN};
    r.sockets[STOP] = (struct pollfd){.fd = stop_fd, .events = POLLIN};
    r.reserve = open("/dev/null", O_RDONLY | O_CLOEXEC);
    eventora_logger_config_t log_cfg = eventora_logger_config_default();
    log_cfg.log_path = cfg->log_path;
    r.logger = eventora_logger_create(&log_cfg);
    int rc = eventora_db_init(cfg->db_path);
    r.sessions = eventora_sessions_create();
    if (rc == SQLITE_OK && r.sessions) {
        r.pool = eventora_pool_create(cfg->thread_pool_size, cfg->auth_pool_size,
                                       cfg->db_path, eventora_handle_request);
    }
    if (!r.pool) {
        eventora_log_record_t record = {
            .level = EVENTORA_LOG_CRITICAL, .fd = -1, .command = "STARTUP",
            .status_code = 500, .reason = rc == SQLITE_OK ? "POOL_INIT_FAILED" : "DB_INIT_FAILED",
            .message = rc == SQLITE_SCHEMA ? "Phiên bản lược đồ không tương thích" :
                       rc == SQLITE_OK ? "Không mở được nhóm luồng xử lý" : sqlite3_errstr(rc)
        };
        if (!r.logger || !eventora_logger_log(r.logger, EVENTORA_LOG_BLOCK, &record)) {
            fprintf(stderr, "%s: %s\n", record.reason, record.message);
        }
    }
    if (r.pool && r.logger && r.reserve >= 0) {
        r.sockets[WAKE] = (struct pollfd){.fd = eventora_pool_fd(r.pool), .events = POLLIN};
        printf("Server đang lắng nghe %s tại %s:%u\n", r.tls ? "TLS" : "TCP",
               cfg->bind_addr, (unsigned)cfg->port);
        fflush(stdout);
        result = run_loop(&r, cfg->max_clients);
    }
    if (r.sockets[LISTENER].fd >= 0) {
        close(r.sockets[LISTENER].fd);
    }
    for (size_t i = FIRST_PEER; i < r.end; ++i) {
        if (r.peers[i]) {
            drop_peer(&r, i);
        }
    }
    if (r.reserve >= 0) {
        close(r.reserve);
    }
    if (r.pool) {
        eventora_pool_destroy(r.pool);
    }
    eventora_sessions_destroy(r.sessions);
    if (r.logger) {
        eventora_logger_destroy(r.logger);
    }
    SSL_CTX_free(r.tls);
    return result;
}
