#define _GNU_SOURCE
#include "eventora/server/push.h"
#include "eventora/server/storage.h"

#include <errno.h>
#include <openssl/crypto.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <sys/eventfd.h>
#include <unistd.h>

typedef struct job_queue {
    eventora_job_t *first;
    eventora_job_t *last;
} job_queue_t;

typedef struct worker {
    pthread_t thread;
    struct worker_group *group;
    sqlite3 *db;
} worker_t;

typedef struct worker_group {
    eventora_pool_t *pool;
    job_queue_t ready;
    pthread_cond_t available;
    worker_t *workers;
    size_t started;
} worker_group_t;

struct eventora_pool {
    pthread_mutex_t lock;
    worker_group_t groups[2];
    job_queue_t done;
    int wake_fd;
    bool stopping;
    size_t outstanding;
    eventora_handler_t handle;
};

eventora_job_t *eventora_job_new(const char *line, size_t len) {
    if (len >= EVENTORA_MAX_FRAME_SIZE) {
        return NULL;
    }
    eventora_job_t *job = malloc(sizeof(*job) + len + 1);
    if (job) {
        *job = (eventora_job_t){.len = len};
        memcpy(job->line, line, len);
        job->line[len] = '\0';
        eventora_tx_buf_init(&job->reply, EVENTORA_MAX_TX_BUFFER);
    }
    return job;
}

void eventora_job_free(eventora_job_t *job) {
    eventora_tx_buf_destroy(&job->reply);
    eventora_job_clear_pushes(job);
    OPENSSL_cleanse(job->line, job->len);
    free(job);
}

static void enqueue(job_queue_t *queue, eventora_job_t *job) {
    job->next = NULL;
    if (queue->last) {
        queue->last->next = job;
    } else {
        queue->first = job;
    }
    queue->last = job;
}

static eventora_job_t *dequeue(job_queue_t *queue) {
    eventora_job_t *job = queue->first;
    queue->first = job->next;
    if (!queue->first) {
        queue->last = NULL;
    }
    job->next = NULL;
    return job;
}

static void *worker_main(void *arg) {
    worker_t *worker = arg;
    worker_group_t *group = worker->group;
    eventora_pool_t *pool = group->pool;
    pthread_setname_np(pthread_self(), group == pool->groups ? "ev-worker" : "ev-auth");
    for (;;) {
        pthread_mutex_lock(&pool->lock);
        while (!group->ready.first && !pool->stopping) {
            pthread_cond_wait(&group->available, &pool->lock);
        }
        if (!group->ready.first) {
            pthread_mutex_unlock(&pool->lock);
            if (worker->db) {
                eventora_db_close(worker->db);
            }
            return NULL;
        }
        eventora_job_t *job = dequeue(&group->ready);
        pthread_mutex_unlock(&pool->lock);

        pool->handle(job, worker->db);

        pthread_mutex_lock(&pool->lock);
        bool notify = !pool->done.first;
        enqueue(&pool->done, job);
        pthread_mutex_unlock(&pool->lock);
        /* Một lần đánh thức đủ cho cả danh sách. EAGAIN nghĩa là đã có tín hiệu. */
        if (notify) {
            while (eventfd_write(pool->wake_fd, 1) < 0 && errno == EINTR) {}
        }
    }
}

eventora_pool_t *eventora_pool_create(size_t workers, size_t auth_workers,
                                      const char *db_path, eventora_handler_t handle) {
    if (!workers || !auth_workers || !handle) {
        return NULL;
    }
    eventora_pool_t *pool = calloc(1, sizeof(*pool));
    if (!pool) {
        return NULL;
    }
    pool->handle = handle;
    pool->wake_fd = eventfd(0, EFD_NONBLOCK | EFD_CLOEXEC);
    if (pool->wake_fd < 0 || pthread_mutex_init(&pool->lock, NULL) != 0) {
        if (pool->wake_fd >= 0) {
            close(pool->wake_fd);
        }
        free(pool);
        return NULL;
    }
    const size_t sizes[] = {workers, auth_workers};
    for (size_t i = 0; i < 2; ++i) {
        worker_group_t *group = &pool->groups[i];
        if (pthread_cond_init(&group->available, NULL) != 0) {
            eventora_pool_destroy(pool);
            return NULL;
        }
        group->pool = pool;
        group->workers = calloc(sizes[i], sizeof(worker_t));
        if (!group->workers) {
            eventora_pool_destroy(pool);
            return NULL;
        }
        for (; group->started < sizes[i]; ++group->started) {
            worker_t *worker = &group->workers[group->started];
            worker->group = group;
            /* Chuẩn bị kết nối trước khi giao quyền sở hữu cho luồng mới. */
            if (db_path && eventora_db_open(db_path, &worker->db) != SQLITE_OK) {
                eventora_pool_destroy(pool);
                return NULL;
            }
            if (pthread_create(&worker->thread, NULL, worker_main, worker) != 0) {
                if (worker->db) {
                    eventora_db_close(worker->db);
                }
                eventora_pool_destroy(pool);
                return NULL;
            }
        }
    }
    return pool;
}

int eventora_pool_fd(const eventora_pool_t *pool) {
    return pool->wake_fd;
}

static bool is_auth(const char *line) {
    size_t n = strcspn(line, "|");
    return (n == 5 && !memcmp(line, "LOGIN", n)) ||
           (n == 8 && !memcmp(line, "REGISTER", n)) ||
           (n == 15 && !memcmp(line, "CHANGE_PASSWORD", n));
}

bool eventora_pool_submit(eventora_pool_t *pool, eventora_job_t *job) {
    worker_group_t *group = &pool->groups[is_auth(job->line) ? 1 : 0];
    pthread_mutex_lock(&pool->lock);
    /* Dành thêm chỗ cho tác vụ lưu last_seen nếu mọi phiên cùng ngắt. */
    size_t limit = job->action == EV_DISCONNECT ? 2 * EVENTORA_MAX_CLIENTS : EVENTORA_MAX_CLIENTS;
    bool ok = !pool->stopping && pool->outstanding < limit;
    if (ok) {
        pool->outstanding++;
        enqueue(&group->ready, job);
        pthread_cond_signal(&group->available);
    }
    pthread_mutex_unlock(&pool->lock);
    return ok;
}

eventora_job_t *eventora_pool_collect(eventora_pool_t *pool) {
    eventfd_t count;
    while (eventfd_read(pool->wake_fd, &count) < 0 && errno == EINTR) {}
    pthread_mutex_lock(&pool->lock);
    eventora_job_t *list = pool->done.first;
    pool->done = (job_queue_t){0};
    for (eventora_job_t *j = list; j; j = j->next) {
        --pool->outstanding;
    }
    pthread_mutex_unlock(&pool->lock);
    return list;
}

void eventora_pool_destroy(eventora_pool_t *pool) {
    pthread_mutex_lock(&pool->lock);
    pool->stopping = true;
    for (size_t i = 0; i < 2; ++i) {
        if (pool->groups[i].pool) {
            pthread_cond_broadcast(&pool->groups[i].available);
        }
    }
    pthread_mutex_unlock(&pool->lock);
    for (size_t i = 0; i < 2; ++i) {
        worker_group_t *group = &pool->groups[i];
        for (size_t j = 0; j < group->started; ++j) {
            pthread_join(group->workers[j].thread, NULL);
        }
        free(group->workers);
        if (group->pool) {
            pthread_cond_destroy(&group->available);
        }
    }
    while (pool->done.first) {
        eventora_job_free(dequeue(&pool->done));
    }
    pthread_mutex_destroy(&pool->lock);
    close(pool->wake_fd);
    free(pool);
}
