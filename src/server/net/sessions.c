#define _POSIX_C_SOURCE 200809L
#include "eventora/server/sessions.h"
#include "eventora/common/config.h"

#include <pthread.h>
#include <stdlib.h>

typedef struct {
    int64_t user_id;
    uint64_t conn_id;
} entry_t;

struct eventora_sessions {
    pthread_rwlock_t lock;
    size_t count;
    entry_t entries[EVENTORA_MAX_CLIENTS];
};

eventora_sessions_t *eventora_sessions_create(void) {
    eventora_sessions_t *sessions = calloc(1, sizeof(*sessions));
    if (sessions && pthread_rwlock_init(&sessions->lock, NULL) != 0) {
        free(sessions);
        return NULL;
    }
    return sessions;
}

void eventora_sessions_destroy(eventora_sessions_t *sessions) {
    if (sessions) {
        pthread_rwlock_destroy(&sessions->lock);
        free(sessions);
    }
}

static size_t find_user(const eventora_sessions_t *sessions, int64_t id) {
    size_t i = 0;
    while (i < sessions->count && sessions->entries[i].user_id != id) {
        ++i;
    }
    return i;
}

uint64_t eventora_session_owner(eventora_sessions_t *sessions, int64_t user_id) {
    pthread_rwlock_rdlock(&sessions->lock);
    size_t i = find_user(sessions, user_id);
    uint64_t owner = i < sessions->count ? sessions->entries[i].conn_id : 0;
    pthread_rwlock_unlock(&sessions->lock);
    return owner;
}

uint64_t eventora_session_replace(eventora_sessions_t *sessions, int64_t user_id, uint64_t conn_id) {
    pthread_rwlock_wrlock(&sessions->lock);
    size_t i = find_user(sessions, user_id);
    uint64_t old = 0;
    if (i < sessions->count) {
        old = sessions->entries[i].conn_id;
    } else if (i < EVENTORA_MAX_CLIENTS) {
        sessions->count++;
    }
    if (i < sessions->count) {
        sessions->entries[i] = (entry_t){user_id, conn_id};
    }
    pthread_rwlock_unlock(&sessions->lock);
    return old;
}

void eventora_session_remove(eventora_sessions_t *sessions, int64_t user_id, uint64_t conn_id) {
    pthread_rwlock_wrlock(&sessions->lock);
    size_t i = find_user(sessions, user_id);
    if (i < sessions->count && sessions->entries[i].conn_id == conn_id) {
        sessions->entries[i] = sessions->entries[--sessions->count];
    }
    pthread_rwlock_unlock(&sessions->lock);
}

size_t eventora_online_ids(eventora_sessions_t *sessions, int64_t ids[EVENTORA_MAX_CLIENTS]) {
    pthread_rwlock_rdlock(&sessions->lock);
    size_t count = sessions->count;
    for (size_t i = 0; i < count; ++i) ids[i] = sessions->entries[i].user_id;
    pthread_rwlock_unlock(&sessions->lock);
    return count;
}
