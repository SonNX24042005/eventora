#include "eventora/server/push.h"

#include <stdlib.h>
#include <string.h>

typedef struct eventora_push {
    struct eventora_push *next;
    eventora_tx_buf_t wire;
    size_t count;
    int64_t ids[];
} eventora_push_t;

static int compare_id(const void *a, const void *b) {
    int64_t left = *(const int64_t *)a, right = *(const int64_t *)b;
    return (left > right) - (left < right);
}

bool eventora_job_push(eventora_job_t *job, const eventora_frame_t *frame,
                       const int64_t *user_ids, size_t count) {
    if (frame->kind != EVENTORA_FRAME_KIND_PUSH || frame->status_code == 199) return false;
    if (!count) return true;
    if (!user_ids || count > (SIZE_MAX - sizeof(eventora_push_t)) / sizeof(*user_ids)) return false;

    eventora_push_t *push = malloc(sizeof(*push) + count * sizeof(*user_ids));
    if (!push) return false;
    eventora_tx_buf_init(&push->wire, EVENTORA_MAX_FRAME_SIZE);
    if (eventora_tx_buf_append_frame(&push->wire, frame, EVENTORA_EOL_CRLF) != EVENTORA_TX_OK) {
        eventora_tx_buf_destroy(&push->wire);
        free(push);
        return false;
    }
    push->count = count;
    memcpy(push->ids, user_ids, count * sizeof(*user_ids));
    qsort(push->ids, count, sizeof(*user_ids), compare_id);
    push->next = NULL;
    /* Hủy kết bạn có thể tạo nhiều thông báo 114 liên tiếp. */
    if (job->last_push) job->last_push->next = push;
    else job->pushes = push;
    job->last_push = push;
    return true;
}

void eventora_job_clear_pushes(eventora_job_t *job) {
    while (job->pushes) {
        eventora_push_t *push = job->pushes;
        job->pushes = push->next;
        eventora_tx_buf_destroy(&push->wire);
        free(push);
    }
    job->last_push = NULL;
}

bool eventora_peer_queue_pushes(eventora_peer_t *peer, const eventora_job_t *job) {
    int64_t id = peer->identity.user_id;
    if (job->status < 200 || job->status >= 300 || peer->state != EVENTORA_OPEN ||
        !id || id == job->identity.user_id) return true;
    for (const eventora_push_t *p = job->pushes; p; p = p->next) {
        if (!bsearch(&id, p->ids, p->count, sizeof(id), compare_id)) continue;
        if (eventora_session_owner(peer->sessions, id) != peer->conn_id) return true;
        size_t len;
        const uint8_t *wire = eventora_tx_buf_peek(&p->wire, &len);
        if (eventora_tx_buf_append(&peer->tx, wire, len) != EVENTORA_TX_OK) return false;
        peer->dirty = true;
    }
    return true;
}
