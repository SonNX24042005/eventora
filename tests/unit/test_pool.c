#include "eventora/server/peer.h"
#include "test_framework.h"

#include <semaphore.h>

static sem_t started, resume;

static void slow_login(eventora_job_t *job, sqlite3 *db) {
    if (strcmp(job->line, "LOGIN") == 0) {
        sem_post(&started);
        sem_wait(&resume);
    }
    eventora_handle_request(job, db);
}

static eventora_job_t *wait_for_result(eventora_pool_t *pool) {
    struct pollfd done = {.fd = eventora_pool_fd(pool), .events = POLLIN};
    while (poll(&done, 1, 2000) == 1) {
        eventora_job_t *result = eventora_pool_collect(pool);
        if (result) {
            return result;
        }
    }
    return NULL;
}

EV_TEST(test_busy_auth_worker_does_not_block_ping) {
    EV_ASSERT_EQ_INT(sem_init(&started, 0, 0), 0);
    EV_ASSERT_EQ_INT(sem_init(&resume, 0, 0), 0);
    eventora_pool_t *pool = eventora_pool_create(1, 1, NULL, slow_login);
    EV_ASSERT_TRUE(pool != NULL);
    const char *lines[] = {"LOGIN", "REGISTER|name=a", "CHANGE_PASSWORD", "PING"};
    eventora_job_t *jobs[4];
    for (size_t i = 0; i < 4; ++i) {
        jobs[i] = eventora_job_new(lines[i], strlen(lines[i]));
        EV_ASSERT_TRUE(jobs[i] && eventora_pool_submit(pool, jobs[i]));
        if (i == 0) {
            EV_ASSERT_EQ_INT(sem_wait(&started), 0);
        }
    }
    /* Chỉ PING được hoàn tất khi luồng xác thực còn đang bận. */
    eventora_job_t *first = wait_for_result(pool);
    sem_post(&resume);
    EV_ASSERT_TRUE(first == jobs[3] && first->next == NULL);
    EV_ASSERT_TRUE(first->renew_idle);
    eventora_job_free(first);
    size_t received = 0;
    while (received < 3) {
        eventora_job_t *job = wait_for_result(pool);
        EV_ASSERT_TRUE(job != NULL);
        while (job) {
            eventora_job_t *next = job->next;
            EV_ASSERT_TRUE(received < 3 && job == jobs[received]);
            ++received;
            eventora_job_free(job);
            job = next;
        }
    }
    eventora_pool_destroy(pool);
    sem_destroy(&started);
    sem_destroy(&resume);
}

EV_TEST(test_pool_capacity_and_cleanup) {
    EV_ASSERT_TRUE(eventora_pool_create(0, 1, NULL, eventora_handle_request) == NULL);
    EV_ASSERT_TRUE(eventora_pool_create(1, 0, NULL, eventora_handle_request) == NULL);
    EV_ASSERT_TRUE(eventora_job_new("", EVENTORA_MAX_FRAME_SIZE) == NULL);
    eventora_pool_t *pool = eventora_pool_create(2, 1, NULL, eventora_handle_request);
    EV_ASSERT_TRUE(pool != NULL);
    for (size_t i = 0; i < EVENTORA_MAX_CLIENTS; ++i) {
        eventora_job_t *job = eventora_job_new("PING", 4);
        EV_ASSERT_TRUE(job && eventora_pool_submit(pool, job));
    }
    eventora_job_t *extra = eventora_job_new("PING", 4);
    EV_ASSERT_TRUE(extra != NULL);
    EV_ASSERT_FALSE(eventora_pool_submit(pool, extra));
    eventora_job_free(extra);
    eventora_pool_destroy(pool);
}

EV_TEST(test_ignore_result_from_previous_connection) {
    eventora_peer_t peer;
    eventora_peer_init(&peer, 0, NULL, 2, 5);
    peer.scheduled = true;
    eventora_job_t *old = eventora_job_new("PING", 4);
    EV_ASSERT_TRUE(old != NULL);
    old->conn_id = 1;
    old->slot = peer.slot;
    eventora_handle_request(old, NULL);
    EV_ASSERT_TRUE(eventora_peer_complete(&peer, old, 1));
    EV_ASSERT_TRUE(peer.scheduled);
    EV_ASSERT_EQ_UINT(eventora_tx_buf_len(&peer.tx), 0);
    eventora_job_free(old);
    eventora_peer_destroy(&peer);
}

int main(void) {
    EV_RUN_TEST(test_busy_auth_worker_does_not_block_ping);
    EV_RUN_TEST(test_pool_capacity_and_cleanup);
    EV_RUN_TEST(test_ignore_result_from_previous_connection);
    EV_TEST_SUMMARY();
}
