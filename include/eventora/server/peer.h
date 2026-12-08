#ifndef EVENTORA_SERVER_PEER_H
#define EVENTORA_SERVER_PEER_H

#include "eventora/common/clock.h"
#include "eventora/server/pool.h"

#include <poll.h>
#include <sys/socket.h>

typedef enum {
    EVENTORA_OPEN,
    EVENTORA_HANDSHAKE,
    EVENTORA_EOF,
    EVENTORA_OVERSIZE,
    EVENTORA_IDLE,
    EVENTORA_SHUTDOWN,
    EVENTORA_DRAINING
} eventora_peer_state_t;

/* Chỉ luồng mạng sở hữu phiên, socket, inbox và hai bộ đệm. */
typedef struct eventora_peer {
    eventora_rx_buf_t rx;
    eventora_tx_buf_t tx;
    struct ssl_st *tls;
    size_t tls_write_len;
    short tls_write_wait;
    bool tls_read_wants_write;
    int64_t deadline_ms;
    int64_t started_ms;
    struct sockaddr_storage remote;
    const char *close_reason;
    uint64_t conn_id;
    size_t slot;
    eventora_peer_state_t state;
    eventora_pool_t *pool;
    eventora_sessions_t *sessions;
    eventora_identity_t identity;
    eventora_job_t *inbox[EVENTORA_MAX_INBOX_FRAMES];
    size_t head;
    size_t queued;
    bool scheduled;
    bool dirty;
} eventora_peer_t;

void eventora_peer_init(eventora_peer_t *peer, int64_t now_ms, eventora_pool_t *pool,
                        uint64_t conn_id, size_t slot);
void eventora_peer_destroy(eventora_peer_t *peer);
bool eventora_peer_replaced(eventora_peer_t *peer, int64_t now_ms);
void eventora_peer_shutdown(eventora_peer_t *peer, int64_t now_ms);

/* Worker chỉ đọc yêu cầu và ghi kết quả vào job. */
void eventora_handle_request(eventora_job_t *job, sqlite3 *db);
/* Chỉ phía server cấp đồng hồ và số vòng băm, không đọc từ bản tin. */
void eventora_handle_request_with_policy(eventora_job_t *job, sqlite3 *db,
                                         const eventora_clock_t *clock, unsigned iterations);

/* Bỏ qua kết quả cũ khi một client mới đã chiếm cùng vị trí trong poll. */
bool eventora_peer_complete(eventora_peer_t *peer, const eventora_job_t *job, int64_t now_ms);

/* Trả về false khi luồng mạng cần đóng socket và giải phóng kết nối. */
bool eventora_peer_step(eventora_peer_t *peer, struct pollfd *socket, int64_t now_ms);

#endif
