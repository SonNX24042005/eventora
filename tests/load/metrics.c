#define _POSIX_C_SOURCE 200809L
#include "metrics.h"

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <time.h>

typedef struct {
    int64_t *samples;
    size_t capacity, ok, busy, errors;
} metric_t;

static metric_t metrics[COMMANDS];
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static const char *const names[] = {
    "PING", "GET_EVENTS", "GET_EVENT_DETAIL", "CREATE_EVENT", "UPDATE_EVENT",
    "SEND_FRIEND_REQUEST", "INVITE_TO_EVENT", "LOGIN", "SPLIT", "BATCH20"
};

int64_t now_us(void) {
    struct timespec t;
    if (clock_gettime(CLOCK_MONOTONIC, &t)) {
        perror("clock_gettime");
        exit(2);
    }
    return (int64_t)t.tv_sec * 1000000 + t.tv_nsec / 1000;
}

void measure(command_t command, int64_t began, result_t result) {
    int64_t elapsed = now_us() - began;
    pthread_mutex_lock(&lock);
    metric_t *m = &metrics[command];
    if (result == SUCCESS) {
        if (m->ok == m->capacity) {
            m->capacity = m->capacity ? 2 * m->capacity : 128;
            int64_t *p = realloc(m->samples, sizeof(*p) * m->capacity);
            if (!p) {
                perror("realloc");
                exit(2);
            }
            m->samples = p;
        }
        m->samples[m->ok++] = elapsed;
    } else if (result == BUSY) {
        m->busy++;
    } else {
        m->errors++;
    }
    pthread_mutex_unlock(&lock);
}

static int compare(const void *a, const void *b) {
    int64_t x = *(const int64_t *)a, y = *(const int64_t *)b;
    return (x > y) - (x < y);
}

int64_t percentile(const int64_t *sorted, size_t count, unsigned percent) {
    if (!count || !percent || percent > 100) return -1;
    return sorted[(count * percent + 99) / 100 - 1];
}

void report(int64_t began, int64_t end) {
    double seconds = (end - began) / 1e6;
    puts("command,seconds,ok,busy,errors,ok_per_sec,p50_ms,p95_ms,p99_ms");
    for (int i = 0; i < COMMANDS; ++i) {
        metric_t *m = &metrics[i];
        if (!m->ok && !m->busy && !m->errors) continue;
        printf("%s,%.6f,%zu,%zu,%zu,%.3f,", names[i], seconds, m->ok, m->busy, m->errors,
               m->ok / seconds);
        if (m->ok) {
            qsort(m->samples, m->ok, sizeof(*m->samples), compare);
            printf("%.3f,%.3f,%.3f\n", percentile(m->samples, m->ok, 50) / 1000.0,
                   percentile(m->samples, m->ok, 95) / 1000.0,
                   percentile(m->samples, m->ok, 99) / 1000.0);
        } else {
            puts(",,");
        }
        free(m->samples);
    }
}
