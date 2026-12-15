#ifndef EVENTORA_LOAD_METRICS_H
#define EVENTORA_LOAD_METRICS_H

#include <stddef.h>
#include <stdint.h>

typedef enum {
    PING, LIST, DETAIL, CREATE, UPDATE, FRIEND, INVITE, LOGIN, SPLIT, BATCH, COMMANDS
} command_t;

typedef enum { SUCCESS, BUSY, ERROR } result_t;

int64_t now_us(void);
void measure(command_t command, int64_t began, result_t result);
void report(int64_t began, int64_t end);
/* Mẫu đã sắp tăng dần, phân vị theo hạng gần nhất. */
int64_t percentile(const int64_t *sorted, size_t count, unsigned percent);

#endif
