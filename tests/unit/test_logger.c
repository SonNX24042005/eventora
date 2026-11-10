#define _POSIX_C_SOURCE 200809L

#include "eventora/server/log.h"
#include "test_framework.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <time.h>
#include <unistd.h>

typedef struct fake_clock_state {
    pthread_mutex_t mu;
    int64_t sec;
    int32_t msec;
} fake_clock_state_t;

static int64_t fake_clock_now(void *ctx) {
    fake_clock_state_t *st = (fake_clock_state_t *)ctx;
    pthread_mutex_lock(&st->mu);
    int64_t sec = st->sec;
    pthread_mutex_unlock(&st->mu);
    return sec;
}

static void fake_time_now(void *ctx, int64_t *out_sec, int32_t *out_msec) {
    fake_clock_state_t *st = (fake_clock_state_t *)ctx;
    pthread_mutex_lock(&st->mu);
    *out_sec = st->sec;
    *out_msec = st->msec;
    pthread_mutex_unlock(&st->mu);
}

typedef struct fake_file_state {
    pthread_mutex_t mu;
    pthread_cond_t cv;
    int open_calls;
    int close_calls;
    int write_calls;
    bool fail_open;
    int open_errno;
    bool fail_write;
    int write_errno;
    bool block_first_write;
    bool first_write_entered;
    bool release_first_write;
    char buf[65536];
    size_t len;
} fake_file_state_t;

static void fake_file_init(fake_file_state_t *st) {
    memset(st, 0, sizeof(*st));
    pthread_mutex_init(&st->mu, NULL);
    pthread_cond_init(&st->cv, NULL);
}

static void fake_file_destroy(fake_file_state_t *st) {
    pthread_cond_destroy(&st->cv);
    pthread_mutex_destroy(&st->mu);
}

static intptr_t fake_open_fn(void *ctx, const char *path, int *out_errno) {
    (void)path;
    fake_file_state_t *st = (fake_file_state_t *)ctx;
    pthread_mutex_lock(&st->mu);
    st->open_calls++;
    if (st->fail_open) {
        *out_errno = (st->open_errno != 0) ? st->open_errno : EACCES;
        pthread_cond_broadcast(&st->cv);
        pthread_mutex_unlock(&st->mu);
        return -1;
    }
    pthread_cond_broadcast(&st->cv);
    pthread_mutex_unlock(&st->mu);
    return 100;
}

static bool fake_write_fn(void *ctx, intptr_t handle, const char *data, size_t len, int *out_errno) {
    (void)handle;
    fake_file_state_t *st = (fake_file_state_t *)ctx;
    pthread_mutex_lock(&st->mu);
    st->write_calls++;
    if (st->block_first_write && !st->first_write_entered) {
        st->first_write_entered = true;
        pthread_cond_broadcast(&st->cv);
        while (!st->release_first_write) {
            pthread_cond_wait(&st->cv, &st->mu);
        }
    }
    if (st->fail_write) {
        *out_errno = (st->write_errno != 0) ? st->write_errno : ENOSPC;
        pthread_cond_broadcast(&st->cv);
        pthread_mutex_unlock(&st->mu);
        return false;
    }
    if (st->len + len < sizeof(st->buf)) {
        memcpy(st->buf + st->len, data, len);
        st->len += len;
        st->buf[st->len] = '\0';
    }
    pthread_cond_broadcast(&st->cv);
    pthread_mutex_unlock(&st->mu);
    return true;
}

static void fake_close_fn(void *ctx, intptr_t handle) {
    (void)handle;
    fake_file_state_t *st = (fake_file_state_t *)ctx;
    pthread_mutex_lock(&st->mu);
    st->close_calls++;
    pthread_cond_broadcast(&st->cv);
    pthread_mutex_unlock(&st->mu);
}

static int fake_isatty_zero(void *ctx, int fd) {
    (void)ctx;
    (void)fd;
    return 0;
}

static int fake_isatty_one(void *ctx, int fd) {
    (void)ctx;
    (void)fd;
    return 1;
}

static size_t read_pipe_all(int read_fd, char *buf, size_t cap) {
    size_t total = 0U;
    while (total + 1U < cap) {
        ssize_t n = read(read_fd, buf + total, cap - 1U - total);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (n == 0) {
            break;
        }
        total += (size_t)n;
    }
    buf[total] = '\0';
    return total;
}

static void read_pipe_until(int read_fd, char *buf, size_t cap, size_t *len_io, const char *needle) {
    while (strstr(buf, needle) == NULL && *len_io + 1U < cap) {
        ssize_t n = read(read_fd, buf + *len_io, cap - 1U - *len_io);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (n == 0) {
            break;
        }
        *len_io += (size_t)n;
        buf[*len_io] = '\0';
    }
}

static size_t count_substr(const char *haystack, const char *needle) {
    size_t count = 0U;
    size_t nlen = strlen(needle);
    const char *p = haystack;
    while ((p = strstr(p, needle)) != NULL) {
        count++;
        p += nlen;
    }
    return count;
}

static void sleep_ms(long ms) {
    struct timespec ts;
    ts.tv_sec = ms / 1000L;
    ts.tv_nsec = (ms % 1000L) * 1000000L;
    nanosleep(&ts, NULL);
}

EV_TEST(test_logger_defaults_and_levels) {
    eventora_logger_config_t def = eventora_logger_config_default();
    EV_ASSERT_EQ_STR(def.log_path, EVENTORA_DEFAULT_LOG_PATH);
    EV_ASSERT_EQ_UINT(def.queue_capacity, EVENTORA_LOG_QUEUE_CAPACITY);
    EV_ASSERT_EQ_INT(def.min_level, EVENTORA_LOG_INFO);
    EV_ASSERT_EQ_INT(def.reopen_interval_sec, EVENTORA_LOG_REOPEN_INTERVAL_SEC);
    EV_ASSERT_EQ_INT(def.err_fd, STDERR_FILENO);

    EV_ASSERT_EQ_STR(eventora_log_level_str(EVENTORA_LOG_DEBUG), "DEBUG");
    EV_ASSERT_EQ_STR(eventora_log_level_str(EVENTORA_LOG_INFO), "INFO");
    EV_ASSERT_EQ_STR(eventora_log_level_str(EVENTORA_LOG_WARN), "WARN");
    EV_ASSERT_EQ_STR(eventora_log_level_str(EVENTORA_LOG_ERROR), "ERROR");
    EV_ASSERT_EQ_STR(eventora_log_level_str(EVENTORA_LOG_CRITICAL), "CRITICAL");
    EV_ASSERT_EQ_STR(eventora_log_level_str((eventora_log_level_t)99), "UNKNOWN");

    EV_ASSERT_EQ_INT(eventora_logger_get_min_level(NULL), EVENTORA_LOG_INFO);
    EV_ASSERT_EQ_UINT(eventora_logger_dropped_count(NULL), 0U);
    EV_ASSERT_FALSE(eventora_logger_log(NULL, EVENTORA_LOG_BLOCK, NULL));
    eventora_logger_set_min_level(NULL, EVENTORA_LOG_DEBUG);
    eventora_logger_destroy(NULL);

    char fmt_tmp[128];
    EV_ASSERT_EQ_UINT(eventora_log_format_record(NULL, 0, 0, fmt_tmp, sizeof(fmt_tmp)), 0U);

    int err_pipe[2] = {-1, -1};
    EV_ASSERT_EQ_INT(pipe(err_pipe), 0);

    fake_file_state_t fstate;
    fake_file_init(&fstate);

    eventora_logger_config_t cfg = eventora_logger_config_default();
    cfg.queue_capacity = 0U; /* Kiểm tra fallback về EVENTORA_LOG_QUEUE_CAPACITY */
    cfg.reopen_interval_sec = 0; /* Kiểm tra fallback về 60s */
    cfg.min_level = (eventora_log_level_t)42; /* Mức không hợp lệ -> fallback về INFO */
    cfg.err_fd = err_pipe[1];
    cfg.isatty_fn = fake_isatty_zero;
    cfg.file_ops.open_fn = fake_open_fn;
    cfg.file_ops.write_fn = fake_write_fn;
    cfg.file_ops.close_fn = fake_close_fn;
    cfg.file_ops.ctx = &fstate;

    eventora_logger_t *logger = eventora_logger_create(&cfg);
    EV_ASSERT_TRUE(logger != NULL);
    EV_ASSERT_EQ_INT(eventora_logger_get_min_level(logger), EVENTORA_LOG_INFO);
    EV_ASSERT_FALSE(eventora_logger_log(logger, EVENTORA_LOG_BLOCK, NULL));

    eventora_log_record_t rec = {
        .level = EVENTORA_LOG_DEBUG,
        .conn_id = 1U,
        .fd = 5,
        .addr = NULL,
        .username = "alice",
        .command = "PING",
        .status_code = 200,
        .reason = "PONG",
        .elapsed_ms = 1,
        .message = "suppressed_debug"
    };
    EV_ASSERT_FALSE(eventora_logger_log(logger, EVENTORA_LOG_BLOCK, &rec));

    rec.level = EVENTORA_LOG_INFO;
    rec.message = "level_info";
    EV_ASSERT_TRUE(eventora_logger_log(logger, EVENTORA_LOG_BLOCK, &rec));

    rec.level = EVENTORA_LOG_WARN;
    rec.message = "level_warn";
    EV_ASSERT_TRUE(eventora_logger_log(logger, EVENTORA_LOG_BLOCK, &rec));

    rec.level = EVENTORA_LOG_ERROR;
    rec.message = "level_error";
    EV_ASSERT_TRUE(eventora_logger_log(logger, EVENTORA_LOG_BLOCK, &rec));

    rec.level = EVENTORA_LOG_CRITICAL;
    rec.message = "level_critical";
    EV_ASSERT_TRUE(eventora_logger_log(logger, EVENTORA_LOG_BLOCK, &rec));

    /* Thay đổi mức tối thiểu không hợp lệ phải bị bỏ qua */
    eventora_logger_set_min_level(logger, (eventora_log_level_t)-1);
    EV_ASSERT_EQ_INT(eventora_logger_get_min_level(logger), EVENTORA_LOG_INFO);

    /* Bật DEBUG và xác nhận DEBUG được ghi */
    eventora_logger_set_min_level(logger, EVENTORA_LOG_DEBUG);
    EV_ASSERT_EQ_INT(eventora_logger_get_min_level(logger), EVENTORA_LOG_DEBUG);
    rec.level = EVENTORA_LOG_DEBUG;
    rec.message = "enabled_debug";
    EV_ASSERT_TRUE(eventora_logger_log(logger, EVENTORA_LOG_BLOCK, &rec));

    eventora_logger_destroy(logger);
    close(err_pipe[1]);

    char err_buf[8192];
    read_pipe_all(err_pipe[0], err_buf, sizeof(err_buf));
    close(err_pipe[0]);

    EV_ASSERT_TRUE(strstr(fstate.buf, "suppressed_debug") == NULL);
    EV_ASSERT_TRUE(strstr(fstate.buf, "[INFO]") != NULL && strstr(fstate.buf, "level_info") != NULL);
    EV_ASSERT_TRUE(strstr(fstate.buf, "[WARN]") != NULL && strstr(fstate.buf, "level_warn") != NULL);
    EV_ASSERT_TRUE(strstr(fstate.buf, "[ERROR]") != NULL && strstr(fstate.buf, "level_error") != NULL);
    EV_ASSERT_TRUE(strstr(fstate.buf, "[CRITICAL]") != NULL && strstr(fstate.buf, "level_critical") != NULL);
    EV_ASSERT_TRUE(strstr(fstate.buf, "[DEBUG]") != NULL && strstr(fstate.buf, "enabled_debug") != NULL);
    EV_ASSERT_EQ_STR(err_buf, fstate.buf);

    fake_file_destroy(&fstate);
}

EV_TEST(test_logger_format_timestamp_tz_and_addr) {
    const char *old_tz = getenv("TZ");
    char saved_tz[128];
    bool had_tz = (old_tz != NULL);
    if (had_tz) {
        snprintf(saved_tz, sizeof(saved_tz), "%s", old_tz);
    }

    struct sockaddr_in sin4;
    memset(&sin4, 0, sizeof(sin4));
    sin4.sin_family = AF_INET;
    sin4.sin_port = htons(53422U);
    EV_ASSERT_EQ_INT(inet_pton(AF_INET, "127.0.0.1", &sin4.sin_addr), 1);

    eventora_log_record_t rec = {
        .level = EVENTORA_LOG_INFO,
        .conn_id = 42U,
        .fd = 17,
        .addr = (const struct sockaddr *)&sin4,
        .username = "an_nguyen",
        .command = "CREATE_EVENT",
        .status_code = 201,
        .reason = "CREATED",
        .elapsed_ms = 3,
        .message = "event_id=12"
    };

    char line[EVENTORA_LOG_MAX_RECORD_BYTES + 1U];

    /* 2026-11-16 08:04:05 UTC -> 2026-11-16 15:04:05.123+07:00 */
    setenv("TZ", "UTC-7", 1);
    tzset();
    size_t len = eventora_log_format_record(&rec, 1794816245LL, 123, line, sizeof(line));
    EV_ASSERT_TRUE(len > 0U);
    EV_ASSERT_EQ_STR(
        line,
        "[2026-11-16 15:04:05.123+07:00] [INFO] [conn=42 fd=17 127.0.0.1:53422] "
        "[an_nguyen] [CREATE_EVENT] 201 CREATED 3ms - event_id=12");

    /* Kiểm tra IPv6, msec biên, và múi giờ âm lệch ngày */
    struct sockaddr_in6 sin6;
    memset(&sin6, 0, sizeof(sin6));
    sin6.sin6_family = AF_INET6;
    sin6.sin6_port = htons(4444U);
    EV_ASSERT_EQ_INT(inet_pton(AF_INET6, "::1", &sin6.sin6_addr), 1);

    rec.addr = (const struct sockaddr *)&sin6;
    rec.username = NULL;
    rec.command = "";
    rec.reason = NULL;
    rec.message = "";

    /* 2026-11-16 01:04:05 UTC -> 2026-11-15 20:04:05.000-05:00 */
    setenv("TZ", "EST5", 1);
    tzset();
    eventora_log_format_record(&rec, 1794816245LL - 7 * 3600, -5, line, sizeof(line));
    EV_ASSERT_EQ_STR(
        line,
        "[2026-11-15 20:04:05.000-05:00] [INFO] [conn=42 fd=17 ::1:4444] [-] [-] 201 - 3ms - -");

    /* Kiểm tra lệch ngày dương (+07:00), đổi năm dương/âm và múi giờ bán phần (+05:30) */
    setenv("TZ", "UTC-7", 1);
    tzset();
    /* 2026-11-16 20:04:05 UTC -> 2026-11-17 03:04:05.999+07:00 */
    eventora_log_format_record(&rec, 1794816245LL + 12 * 3600, 1500, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "[2026-11-17 03:04:05.999+07:00]") != NULL);
    /* 2026-12-31 20:00:00 UTC -> 2027-01-01 03:00:00.000+07:00 */
    eventora_log_format_record(&rec, 1798747200LL, 0, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "[2027-01-01 03:00:00.000+07:00]") != NULL);

    setenv("TZ", "EST5", 1);
    tzset();
    /* 2027-01-01 01:00:00 UTC -> 2026-12-31 20:00:00.000-05:00 */
    eventora_log_format_record(&rec, 1798765200LL, 0, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "[2026-12-31 20:00:00.000-05:00]") != NULL);

    setenv("TZ", "IST-5:30", 1);
    tzset();
    struct sockaddr_un sun;
    memset(&sun, 0, sizeof(sun));
    sun.sun_family = AF_UNIX;
    rec.addr = (const struct sockaddr *)&sun;
    eventora_log_format_record(&rec, 1794816245LL, 5, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "+05:30]") != NULL);
    EV_ASSERT_TRUE(strstr(line, "fd=17 -:0]") != NULL);

    if (had_tz) {
        setenv("TZ", saved_tz, 1);
    } else {
        unsetenv("TZ");
    }
    tzset();
}

EV_TEST(test_logger_sensitive_data_filtering) {
    char line[EVENTORA_LOG_MAX_RECORD_BYTES + 1U];

    eventora_log_record_t rec = {
        .level = EVENTORA_LOG_INFO,
        .conn_id = 10U,
        .fd = 9,
        .addr = NULL,
        .username = "alice",
        .command = "REGISTER",
        .status_code = 201,
        .reason = "CREATED",
        .elapsed_ms = 5,
        .message = "REGISTER|username=alice|password=SuperSecret123|user_id=7"
    };
    eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "SuperSecret123") == NULL);
    EV_ASSERT_TRUE(strstr(line, "password") == NULL);
    EV_ASSERT_TRUE(strstr(line, "username=alice") != NULL);
    EV_ASSERT_TRUE(strstr(line, "user_id=7") != NULL);
    EV_ASSERT_TRUE(strstr(line, "[REDACTED]") != NULL);

    rec.command = "LOGIN";
    rec.message = "LOGIN|alice|SecretPass!";
    eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "SecretPass!") == NULL);
    EV_ASSERT_TRUE(strstr(line, "[REDACTED]") != NULL);

    rec.command = "LOGIN";
    rec.message = "raw login frame payload";
    eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "raw login frame payload") == NULL);
    EV_ASSERT_TRUE(strstr(line, "[REDACTED]") != NULL);

    rec.command = "change_password";
    rec.message = "user_id=7 old_password=OldP@ss new_password=NewP@ss";
    eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "OldP@ss") == NULL);
    EV_ASSERT_TRUE(strstr(line, "NewP@ss") == NULL);
    EV_ASSERT_TRUE(strstr(line, "old_password") == NULL);
    EV_ASSERT_TRUE(strstr(line, "new_password") == NULL);
    EV_ASSERT_TRUE(strstr(line, "user_id=7") != NULL);

    /* Mọi lệnh khác (kể cả DEBUG) không được ghi password/hash/salt */
    rec.level = EVENTORA_LOG_DEBUG;
    rec.command = "UPDATE_PROFILE";
    rec.message = "user_id=5 PASSWORD=\"my secret\" OLD_PASSWORD='o p' "
                  "new_password=np password_hash=hash_val salt = salt_val password_extra=keep_me";
    eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "my secret") == NULL);
    EV_ASSERT_TRUE(strstr(line, "o p") == NULL);
    EV_ASSERT_TRUE(strstr(line, "=np") == NULL);
    EV_ASSERT_TRUE(strstr(line, "hash_val") == NULL);
    EV_ASSERT_TRUE(strstr(line, "salt_val") == NULL);
    EV_ASSERT_TRUE(strstr(line, "user_id=5") != NULL);
    EV_ASSERT_TRUE(strstr(line, "password_extra=keep_me") != NULL);

    /* Các trường hợp biên của bộ lọc REGISTER/LOGIN */
    rec.level = EVENTORA_LOG_INFO;
    rec.command = "REGISTER";
    rec.message = "REGISTER| | username=alice | bad-key=1 | =noname | password=s |";
    eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "username=alice") != NULL);
    EV_ASSERT_TRUE(strstr(line, "bad-key") == NULL);
    EV_ASSERT_TRUE(strstr(line, "noname") == NULL);

    rec.command = "LOGIN";
    rec.message = "  user_id=11 , password=x ;   ";
    eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "user_id=11") != NULL);
    EV_ASSERT_TRUE(strstr(line, "=x") == NULL);

    rec.message = "   ";
    eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, " - -") != NULL);

    rec.command = NULL;
    rec.message = "event_id=1";
    eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "[-] 201 CREATED 5ms - event_id=1") != NULL);

    /* Kiểm tra các biến thể vượt qua bộ lọc nhạy cảm (Iteration 2 regression) */
    rec.command = "LOGIN";
    rec.message = "LOGIN|username=alice password=SpaceBypassSecret";
    eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "SpaceBypassSecret") == NULL);
    EV_ASSERT_TRUE(strstr(line, "password") == NULL);
    EV_ASSERT_TRUE(strstr(line, "username=alice") != NULL);
    EV_ASSERT_TRUE(strstr(line, "[REDACTED]") != NULL);

    rec.command = "CHANGE_PASSWORD";
    rec.message = "CHANGE_PASSWORD|user_id=7&old_password=OldBypass&new_password=NewBypass";
    eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "OldBypass") == NULL);
    EV_ASSERT_TRUE(strstr(line, "NewBypass") == NULL);
    EV_ASSERT_TRUE(strstr(line, "old_password") == NULL);
    EV_ASSERT_TRUE(strstr(line, "new_password") == NULL);
    EV_ASSERT_TRUE(strstr(line, "user_id=7") != NULL);
    EV_ASSERT_TRUE(strstr(line, "[REDACTED]") != NULL);

    rec.command = "REGISTER";
    rec.message = "user_id=1(password=ParenBypass)";
    eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "ParenBypass") == NULL);
    EV_ASSERT_TRUE(strstr(line, "password") == NULL);
    EV_ASSERT_TRUE(strstr(line, "user_id=1") != NULL);
    EV_ASSERT_TRUE(strstr(line, "[REDACTED]") != NULL);

    rec.command = "REGISTER";
    rec.username = "caller1";
    rec.message = "REGISTER|alice|MySecretPass";
    eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "alice") == NULL);
    EV_ASSERT_TRUE(strstr(line, "MySecretPass") == NULL);
    EV_ASSERT_TRUE(strstr(line, " - [REDACTED]") != NULL);
    rec.username = "alice";

    rec.command = "REGISTER";
    rec.message = "REGISTER|username=|k1=v1/password=slash_secret|password=\"a\\\" b\"";
    eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "slash_secret") == NULL);
    EV_ASSERT_TRUE(strstr(line, "a\\\" b") == NULL);
    EV_ASSERT_TRUE(strstr(line, "username=") != NULL);
    EV_ASSERT_TRUE(strstr(line, "k1=v1/[REDACTED]") != NULL);

    rec.command = "UPDATE_PROFILE";
    rec.message = "foo:password=colon_secret";
    eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "colon_secret") == NULL);
    EV_ASSERT_TRUE(strstr(line, "foo:[REDACTED]") != NULL);

    rec.command = "UPDATE_PROFILE";
    rec.message = "k1=v1/password=slash_secret";
    eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "slash_secret") == NULL);
    EV_ASSERT_TRUE(strstr(line, "k1=v1/[REDACTED]") != NULL);

    rec.command = "UPDATE_PROFILE";
    rec.message = "password=\"a\\\"b\" password_hash=$2b$12$xyz987 salt=a\nb";
    eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "b\"") == NULL);
    EV_ASSERT_TRUE(strstr(line, "$2b$12$xyz987") == NULL);
    EV_ASSERT_TRUE(strstr(line, "salt=") == NULL);
    EV_ASSERT_TRUE(strstr(line, "[REDACTED] [REDACTED] [REDACTED]\\nb") != NULL);

    rec.command = "LOGIN";
    rec.status_code = 200;
    rec.username = "alice password=UserFieldSecret";
    rec.reason = "password=ReasonFieldSecret";
    rec.message = "user_id=5";
    eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "UserFieldSecret") == NULL);
    EV_ASSERT_TRUE(strstr(line, "ReasonFieldSecret") == NULL);
    EV_ASSERT_TRUE(strstr(line, "[alice [REDACTED]] [LOGIN] 200 [REDACTED]") != NULL);
    EV_ASSERT_TRUE(strstr(line, "user_id=5") != NULL);

    /* Kiểm tra lọc dữ liệu nhạy cảm trong trường command (Iteration 3 regression) */
    rec.username = "alice";
    rec.command = "LOGIN|password=CmdFieldSecret";
    rec.status_code = 400;
    rec.reason = "UNKNOWN_COMMAND";
    rec.message = "user_id=5";
    eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "CmdFieldSecret") == NULL);
    EV_ASSERT_TRUE(strstr(line, "password") == NULL);
    EV_ASSERT_TRUE(strstr(line, "[LOGIN|[REDACTED]] 400 UNKNOWN_COMMAND") != NULL);
    EV_ASSERT_TRUE(strstr(line, "user_id=5") != NULL);

    rec.command = "CHANGE_PASSWORD|old_password=OldCmd&new_password=NewCmd password_hash=$2b$12$HashCmd salt=SaltCmd";
    eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "OldCmd") == NULL);
    EV_ASSERT_TRUE(strstr(line, "NewCmd") == NULL);
    EV_ASSERT_TRUE(strstr(line, "HashCmd") == NULL);
    EV_ASSERT_TRUE(strstr(line, "SaltCmd") == NULL);
    EV_ASSERT_TRUE(strstr(line, "old_password") == NULL);
    EV_ASSERT_TRUE(strstr(line, "new_password") == NULL);
    EV_ASSERT_TRUE(strstr(line, "password_hash") == NULL);
    EV_ASSERT_TRUE(strstr(line, "salt") == NULL);
    EV_ASSERT_TRUE(strstr(line, "[CHANGE_PASSWORD|[REDACTED]&[REDACTED] [REDACTED] [REDACTED]]") != NULL);

    rec.command = "";
    eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
    EV_ASSERT_TRUE(strstr(line, "[alice] [-] 400 UNKNOWN_COMMAND") != NULL);
}

EV_TEST(test_logger_sanitization_utf8_and_truncation) {
    char line[EVENTORA_LOG_MAX_RECORD_BYTES + 1U];

    eventora_log_record_t rec = {
        .level = EVENTORA_LOG_WARN,
        .conn_id = 3U,
        .fd = 11,
        .addr = NULL,
        .username = "an\nfake\ruser\t1",
        .command = "CMD\x1B[31m",
        .status_code = 400,
        .reason = "BAD\x7F",
        .elapsed_ms = 2,
        .message = "Nguyễn An — sự kiện\nnext\r\x01\x7F"
    };
    size_t len = eventora_log_format_record(&rec, 1794816245LL, 10, line, sizeof(line));
    EV_ASSERT_TRUE(len > 0U && len < EVENTORA_LOG_MAX_RECORD_BYTES);
    EV_ASSERT_TRUE(strchr(line, '\n') == NULL);
    EV_ASSERT_TRUE(strchr(line, '\r') == NULL);
    EV_ASSERT_TRUE(strchr(line, '\x1B') == NULL);
    EV_ASSERT_TRUE(strstr(line, "an\\nfake\\ruser\\x091") != NULL);
    EV_ASSERT_TRUE(strstr(line, "CMD\\x1B[31m") != NULL);
    EV_ASSERT_TRUE(strstr(line, "BAD\\x7F") != NULL);
    EV_ASSERT_TRUE(strstr(line, "Nguyễn An — sự kiện\\nnext\\r\\x01\\x7F") != NULL);

    /* Kiểm tra cắt ngắn tối đa 1.024 byte (nội dung <= 1023 byte) và giữ nguyên biên UTF-8 */
    char long_ascii[1600];
    memset(long_ascii, 'A', sizeof(long_ascii) - 1U);
    long_ascii[sizeof(long_ascii) - 1U] = '\0';
    rec.username = "an_nguyen";
    rec.command = "GET_EVENTS";
    rec.reason = "OK";
    rec.message = long_ascii;
    len = eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
    EV_ASSERT_EQ_UINT(len, EVENTORA_LOG_MAX_RECORD_BYTES - 1U);
    EV_ASSERT_EQ_UINT(strlen(line), EVENTORA_LOG_MAX_RECORD_BYTES - 1U);

    /* Tạo chuỗi UTF-8 3-byte ("ệ" = E1 BB 87), 2-byte ("é" = C3 A9), 4-byte ("😀" = F0 9F 98 80)
       để kiểm tra cắt đúng biên UTF-8 ở mọi độ lệch */
    char long_utf8[1800];
    for (size_t pad = 0U; pad < 4U; pad++) {
        size_t u = 0U;
        for (size_t p = 0U; p < pad; p++) {
            long_utf8[u++] = 'a';
        }
        while (u + 4U < sizeof(long_utf8)) {
            long_utf8[u++] = (char)0xE1;
            long_utf8[u++] = (char)0xBB;
            long_utf8[u++] = (char)0x87;
        }
        long_utf8[u] = '\0';
        rec.message = long_utf8;
        len = eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
        EV_ASSERT_TRUE(len <= EVENTORA_LOG_MAX_RECORD_BYTES - 1U);
        EV_ASSERT_TRUE(len >= EVENTORA_LOG_MAX_RECORD_BYTES - 4U);
        unsigned char tail = (unsigned char)line[len - 1U];
        EV_ASSERT_TRUE(tail == 'a' || tail == 0x87U);
    }

    for (size_t pad = 0U; pad < 2U; pad++) {
        size_t u = 0U;
        for (size_t p = 0U; p < pad; p++) {
            long_utf8[u++] = 'b';
        }
        while (u + 2U < sizeof(long_utf8)) {
            long_utf8[u++] = (char)0xC3;
            long_utf8[u++] = (char)0xA9;
        }
        long_utf8[u] = '\0';
        rec.message = long_utf8;
        len = eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
        EV_ASSERT_TRUE(len <= EVENTORA_LOG_MAX_RECORD_BYTES - 1U);
    }

    for (size_t pad = 0U; pad < 4U; pad++) {
        size_t u = 0U;
        for (size_t p = 0U; p < pad; p++) {
            long_utf8[u++] = 'c';
        }
        while (u + 4U < sizeof(long_utf8)) {
            long_utf8[u++] = (char)0xF0;
            long_utf8[u++] = (char)0x9F;
            long_utf8[u++] = (char)0x98;
            long_utf8[u++] = (char)0x80;
        }
        long_utf8[u] = '\0';
        rec.message = long_utf8;
        len = eventora_log_format_record(&rec, 1794816245LL, 0, line, sizeof(line));
        EV_ASSERT_TRUE(len <= EVENTORA_LOG_MAX_RECORD_BYTES - 1U);
    }

    /* Chuỗi rất dài chứa \n, \r, \x01 để kiểm tra giới hạn bộ đệm escape và out_size nhỏ */
    char huge_ctrl[2400];
    for (size_t i = 0; i + 4U < sizeof(huge_ctrl); i += 3U) {
        huge_ctrl[i] = '\n';
        huge_ctrl[i + 1U] = '\r';
        huge_ctrl[i + 2U] = '\x01';
    }
    huge_ctrl[sizeof(huge_ctrl) - 1U] = '\0';
    rec.message = huge_ctrl;
    char small_out[64];
    len = eventora_log_format_record(&rec, 1794816245LL, 0, small_out, sizeof(small_out));
    EV_ASSERT_EQ_UINT(len, sizeof(small_out) - 1U);
}

EV_TEST(test_logger_isatty_stderr_colors) {
    /* 1) isatty == 0 -> không có mã ANSI */
    int err_pipe[2] = {-1, -1};
    EV_ASSERT_EQ_INT(pipe(err_pipe), 0);

    fake_file_state_t fstate;
    fake_file_init(&fstate);

    eventora_logger_config_t cfg = eventora_logger_config_default();
    cfg.err_fd = err_pipe[1];
    cfg.isatty_fn = fake_isatty_zero;
    cfg.file_ops.open_fn = fake_open_fn;
    cfg.file_ops.write_fn = fake_write_fn;
    cfg.file_ops.close_fn = fake_close_fn;
    cfg.file_ops.ctx = &fstate;

    eventora_logger_t *logger = eventora_logger_create(&cfg);
    EV_ASSERT_TRUE(logger != NULL);

    eventora_log_record_t rec = {
        .level = EVENTORA_LOG_INFO,
        .conn_id = 1U,
        .fd = 4,
        .addr = NULL,
        .username = "u",
        .command = "PING",
        .status_code = 200,
        .reason = "PONG",
        .elapsed_ms = 1,
        .message = "plain"
    };
    EV_ASSERT_TRUE(eventora_logger_log(logger, EVENTORA_LOG_BLOCK, &rec));
    eventora_logger_destroy(logger);
    close(err_pipe[1]);

    char buf[4096];
    read_pipe_all(err_pipe[0], buf, sizeof(buf));
    close(err_pipe[0]);
    EV_ASSERT_TRUE(strstr(buf, "\033[") == NULL);
    EV_ASSERT_TRUE(strstr(fstate.buf, "\033[") == NULL);
    fake_file_destroy(&fstate);

    /* 2) isatty == 1 -> có mã màu ANSI trên stderr cho cả 5 mức, KHÔNG có trong tệp */
    EV_ASSERT_EQ_INT(pipe(err_pipe), 0);
    fake_file_init(&fstate);

    cfg = eventora_logger_config_default();
    cfg.min_level = EVENTORA_LOG_DEBUG;
    cfg.err_fd = err_pipe[1];
    cfg.isatty_fn = fake_isatty_one;
    cfg.file_ops.open_fn = fake_open_fn;
    cfg.file_ops.write_fn = fake_write_fn;
    cfg.file_ops.close_fn = fake_close_fn;
    cfg.file_ops.ctx = &fstate;

    logger = eventora_logger_create(&cfg);
    EV_ASSERT_TRUE(logger != NULL);

    char long_msg[1500];
    memset(long_msg, 'Z', sizeof(long_msg) - 1U);
    long_msg[sizeof(long_msg) - 1U] = '\0';

    eventora_log_level_t levels[5] = {
        EVENTORA_LOG_DEBUG,
        EVENTORA_LOG_INFO,
        EVENTORA_LOG_WARN,
        EVENTORA_LOG_ERROR,
        EVENTORA_LOG_CRITICAL
    };
    for (size_t i = 0; i < 5U; i++) {
        rec.level = levels[i];
        rec.message = (i == 4U) ? long_msg : "colored";
        EV_ASSERT_TRUE(eventora_logger_log(logger, EVENTORA_LOG_BLOCK, &rec));
    }

    eventora_logger_destroy(logger);
    close(err_pipe[1]);

    char err_colored[16384];
    read_pipe_all(err_pipe[0], err_colored, sizeof(err_colored));
    close(err_pipe[0]);

    EV_ASSERT_TRUE(strstr(fstate.buf, "\033[") == NULL);
    EV_ASSERT_EQ_UINT(count_substr(err_colored, "\033[0m\n"), 5U);
    EV_ASSERT_TRUE(strstr(err_colored, "\033[36m") != NULL);
    EV_ASSERT_TRUE(strstr(err_colored, "\033[32m") != NULL);
    EV_ASSERT_TRUE(strstr(err_colored, "\033[33m") != NULL);
    EV_ASSERT_TRUE(strstr(err_colored, "\033[31m") != NULL);
    EV_ASSERT_TRUE(strstr(err_colored, "\033[1;31m") != NULL);

    fake_file_destroy(&fstate);
}

typedef struct worker_thread_arg {
    eventora_logger_t *logger;
    int worker_id;
    int count;
    int ok_count;
} worker_thread_arg_t;

static void *concurrent_worker_fn(void *arg) {
    worker_thread_arg_t *w = (worker_thread_arg_t *)arg;
    char user_buf[32];
    char msg_buf[64];
    snprintf(user_buf, sizeof(user_buf), "worker_%d", w->worker_id);

    for (int i = 0; i < w->count; i++) {
        snprintf(msg_buf, sizeof(msg_buf), "worker=%d seq=%d", w->worker_id, i);
        eventora_log_record_t rec = {
            .level = EVENTORA_LOG_INFO,
            .conn_id = (uint64_t)(w->worker_id * 1000 + i),
            .fd = 20 + w->worker_id,
            .addr = NULL,
            .username = user_buf,
            .command = "CREATE_EVENT",
            .status_code = 201,
            .reason = "CREATED",
            .elapsed_ms = 1,
            .message = msg_buf
        };
        if (eventora_logger_log(w->logger, EVENTORA_LOG_BLOCK, &rec)) {
            w->ok_count++;
        }
    }
    return NULL;
}

typedef struct create_destroy_arg {
    int devnull;
    int ok_count;
} create_destroy_arg_t;

static void *concurrent_create_destroy_fn(void *arg) {
    create_destroy_arg_t *c = (create_destroy_arg_t *)arg;
    fake_file_state_t fstate;
    fake_file_init(&fstate);

    for (int i = 0; i < 4; i++) {
        eventora_logger_config_t cfg = eventora_logger_config_default();
        cfg.err_fd = c->devnull;
        cfg.isatty_fn = fake_isatty_zero;
        cfg.file_ops.open_fn = fake_open_fn;
        cfg.file_ops.write_fn = fake_write_fn;
        cfg.file_ops.close_fn = fake_close_fn;
        cfg.file_ops.ctx = &fstate;

        eventora_logger_t *logger = eventora_logger_create(&cfg);
        if (logger != NULL) {
            c->ok_count++;
            eventora_logger_destroy(logger);
        }
    }

    fake_file_destroy(&fstate);
    return NULL;
}

EV_TEST(test_logger_concurrent_multithreaded) {
    const char *tmp_log = "unit_logger_concurrent_test.log";
    unlink(tmp_log);

    int devnull = open("/dev/null", O_WRONLY);
    EV_ASSERT_TRUE(devnull >= 0);

    pthread_t create_threads[2];
    create_destroy_arg_t cargs[2];
    for (int i = 0; i < 2; i++) {
        cargs[i].devnull = devnull;
        cargs[i].ok_count = 0;
        EV_ASSERT_EQ_INT(pthread_create(&create_threads[i], NULL, concurrent_create_destroy_fn, &cargs[i]), 0);
    }
    for (int i = 0; i < 2; i++) {
        pthread_join(create_threads[i], NULL);
        EV_ASSERT_EQ_INT(cargs[i].ok_count, 4);
    }

    eventora_logger_config_t cfg = eventora_logger_config_default();
    cfg.log_path = tmp_log;
    cfg.queue_capacity = 64U;
    cfg.err_fd = devnull;

    eventora_logger_t *logger = eventora_logger_create(&cfg);
    EV_ASSERT_TRUE(logger != NULL);

    enum { NUM_WORKERS = 8, RECORDS_PER_WORKER = 200 };
    pthread_t threads[NUM_WORKERS];
    worker_thread_arg_t args[NUM_WORKERS];

    for (int i = 0; i < NUM_WORKERS; i++) {
        args[i].logger = logger;
        args[i].worker_id = i;
        args[i].count = RECORDS_PER_WORKER;
        args[i].ok_count = 0;
        EV_ASSERT_EQ_INT(pthread_create(&threads[i], NULL, concurrent_worker_fn, &args[i]), 0);
    }

    for (int i = 0; i < NUM_WORKERS; i++) {
        pthread_join(threads[i], NULL);
        EV_ASSERT_EQ_INT(args[i].ok_count, RECORDS_PER_WORKER);
    }

    EV_ASSERT_EQ_UINT(eventora_logger_dropped_count(logger), 0U);
    eventora_logger_destroy(logger);
    close(devnull);

    FILE *fp = fopen(tmp_log, "r");
    EV_ASSERT_TRUE(fp != NULL);
    char line_buf[2048];
    int total_lines = 0;
    while (fgets(line_buf, (int)sizeof(line_buf), fp) != NULL) {
        size_t l = strlen(line_buf);
        EV_ASSERT_TRUE(l > 0U && l <= EVENTORA_LOG_MAX_RECORD_BYTES);
        EV_ASSERT_TRUE(line_buf[0] == '[');
        EV_ASSERT_TRUE(line_buf[l - 1U] == '\n');
        EV_ASSERT_TRUE(strstr(line_buf, "] [INFO] [conn=") != NULL);
        total_lines++;
    }
    fclose(fp);
    unlink(tmp_log);

    EV_ASSERT_EQ_INT(total_lines, NUM_WORKERS * RECORDS_PER_WORKER);
}

typedef struct blocking_worker_arg {
    eventora_logger_t *logger;
    pthread_mutex_t mu;
    bool completed;
    bool result;
} blocking_worker_arg_t;

static void *blocking_enqueue_fn(void *arg) {
    blocking_worker_arg_t *b = (blocking_worker_arg_t *)arg;
    eventora_log_record_t rec = {
        .level = EVENTORA_LOG_INFO,
        .conn_id = 999U,
        .fd = 30,
        .addr = NULL,
        .username = "audit_user",
        .command = "DELETE_EVENT",
        .status_code = 200,
        .reason = "OK",
        .elapsed_ms = 4,
        .message = "blocked_audit_record"
    };
    bool ok = eventora_logger_log(b->logger, EVENTORA_LOG_BLOCK, &rec);
    pthread_mutex_lock(&b->mu);
    b->result = ok;
    b->completed = true;
    pthread_mutex_unlock(&b->mu);
    return NULL;
}

EV_TEST(test_logger_queue_full_blocking_vs_nonblocking) {
    int devnull = open("/dev/null", O_WRONLY);
    EV_ASSERT_TRUE(devnull >= 0);

    fake_file_state_t fstate;
    fake_file_init(&fstate);
    fstate.block_first_write = true;

    eventora_logger_config_t cfg = eventora_logger_config_default();
    cfg.queue_capacity = 4U;
    cfg.err_fd = devnull;
    cfg.isatty_fn = fake_isatty_zero;
    cfg.file_ops.open_fn = fake_open_fn;
    cfg.file_ops.write_fn = fake_write_fn;
    cfg.file_ops.close_fn = fake_close_fn;
    cfg.file_ops.ctx = &fstate;

    eventora_logger_t *logger = eventora_logger_create(&cfg);
    EV_ASSERT_TRUE(logger != NULL);

    eventora_log_record_t rec = {
        .level = EVENTORA_LOG_INFO,
        .conn_id = 1U,
        .fd = 5,
        .addr = NULL,
        .username = "u",
        .command = "PING",
        .status_code = 200,
        .reason = "PONG",
        .elapsed_ms = 0,
        .message = "first_blocking_item"
    };
    EV_ASSERT_TRUE(eventora_logger_log(logger, EVENTORA_LOG_BLOCK, &rec));

    /* Đợi luồng logger lấy bản ghi đầu tiên và bị giữ lại trong fake_write_fn */
    pthread_mutex_lock(&fstate.mu);
    while (!fstate.first_write_entered) {
        pthread_cond_wait(&fstate.cv, &fstate.mu);
    }
    pthread_mutex_unlock(&fstate.mu);

    /* Lấp đầy 4 ô trong hàng đợi */
    for (int i = 0; i < 4; i++) {
        rec.message = "queued_item";
        EV_ASSERT_TRUE(eventora_logger_log(logger, EVENTORA_LOG_BLOCK, &rec));
    }

    /* Network thread (NONBLOCK) phải bỏ ngay 3 bản ghi và tăng bộ đếm dropped */
    for (int i = 0; i < 3; i++) {
        rec.message = "dropped_net_item";
        EV_ASSERT_FALSE(eventora_logger_log(logger, EVENTORA_LOG_NONBLOCK, &rec));
    }
    EV_ASSERT_EQ_UINT(eventora_logger_dropped_count(logger), 3U);

    /* Worker thread (BLOCK) phải chờ cho đến khi giải phóng fake_write_fn */
    blocking_worker_arg_t barg;
    barg.logger = logger;
    pthread_mutex_init(&barg.mu, NULL);
    barg.completed = false;
    barg.result = false;

    pthread_t wtid;
    EV_ASSERT_EQ_INT(pthread_create(&wtid, NULL, blocking_enqueue_fn, &barg), 0);

    sleep_ms(20);
    pthread_mutex_lock(&barg.mu);
    bool completed_early = barg.completed;
    pthread_mutex_unlock(&barg.mu);
    EV_ASSERT_FALSE(completed_early);

    /* Mở khóa cho luồng logger xả hàng đợi */
    pthread_mutex_lock(&fstate.mu);
    fstate.release_first_write = true;
    pthread_cond_broadcast(&fstate.cv);
    pthread_mutex_unlock(&fstate.mu);

    pthread_join(wtid, NULL);
    pthread_mutex_lock(&barg.mu);
    EV_ASSERT_TRUE(barg.completed);
    EV_ASSERT_TRUE(barg.result);
    pthread_mutex_unlock(&barg.mu);
    pthread_mutex_destroy(&barg.mu);

    eventora_logger_destroy(logger);
    close(devnull);

    EV_ASSERT_TRUE(strstr(fstate.buf, "first_blocking_item") != NULL);
    EV_ASSERT_EQ_UINT(count_substr(fstate.buf, "queued_item"), 4U);
    EV_ASSERT_TRUE(strstr(fstate.buf, "blocked_audit_record") != NULL);
    EV_ASSERT_TRUE(strstr(fstate.buf, "dropped_net_item") == NULL);
    EV_ASSERT_TRUE(strstr(fstate.buf, "[WARN]") != NULL);
    EV_ASSERT_TRUE(strstr(fstate.buf, "QUEUE_FULL") != NULL);
    EV_ASSERT_TRUE(strstr(fstate.buf, "dropped=3") != NULL);

    fake_file_destroy(&fstate);
}

EV_TEST(test_logger_startup_open_failure_fallback) {
    int err_pipe[2] = {-1, -1};
    EV_ASSERT_EQ_INT(pipe(err_pipe), 0);

    eventora_logger_config_t cfg = eventora_logger_config_default();
    cfg.log_path = "/nonexistent_dir_eventora_test_12345/bad.log";
    cfg.err_fd = err_pipe[1];

    eventora_logger_t *logger = eventora_logger_create(&cfg);
    EV_ASSERT_TRUE(logger != NULL);

    eventora_log_record_t rec = {
        .level = EVENTORA_LOG_INFO,
        .conn_id = 7U,
        .fd = 12,
        .addr = NULL,
        .username = "bob",
        .command = "LOGIN",
        .status_code = 200,
        .reason = "OK",
        .elapsed_ms = 2,
        .message = "user_id=7"
    };
    EV_ASSERT_TRUE(eventora_logger_log(logger, EVENTORA_LOG_BLOCK, &rec));

    eventora_logger_destroy(logger);
    close(err_pipe[1]);

    char err_buf[8192];
    read_pipe_all(err_pipe[0], err_buf, sizeof(err_buf));
    close(err_pipe[0]);

    EV_ASSERT_TRUE(strstr(err_buf, "[WARN]") != NULL);
    EV_ASSERT_TRUE(strstr(err_buf, "LOG_OPEN_FAILED") != NULL);
    EV_ASSERT_TRUE(strstr(err_buf, "[LOGIN] 200 OK 2ms - user_id=7") != NULL);
}

EV_TEST(test_logger_runtime_write_error_and_60s_reopen) {
    int err_pipe[2] = {-1, -1};
    EV_ASSERT_EQ_INT(pipe(err_pipe), 0);

    fake_clock_state_t fclock;
    pthread_mutex_init(&fclock.mu, NULL);
    fclock.sec = 1000;
    fclock.msec = 250;

    fake_file_state_t fstate;
    fake_file_init(&fstate);

    eventora_logger_config_t cfg = eventora_logger_config_default();
    cfg.log_path = "ignored_by_fake.log";
    cfg.reopen_interval_sec = 60;
    cfg.clock.now_fn = fake_clock_now;
    cfg.clock.ctx = &fclock;
    cfg.time_fn = fake_time_now;
    cfg.time_ctx = &fclock;
    cfg.err_fd = err_pipe[1];
    cfg.isatty_fn = fake_isatty_zero;
    cfg.file_ops.open_fn = fake_open_fn;
    cfg.file_ops.write_fn = fake_write_fn;
    cfg.file_ops.close_fn = fake_close_fn;
    cfg.file_ops.ctx = &fstate;

    eventora_logger_t *logger = eventora_logger_create(&cfg);
    EV_ASSERT_TRUE(logger != NULL);
    EV_ASSERT_EQ_INT(fstate.open_calls, 1);

    eventora_log_record_t rec = {
        .level = EVENTORA_LOG_INFO,
        .conn_id = 1U,
        .fd = 8,
        .addr = NULL,
        .username = "u",
        .command = "PING",
        .status_code = 200,
        .reason = "PONG",
        .elapsed_ms = 1,
        .message = "msg_1_ok"
    };
    EV_ASSERT_TRUE(eventora_logger_log(logger, EVENTORA_LOG_BLOCK, &rec));

    pthread_mutex_lock(&fstate.mu);
    while (fstate.write_calls < 1) {
        pthread_cond_wait(&fstate.cv, &fstate.mu);
    }
    fstate.fail_write = true;
    fstate.write_errno = ENOSPC;
    pthread_mutex_unlock(&fstate.mu);

    char err_buf[16384];
    err_buf[0] = '\0';
    size_t err_len = 0U;

    /* Bản ghi #2 gặp ENOSPC -> đóng tệp, cảnh báo 1 lần, tạm ngừng ghi tệp */
    rec.message = "msg_2_enospc";
    EV_ASSERT_TRUE(eventora_logger_log(logger, EVENTORA_LOG_BLOCK, &rec));

    read_pipe_until(err_pipe[0], err_buf, sizeof(err_buf), &err_len, "msg_2_enospc");

    /* T + 30s và T + 59s -> KHÔNG thử mở lại */
    pthread_mutex_lock(&fclock.mu);
    fclock.sec = 1030;
    pthread_mutex_unlock(&fclock.mu);
    rec.message = "msg_3_t30";
    EV_ASSERT_TRUE(eventora_logger_log(logger, EVENTORA_LOG_BLOCK, &rec));

    pthread_mutex_lock(&fclock.mu);
    fclock.sec = 1059;
    pthread_mutex_unlock(&fclock.mu);
    rec.message = "msg_4_t59";
    EV_ASSERT_TRUE(eventora_logger_log(logger, EVENTORA_LOG_BLOCK, &rec));

    /* Đợi luồng logger xử lý xong T+30 và T+59 trước khi kiểm tra open_calls */
    read_pipe_until(err_pipe[0], err_buf, sizeof(err_buf), &err_len, "msg_4_t59");
    pthread_mutex_lock(&fstate.mu);
    int opens_before_60 = fstate.open_calls;
    fstate.fail_open = true;
    fstate.open_errno = EIO;
    pthread_mutex_unlock(&fstate.mu);
    EV_ASSERT_EQ_INT(opens_before_60, 1);

    /* T + 60s (1060): thử mở lại lần 1 thất bại (EIO) -> vẫn tạm ngừng, không spam cảnh báo */
    pthread_mutex_lock(&fclock.mu);
    fclock.sec = 1060;
    pthread_mutex_unlock(&fclock.mu);
    rec.message = "msg_5_t60_reopen_fail";
    EV_ASSERT_TRUE(eventora_logger_log(logger, EVENTORA_LOG_BLOCK, &rec));

    read_pipe_until(err_pipe[0], err_buf, sizeof(err_buf), &err_len, "msg_5_t60_reopen_fail");
    pthread_mutex_lock(&fstate.mu);
    EV_ASSERT_EQ_INT(fstate.open_calls, 2);
    fstate.fail_open = false;
    fstate.fail_write = false;
    pthread_mutex_unlock(&fstate.mu);

    /* T + 120s (1120): thử mở lại thành công và ghi tiếp vào tệp */
    pthread_mutex_lock(&fclock.mu);
    fclock.sec = 1120;
    pthread_mutex_unlock(&fclock.mu);
    rec.message = "msg_6_t120_recovered";
    EV_ASSERT_TRUE(eventora_logger_log(logger, EVENTORA_LOG_BLOCK, &rec));

    read_pipe_until(err_pipe[0], err_buf, sizeof(err_buf), &err_len, "msg_6_t120_recovered");
    pthread_mutex_lock(&fstate.mu);
    EV_ASSERT_EQ_INT(fstate.open_calls, 3);
    /* Kích hoạt lỗi EIO lần 2 sau khi đã phục hồi -> phải cảnh báo lại thêm 1 lần */
    fstate.fail_write = true;
    fstate.write_errno = EIO;
    pthread_mutex_unlock(&fstate.mu);

    rec.message = "msg_7_eio_again";
    EV_ASSERT_TRUE(eventora_logger_log(logger, EVENTORA_LOG_BLOCK, &rec));

    eventora_logger_destroy(logger);
    close(err_pipe[1]);

    err_len += read_pipe_all(err_pipe[0], err_buf + err_len, sizeof(err_buf) - err_len);
    close(err_pipe[0]);

    EV_ASSERT_TRUE(strstr(fstate.buf, "msg_1_ok") != NULL);
    EV_ASSERT_TRUE(strstr(fstate.buf, "msg_2_enospc") == NULL);
    EV_ASSERT_TRUE(strstr(fstate.buf, "msg_3_t30") == NULL);
    EV_ASSERT_TRUE(strstr(fstate.buf, "msg_4_t59") == NULL);
    EV_ASSERT_TRUE(strstr(fstate.buf, "msg_5_t60_reopen_fail") == NULL);
    EV_ASSERT_TRUE(strstr(fstate.buf, "msg_6_t120_recovered") != NULL);

    /* stderr nhận đủ toàn bộ bản ghi và đúng 2 cảnh báo LOG_WRITE_ERROR (1 cho ENOSPC, 1 cho EIO sau phục hồi) */
    EV_ASSERT_EQ_UINT(count_substr(err_buf, "LOG_WRITE_ERROR"), 2U);
    EV_ASSERT_TRUE(strstr(err_buf, "msg_3_t30") != NULL);
    EV_ASSERT_TRUE(strstr(err_buf, "msg_5_t60_reopen_fail") != NULL);
    EV_ASSERT_TRUE(strstr(err_buf, "msg_6_t120_recovered") != NULL);
    EV_ASSERT_TRUE(strstr(err_buf, "msg_7_eio_again") != NULL);

    fake_file_destroy(&fstate);
    pthread_mutex_destroy(&fclock.mu);

    /* Kiểm tra cấu hình chỉ dùng clock.now_fn (time_fn = NULL) và chỉ dùng time_fn (clock.now_fn = NULL) */
    int devnull = open("/dev/null", O_WRONLY);
    EV_ASSERT_TRUE(devnull >= 0);

    fake_clock_state_t fc2;
    pthread_mutex_init(&fc2.mu, NULL);
    fc2.sec = 1794816245LL;
    fc2.msec = 777;

    fake_file_state_t fs2;
    fake_file_init(&fs2);

    eventora_logger_config_t cfg_clk = eventora_logger_config_default();
    cfg_clk.clock.now_fn = fake_clock_now;
    cfg_clk.clock.ctx = &fc2;
    cfg_clk.err_fd = devnull;
    cfg_clk.isatty_fn = fake_isatty_zero;
    cfg_clk.file_ops.open_fn = fake_open_fn;
    cfg_clk.file_ops.write_fn = fake_write_fn;
    cfg_clk.file_ops.close_fn = fake_close_fn;
    cfg_clk.file_ops.ctx = &fs2;

    eventora_logger_t *l_clk = eventora_logger_create(&cfg_clk);
    EV_ASSERT_TRUE(l_clk != NULL);
    rec.message = "clock_only";
    EV_ASSERT_TRUE(eventora_logger_log(l_clk, EVENTORA_LOG_BLOCK, &rec));
    eventora_logger_destroy(l_clk);
    EV_ASSERT_TRUE(strstr(fs2.buf, ".000") != NULL);
    fake_file_destroy(&fs2);

    int err_pipe2[2] = {-1, -1};
    EV_ASSERT_EQ_INT(pipe(err_pipe2), 0);

    fake_file_init(&fs2);
    fs2.fail_write = true;
    fs2.write_errno = EIO;
    eventora_logger_config_t cfg_tfn = eventora_logger_config_default();
    cfg_tfn.time_fn = fake_time_now;
    cfg_tfn.time_ctx = &fc2;
    cfg_tfn.err_fd = err_pipe2[1];
    cfg_tfn.isatty_fn = fake_isatty_zero;
    cfg_tfn.file_ops.open_fn = fake_open_fn;
    cfg_tfn.file_ops.write_fn = fake_write_fn;
    cfg_tfn.file_ops.close_fn = fake_close_fn;
    cfg_tfn.file_ops.ctx = &fs2;

    eventora_logger_t *l_tfn = eventora_logger_create(&cfg_tfn);
    EV_ASSERT_TRUE(l_tfn != NULL);
    rec.message = "time_fn_only_eio";
    EV_ASSERT_TRUE(eventora_logger_log(l_tfn, EVENTORA_LOG_BLOCK, &rec));

    char err_buf2[4096];
    err_buf2[0] = '\0';
    size_t err_len2 = 0U;
    read_pipe_until(err_pipe2[0], err_buf2, sizeof(err_buf2), &err_len2, "time_fn_only_eio");

    pthread_mutex_lock(&fc2.mu);
    fc2.sec += 60;
    pthread_mutex_unlock(&fc2.mu);
    pthread_mutex_lock(&fs2.mu);
    fs2.fail_write = false;
    pthread_mutex_unlock(&fs2.mu);
    rec.message = "time_fn_recovered";
    EV_ASSERT_TRUE(eventora_logger_log(l_tfn, EVENTORA_LOG_BLOCK, &rec));
    eventora_logger_destroy(l_tfn);
    close(err_pipe2[1]);
    close(err_pipe2[0]);
    EV_ASSERT_TRUE(strstr(fs2.buf, "time_fn_recovered") != NULL);

    fake_file_destroy(&fs2);

    /* Kiểm tra đồng hồ lùi ngược khi đang tạm ngừng ghi tệp */
    fake_file_init(&fs2);
    fs2.fail_write = true;
    fs2.write_errno = EIO;
    fc2.sec = 2000;
    eventora_logger_config_t cfg_back = eventora_logger_config_default();
    cfg_back.clock.now_fn = fake_clock_now;
    cfg_back.clock.ctx = &fc2;
    cfg_back.time_fn = fake_time_now;
    cfg_back.time_ctx = &fc2;
    cfg_back.err_fd = devnull;
    cfg_back.isatty_fn = fake_isatty_zero;
    cfg_back.file_ops.open_fn = fake_open_fn;
    cfg_back.file_ops.write_fn = fake_write_fn;
    cfg_back.file_ops.close_fn = fake_close_fn;
    cfg_back.file_ops.ctx = &fs2;

    eventora_logger_t *l_back = eventora_logger_create(&cfg_back);
    EV_ASSERT_TRUE(l_back != NULL);
    rec.message = "back_fail";
    EV_ASSERT_TRUE(eventora_logger_log(l_back, EVENTORA_LOG_BLOCK, &rec));

    pthread_mutex_lock(&fs2.mu);
    while (fs2.write_calls < 1) {
        pthread_cond_wait(&fs2.cv, &fs2.mu);
    }
    fs2.fail_write = false;
    pthread_mutex_unlock(&fs2.mu);

    pthread_mutex_lock(&fc2.mu);
    fc2.sec = 500; /* Lùi ngược so với 2000 -> phải reset mốc last_reopen_attempt_sec = 500 */
    pthread_mutex_unlock(&fc2.mu);
    rec.message = "back_reset";
    EV_ASSERT_TRUE(eventora_logger_log(l_back, EVENTORA_LOG_BLOCK, &rec));

    /* Đợi luồng logger xử lý xong back_reset */
    sleep_ms(20);

    pthread_mutex_lock(&fc2.mu);
    fc2.sec = 560; /* 560 - 500 == 60 -> mở lại thành công */
    pthread_mutex_unlock(&fc2.mu);
    rec.message = "back_recovered";
    EV_ASSERT_TRUE(eventora_logger_log(l_back, EVENTORA_LOG_BLOCK, &rec));
    eventora_logger_destroy(l_back);
    EV_ASSERT_TRUE(strstr(fs2.buf, "back_recovered") != NULL);

    fake_file_destroy(&fs2);
    pthread_mutex_destroy(&fc2.mu);

    /* Kiểm tra cấu hình clock/time_fn đều NULL khi lỗi ghi và lỗi mở với out_errno=0 */
    fake_file_init(&fs2);
    fs2.fail_write = true;
    fs2.write_errno = EIO;
    eventora_logger_config_t cfg_defclk = eventora_logger_config_default();
    cfg_defclk.err_fd = devnull;
    cfg_defclk.isatty_fn = fake_isatty_zero;
    cfg_defclk.file_ops.open_fn = fake_open_fn;
    cfg_defclk.file_ops.write_fn = fake_write_fn;
    cfg_defclk.file_ops.close_fn = fake_close_fn;
    cfg_defclk.file_ops.ctx = &fs2;
    eventora_logger_t *l_defclk = eventora_logger_create(&cfg_defclk);
    EV_ASSERT_TRUE(l_defclk != NULL);
    rec.message = "def_clk_eio";
    EV_ASSERT_TRUE(eventora_logger_log(l_defclk, EVENTORA_LOG_BLOCK, &rec));
    eventora_logger_destroy(l_defclk);
    fake_file_destroy(&fs2);

    close(devnull);
}

typedef struct blocked_destroy_shared {
    eventora_logger_t *logger;
    pthread_mutex_t mu;
    pthread_cond_t cv;
    int entered_count;
} blocked_destroy_shared_t;

static void *blocked_destroy_worker_fn(void *arg) {
    blocked_destroy_shared_t *sh = (blocked_destroy_shared_t *)arg;
    pthread_mutex_lock(&sh->mu);
    sh->entered_count++;
    pthread_cond_broadcast(&sh->cv);
    pthread_mutex_unlock(&sh->mu);

    eventora_log_record_t rec = {
        .level = EVENTORA_LOG_INFO,
        .conn_id = 55U,
        .fd = 15,
        .addr = NULL,
        .username = "worker",
        .command = "PING",
        .status_code = 200,
        .reason = "OK",
        .elapsed_ms = 1,
        .message = "blocked_until_destroy"
    };
    (void)eventora_logger_log(sh->logger, EVENTORA_LOG_BLOCK, &rec);
    return NULL;
}

EV_TEST(test_logger_destroy_wakes_blocked_workers) {
    int devnull = open("/dev/null", O_WRONLY);
    EV_ASSERT_TRUE(devnull >= 0);

    fake_file_state_t fstate;
    fake_file_init(&fstate);
    fstate.block_first_write = true;

    eventora_logger_config_t cfg = eventora_logger_config_default();
    cfg.queue_capacity = 2U;
    cfg.err_fd = devnull;
    cfg.isatty_fn = fake_isatty_zero;
    cfg.file_ops.open_fn = fake_open_fn;
    cfg.file_ops.write_fn = fake_write_fn;
    cfg.file_ops.close_fn = fake_close_fn;
    cfg.file_ops.ctx = &fstate;

    eventora_logger_t *logger = eventora_logger_create(&cfg);
    EV_ASSERT_TRUE(logger != NULL);

    eventora_log_record_t rec = {
        .level = EVENTORA_LOG_INFO,
        .conn_id = 1U,
        .fd = 5,
        .addr = NULL,
        .username = "u",
        .command = "PING",
        .status_code = 200,
        .reason = "PONG",
        .elapsed_ms = 0,
        .message = "first_held"
    };
    EV_ASSERT_TRUE(eventora_logger_log(logger, EVENTORA_LOG_BLOCK, &rec));

    pthread_mutex_lock(&fstate.mu);
    while (!fstate.first_write_entered) {
        pthread_cond_wait(&fstate.cv, &fstate.mu);
    }
    pthread_mutex_unlock(&fstate.mu);

    /* Lấp đầy hàng đợi dung lượng 2 */
    rec.message = "q1";
    EV_ASSERT_TRUE(eventora_logger_log(logger, EVENTORA_LOG_BLOCK, &rec));
    rec.message = "q2";
    EV_ASSERT_TRUE(eventora_logger_log(logger, EVENTORA_LOG_BLOCK, &rec));

    enum { NUM_BLOCKED = 8 };
    blocked_destroy_shared_t sh;
    sh.logger = logger;
    pthread_mutex_init(&sh.mu, NULL);
    pthread_cond_init(&sh.cv, NULL);
    sh.entered_count = 0;

    pthread_t tids[NUM_BLOCKED];
    for (int i = 0; i < NUM_BLOCKED; i++) {
        EV_ASSERT_EQ_INT(pthread_create(&tids[i], NULL, blocked_destroy_worker_fn, &sh), 0);
    }

    pthread_mutex_lock(&sh.mu);
    while (sh.entered_count < NUM_BLOCKED) {
        pthread_cond_wait(&sh.cv, &sh.mu);
    }
    pthread_mutex_unlock(&sh.mu);

    /* Đợi ngắn để các luồng worker đi vào pthread_cond_wait(&logger->not_full) */
    sleep_ms(30);

    /* Giải phóng ghi và gọi destroy() trong khi worker đang bị chặn */
    pthread_mutex_lock(&fstate.mu);
    fstate.release_first_write = true;
    pthread_cond_broadcast(&fstate.cv);
    pthread_mutex_unlock(&fstate.mu);

    eventora_logger_destroy(logger);

    for (int i = 0; i < NUM_BLOCKED; i++) {
        pthread_join(tids[i], NULL);
    }

    pthread_cond_destroy(&sh.cv);
    pthread_mutex_destroy(&sh.mu);
    fake_file_destroy(&fstate);
    close(devnull);
}

int main(void) {
    EV_RUN_TEST(test_logger_defaults_and_levels);
    EV_RUN_TEST(test_logger_format_timestamp_tz_and_addr);
    EV_RUN_TEST(test_logger_sensitive_data_filtering);
    EV_RUN_TEST(test_logger_sanitization_utf8_and_truncation);
    EV_RUN_TEST(test_logger_isatty_stderr_colors);
    EV_RUN_TEST(test_logger_concurrent_multithreaded);
    EV_RUN_TEST(test_logger_queue_full_blocking_vs_nonblocking);
    EV_RUN_TEST(test_logger_startup_open_failure_fallback);
    EV_RUN_TEST(test_logger_runtime_write_error_and_60s_reopen);
    EV_RUN_TEST(test_logger_destroy_wakes_blocked_workers);
    EV_TEST_SUMMARY();
}
