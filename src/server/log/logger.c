#define _POSIX_C_SOURCE 200809L

#include "eventora/server/log.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <netinet/in.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <time.h>
#include <unistd.h>

#define EVENTORA_LOG_FIELD_BUF_SIZE 2048U
#define EVENTORA_LOG_FORMAT_TMP_SIZE 4096U

typedef struct eventora_log_queue_entry {
    eventora_log_level_t level;
    size_t len;
    char line[EVENTORA_LOG_MAX_RECORD_BYTES + 1U];
} eventora_log_queue_entry_t;

struct eventora_logger {
    eventora_logger_config_t cfg;
    char *log_path_copy;
    int err_fd;

    eventora_log_queue_entry_t *queue;
    size_t capacity;
    size_t head;
    size_t tail;
    size_t count;

    bool stopping;
    eventora_log_level_t min_level;
    uint64_t pending_dropped;
    uint64_t total_dropped;

    pthread_mutex_t mutex;
    pthread_cond_t not_empty;
    pthread_cond_t not_full;
    pthread_cond_t callers_done;
    size_t active_callers;
    pthread_t thread;
    bool thread_started;

    /* Trạng thái I/O tệp do luồng logger sở hữu sau khi khởi tạo */
    bool file_enabled;
    bool file_paused;
    bool warned_write_error;
    intptr_t file_handle;
    int64_t last_reopen_attempt_sec;
};

static char ascii_tolower(char c) {
    if (c >= 'A' && c <= 'Z') {
        return (char)(c + ('a' - 'A'));
    }
    return c;
}

static bool ascii_strcasecmp_eq(const char *a, const char *b) {
    if (a == NULL || b == NULL) {
        return false;
    }
    while (*a != '\0' && *b != '\0') {
        if (ascii_tolower(*a) != ascii_tolower(*b)) {
            return false;
        }
        a++;
        b++;
    }
    return (*a == '\0' && *b == '\0');
}

static bool ascii_strncasecmp_eq(const char *a, const char *b, size_t n) {
    for (size_t i = 0; i < n; i++) {
        if (a[i] == '\0' || b[i] == '\0') {
            return false;
        }
        if (ascii_tolower(a[i]) != ascii_tolower(b[i])) {
            return false;
        }
    }
    return b[n] == '\0';
}

static bool is_ident_char(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
           (c >= '0' && c <= '9') || c == '_';
}

static bool is_sensitive_command(const char *command) {
    if (command == NULL) {
        return false;
    }
    return ascii_strcasecmp_eq(command, "REGISTER") ||
           ascii_strcasecmp_eq(command, "LOGIN") ||
           ascii_strcasecmp_eq(command, "CHANGE_PASSWORD");
}

static bool is_sensitive_key_n(const char *key, size_t key_len) {
    static const char *const k_sensitive_keys[] = {
        "password",
        "old_password",
        "new_password",
        "password_hash",
        "salt"
    };
    for (size_t i = 0; i < sizeof(k_sensitive_keys) / sizeof(k_sensitive_keys[0]); i++) {
        if (strlen(k_sensitive_keys[i]) == key_len &&
            ascii_strncasecmp_eq(key, k_sensitive_keys[i], key_len)) {
            return true;
        }
    }
    return false;
}

static bool is_cmd_token_delim(char c) {
    return c == '|' || c == ' ' || c == '\t' || c == '\n' || c == '\r' ||
           c == ';' || c == ',' || c == '&' ||
           c == '(' || c == ')' || c == '[' || c == ']' ||
           c == '{' || c == '}';
}

static bool is_value_stop_char(char c) {
    return c == ' ' || c == '\t' || c == '\n' || c == '\r' ||
           c == '|' || c == ';' || c == ',' || c == '&' ||
           c == ')' || c == ']' || c == '}';
}

static void append_str(char *dst, size_t dst_size, size_t *pos, const char *src, size_t src_len) {
    if (*pos + 1U >= dst_size) {
        return;
    }
    size_t avail = dst_size - 1U - *pos;
    size_t copy_len = (src_len < avail) ? src_len : avail;
    if (copy_len > 0U) {
        memcpy(dst + *pos, src, copy_len);
        *pos += copy_len;
    }
    dst[*pos] = '\0';
}

static size_t match_sensitive_kv_n(const char *s, size_t len) {
    static const char *const k_keys[] = {
        "old_password",
        "new_password",
        "password_hash",
        "password",
        "salt"
    };

    for (size_t i = 0; i < sizeof(k_keys) / sizeof(k_keys[0]); i++) {
        size_t klen = strlen(k_keys[i]);
        if (len > klen && ascii_strncasecmp_eq(s, k_keys[i], klen)) {
            size_t j = klen;
            while (j < len && (s[j] == ' ' || s[j] == '\t')) {
                j++;
            }
            if (j < len && s[j] == '=') {
                j++;
                while (j < len && (s[j] == ' ' || s[j] == '\t')) {
                    j++;
                }
                if (j < len && (s[j] == '"' || s[j] == '\'')) {
                    char q = s[j++];
                    while (j < len && s[j] != q) {
                        if (s[j] == '\\' && j + 1U < len) {
                            j += 2U;
                            continue;
                        }
                        j++;
                    }
                    if (j < len && s[j] == q) {
                        j++;
                    }
                } else {
                    while (j < len && !is_value_stop_char(s[j])) {
                        j++;
                    }
                }
                return j;
            }
        }
    }
    return 0U;
}

static void sanitize_kv_span(const char *raw, size_t raw_len, char *out, size_t out_size) {
    if (raw == NULL || raw_len == 0U) {
        snprintf(out, out_size, "-");
        return;
    }

    size_t pos = 0U;
    size_t i = 0U;
    out[0] = '\0';

    while (i < raw_len && pos + 1U < out_size) {
        bool at_boundary = (i == 0U) || !is_ident_char(raw[i - 1U]);
        if (at_boundary) {
            size_t skip = match_sensitive_kv_n(raw + i, raw_len - i);
            if (skip > 0U) {
                append_str(out, out_size, &pos, "[REDACTED]", 10U);
                i += skip;
                continue;
            }
        }
        append_str(out, out_size, &pos, raw + i, 1U);
        i++;
    }
}

static void sanitize_sensitive_command_msg(const char *raw, char *out, size_t out_size) {
    bool saw_redacted = false;
    size_t pos = 0U;
    const char *p = raw;

    out[0] = '\0';

    while (*p != '\0') {
        while (*p != '\0' && is_cmd_token_delim(*p)) {
            p++;
        }
        if (*p == '\0') {
            break;
        }

        const char *tok_start = p;
        const char *eq = NULL;
        while (*p != '\0' && !is_cmd_token_delim(*p)) {
            if (*p == '=') {
                if (eq == NULL) {
                    eq = p;
                }
                p++;
                if (*p == '"' || *p == '\'') {
                    char q = *p++;
                    while (*p != '\0' && *p != q) {
                        if (*p == '\\' && p[1] != '\0') {
                            p += 2;
                            continue;
                        }
                        p++;
                    }
                    if (*p == q) {
                        p++;
                    }
                }
                continue;
            }
            p++;
        }
        const char *tok_end = p;

        if (eq == NULL || eq == tok_start) {
            saw_redacted = true;
            continue;
        }

        bool valid_key = true;
        for (const char *c = tok_start; c < eq; c++) {
            if (!is_ident_char(*c)) {
                valid_key = false;
                break;
            }
        }

        size_t key_len = (size_t)(eq - tok_start);
        if (!valid_key || is_sensitive_key_n(tok_start, key_len)) {
            saw_redacted = true;
            continue;
        }

        const char *val_start = eq + 1;
        size_t val_len = (size_t)(tok_end - val_start);
        char san_val[EVENTORA_LOG_FIELD_BUF_SIZE];
        if (val_len > 0U) {
            sanitize_kv_span(val_start, val_len, san_val, sizeof(san_val));
        } else {
            san_val[0] = '\0';
        }

        if (pos > 0U) {
            append_str(out, out_size, &pos, " ", 1U);
        }
        append_str(out, out_size, &pos, tok_start, key_len + 1U);
        if (san_val[0] != '\0') {
            append_str(out, out_size, &pos, san_val, strlen(san_val));
        }
    }

    if (saw_redacted) {
        if (pos > 0U) {
            append_str(out, out_size, &pos, " ", 1U);
        }
        append_str(out, out_size, &pos, "[REDACTED]", 10U);
    }

    if (pos == 0U) {
        append_str(out, out_size, &pos, "-", 1U);
    }
}

static void sanitize_message(const char *command, const char *raw_msg, char *out, size_t out_size) {
    if (out_size == 0U) {
        return;
    }
    if (raw_msg == NULL || raw_msg[0] == '\0') {
        snprintf(out, out_size, "-");
        return;
    }

    if (is_sensitive_command(command)) {
        sanitize_sensitive_command_msg(raw_msg, out, out_size);
        return;
    }

    sanitize_kv_span(raw_msg, strlen(raw_msg), out, out_size);
}

static void escape_control_chars(const char *src, char *out, size_t out_size) {
    if (out_size == 0U) {
        return;
    }
    if (src == NULL || src[0] == '\0') {
        snprintf(out, out_size, "-");
        return;
    }

    size_t pos = 0;
    const unsigned char *p = (const unsigned char *)src;
    while (*p != '\0' && pos + 1U < out_size) {
        unsigned char ch = *p++;
        if (ch == (unsigned char)'\n') {
            if (pos + 2U >= out_size) {
                break;
            }
            out[pos++] = '\\';
            out[pos++] = 'n';
        } else if (ch == (unsigned char)'\r') {
            if (pos + 2U >= out_size) {
                break;
            }
            out[pos++] = '\\';
            out[pos++] = 'r';
        } else if (ch < 0x20U || ch == 0x7FU) {
            if (pos + 4U >= out_size) {
                break;
            }
            int written = snprintf(out + pos, out_size - pos, "\\x%02X", (unsigned int)ch);
            if (written > 0) {
                pos += (size_t)written;
            }
        } else {
            out[pos++] = (char)ch;
        }
    }
    out[pos] = '\0';
}

static size_t trim_incomplete_utf8(char *buf, size_t len) {
    if (len == 0U) {
        return 0U;
    }
    unsigned char last = (unsigned char)buf[len - 1U];
    if ((last & 0x80U) == 0U) {
        return len;
    }

    size_t back = 1U;
    while (back < len && back <= 3U && ((unsigned char)buf[len - back] & 0xC0U) == 0x80U) {
        back++;
    }

    size_t lead_pos = len - back;
    unsigned char lead = (unsigned char)buf[lead_pos];
    size_t expected = 0U;
    if ((lead & 0xE0U) == 0xC0U) {
        expected = 2U;
    } else if ((lead & 0xF0U) == 0xE0U) {
        expected = 3U;
    } else if ((lead & 0xF8U) == 0xF0U) {
        expected = 4U;
    } else {
        return lead_pos;
    }

    if (len - lead_pos < expected) {
        return lead_pos;
    }
    return len;
}

static void format_timestamp(int64_t sec, int32_t msec, char *out, size_t out_size) {
    if (msec < 0) {
        msec = 0;
    } else if (msec > 999) {
        msec = 999;
    }

    time_t t = (time_t)sec;
    struct tm local_tm;
    struct tm utc_tm;
    if (localtime_r(&t, &local_tm) == NULL || gmtime_r(&t, &utc_tm) == NULL) {
        snprintf(out, out_size, "1970-01-01 00:00:00.%03d+00:00", (int)msec);
        return;
    }

    int day_diff = 0;
    if (local_tm.tm_year != utc_tm.tm_year) {
        day_diff = (local_tm.tm_year > utc_tm.tm_year) ? 1 : -1;
    } else if (local_tm.tm_yday != utc_tm.tm_yday) {
        day_diff = (local_tm.tm_yday > utc_tm.tm_yday) ? 1 : -1;
    }

    int offset_min = day_diff * 1440 +
                     (local_tm.tm_hour - utc_tm.tm_hour) * 60 +
                     (local_tm.tm_min - utc_tm.tm_min);
    char sign = (offset_min >= 0) ? '+' : '-';
    int abs_min = (offset_min >= 0) ? offset_min : -offset_min;

    snprintf(out, out_size,
             "%04d-%02d-%02d %02d:%02d:%02d.%03d%c%02d:%02d",
             local_tm.tm_year + 1900,
             local_tm.tm_mon + 1,
             local_tm.tm_mday,
             local_tm.tm_hour,
             local_tm.tm_min,
             local_tm.tm_sec,
             (int)msec,
             sign,
             abs_min / 60,
             abs_min % 60);
}

static void format_endpoint(const struct sockaddr *addr, char *ip_out, size_t ip_size, uint16_t *port_out) {
    snprintf(ip_out, ip_size, "-");
    *port_out = 0U;

    if (addr == NULL) {
        return;
    }

    if (addr->sa_family == AF_INET) {
        const struct sockaddr_in *sin = (const struct sockaddr_in *)addr;
        if (inet_ntop(AF_INET, &sin->sin_addr, ip_out, (socklen_t)ip_size) == NULL) {
            snprintf(ip_out, ip_size, "-");
        } else {
            *port_out = ntohs(sin->sin_port);
        }
    } else if (addr->sa_family == AF_INET6) {
        const struct sockaddr_in6 *sin6 = (const struct sockaddr_in6 *)addr;
        if (inet_ntop(AF_INET6, &sin6->sin6_addr, ip_out, (socklen_t)ip_size) == NULL) {
            snprintf(ip_out, ip_size, "-");
        } else {
            *port_out = ntohs(sin6->sin6_port);
        }
    }
}

const char *eventora_log_level_str(eventora_log_level_t level) {
    switch (level) {
    case EVENTORA_LOG_DEBUG:
        return "DEBUG";
    case EVENTORA_LOG_INFO:
        return "INFO";
    case EVENTORA_LOG_WARN:
        return "WARN";
    case EVENTORA_LOG_ERROR:
        return "ERROR";
    case EVENTORA_LOG_CRITICAL:
        return "CRITICAL";
    default:
        return "UNKNOWN";
    }
}

size_t eventora_log_format_record(const eventora_log_record_t *rec,
                                  int64_t sec,
                                  int32_t msec,
                                  char *out_buf,
                                  size_t out_size) {
    if (rec == NULL || out_buf == NULL || out_size == 0U) {
        return 0U;
    }

    char ts_buf[96];
    char ip_buf[INET6_ADDRSTRLEN];
    uint16_t port = 0U;
    char san_user[EVENTORA_LOG_FIELD_BUF_SIZE];
    char user_buf[EVENTORA_LOG_FIELD_BUF_SIZE];
    char san_cmd[EVENTORA_LOG_FIELD_BUF_SIZE];
    char cmd_buf[EVENTORA_LOG_FIELD_BUF_SIZE];
    char san_reason[EVENTORA_LOG_FIELD_BUF_SIZE];
    char reason_buf[EVENTORA_LOG_FIELD_BUF_SIZE];
    char san_msg[EVENTORA_LOG_FIELD_BUF_SIZE];
    char msg_buf[EVENTORA_LOG_FIELD_BUF_SIZE];
    char full_buf[EVENTORA_LOG_FORMAT_TMP_SIZE];

    format_timestamp(sec, msec, ts_buf, sizeof(ts_buf));
    format_endpoint(rec->addr, ip_buf, sizeof(ip_buf), &port);
    sanitize_kv_span(rec->username,
                     (rec->username != NULL) ? strlen(rec->username) : 0U,
                     san_user,
                     sizeof(san_user));
    escape_control_chars(san_user, user_buf, sizeof(user_buf));
    sanitize_kv_span(rec->command,
                     (rec->command != NULL) ? strlen(rec->command) : 0U,
                     san_cmd,
                     sizeof(san_cmd));
    escape_control_chars(san_cmd, cmd_buf, sizeof(cmd_buf));
    sanitize_kv_span(rec->reason,
                     (rec->reason != NULL) ? strlen(rec->reason) : 0U,
                     san_reason,
                     sizeof(san_reason));
    escape_control_chars(san_reason, reason_buf, sizeof(reason_buf));
    sanitize_message(rec->command, rec->message, san_msg, sizeof(san_msg));
    escape_control_chars(san_msg, msg_buf, sizeof(msg_buf));

    int written = snprintf(full_buf, sizeof(full_buf),
                           "[%s] [%s] [conn=%llu fd=%d %s:%u] [%s] [%s] %d %s %lldms - %s",
                           ts_buf,
                           eventora_log_level_str(rec->level),
                           (unsigned long long)rec->conn_id,
                           rec->fd,
                           ip_buf,
                           (unsigned int)port,
                           user_buf,
                           cmd_buf,
                           rec->status_code,
                           reason_buf,
                           (long long)rec->elapsed_ms,
                           msg_buf);
    if (written < 0) {
        out_buf[0] = '\0';
        return 0U;
    }

    size_t max_content = EVENTORA_LOG_MAX_RECORD_BYTES - 1U;
    if (out_size - 1U < max_content) {
        max_content = out_size - 1U;
    }

    size_t full_len = (size_t)written;
    if (full_len >= sizeof(full_buf)) {
        full_len = sizeof(full_buf) - 1U;
    }

    size_t final_len = full_len;
    if (final_len > max_content) {
        final_len = trim_incomplete_utf8(full_buf, max_content);
    }

    memcpy(out_buf, full_buf, final_len);
    out_buf[final_len] = '\0';
    return final_len;
}

static intptr_t default_open_fn(void *ctx, const char *path, int *out_errno) {
    (void)ctx;
    int fd = open(path, O_WRONLY | O_CREAT | O_APPEND | O_CLOEXEC, 0644);
    if (fd < 0) {
        *out_errno = errno;
        return -1;
    }
    return (intptr_t)fd;
}

static bool default_write_fn(void *ctx, intptr_t handle, const char *data, size_t len, int *out_errno) {
    (void)ctx;
    int fd = (int)handle;
    size_t written = 0U;
    while (written < len) {
        ssize_t n = write(fd, data + written, len - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            *out_errno = errno;
            return false;
        }
        if (n == 0) {
            *out_errno = EIO;
            return false;
        }
        written += (size_t)n;
    }
    return true;
}

static void default_close_fn(void *ctx, intptr_t handle) {
    (void)ctx;
    if (handle >= 0) {
        close((int)handle);
    }
}

static int default_isatty_fn(void *ctx, int fd) {
    (void)ctx;
    return isatty(fd);
}

static void write_all_best_effort(int fd, const char *data, size_t len) {
    size_t written = 0U;
    while (written < len) {
        ssize_t n = write(fd, data + written, len - written);
        if (n < 0) {
            if (errno == EINTR) {
                continue;
            }
            break;
        }
        if (n == 0) {
            break;
        }
        written += (size_t)n;
    }
}

static void get_timestamp_now(const eventora_logger_t *logger, int64_t *out_sec, int32_t *out_msec) {
    if (logger->cfg.time_fn != NULL) {
        logger->cfg.time_fn(logger->cfg.time_ctx, out_sec, out_msec);
        return;
    }
    if (logger->cfg.clock.now_fn != NULL) {
        *out_sec = eventora_clock_now(&logger->cfg.clock);
        *out_msec = 0;
        return;
    }
    struct timespec ts;
    clock_gettime(CLOCK_REALTIME, &ts);
    *out_sec = (int64_t)ts.tv_sec;
    *out_msec = (int32_t)(ts.tv_nsec / 1000000L);
}

static int64_t get_retry_now_sec(const eventora_logger_t *logger) {
    if (logger->cfg.clock.now_fn != NULL) {
        return eventora_clock_now(&logger->cfg.clock);
    }
    if (logger->cfg.time_fn != NULL) {
        int64_t sec = 0;
        int32_t msec = 0;
        logger->cfg.time_fn(logger->cfg.time_ctx, &sec, &msec);
        return sec;
    }
    return eventora_clock_now(NULL);
}

static intptr_t call_open(const eventora_logger_t *logger, const char *path, int *out_errno) {
    *out_errno = 0;
    if (logger->cfg.file_ops.open_fn != NULL) {
        return logger->cfg.file_ops.open_fn(logger->cfg.file_ops.ctx, path, out_errno);
    }
    return default_open_fn(NULL, path, out_errno);
}

static bool call_write(const eventora_logger_t *logger,
                       intptr_t handle,
                       const char *data,
                       size_t len,
                       int *out_errno) {
    *out_errno = 0;
    if (logger->cfg.file_ops.write_fn != NULL) {
        return logger->cfg.file_ops.write_fn(logger->cfg.file_ops.ctx, handle, data, len, out_errno);
    }
    return default_write_fn(NULL, handle, data, len, out_errno);
}

static void call_close(const eventora_logger_t *logger, intptr_t handle) {
    if (logger->cfg.file_ops.close_fn != NULL) {
        logger->cfg.file_ops.close_fn(logger->cfg.file_ops.ctx, handle);
        return;
    }
    default_close_fn(NULL, handle);
}

static int call_isatty(const eventora_logger_t *logger, int fd) {
    if (logger->cfg.isatty_fn != NULL) {
        return logger->cfg.isatty_fn(logger->cfg.isatty_ctx, fd);
    }
    return default_isatty_fn(NULL, fd);
}

static const char *ansi_color_for_level(eventora_log_level_t level) {
    switch (level) {
    case EVENTORA_LOG_DEBUG:
        return "\033[36m";
    case EVENTORA_LOG_INFO:
        return "\033[32m";
    case EVENTORA_LOG_WARN:
        return "\033[33m";
    case EVENTORA_LOG_ERROR:
        return "\033[31m";
    case EVENTORA_LOG_CRITICAL:
        return "\033[1;31m";
    default:
        return "\033[0m";
    }
}

static void write_stderr_line(const eventora_logger_t *logger,
                              eventora_log_level_t level,
                              const char *line,
                              size_t len) {
    if (call_isatty(logger, logger->err_fd) != 0) {
        char colored[EVENTORA_LOG_MAX_RECORD_BYTES + 32U];
        const char *color = ansi_color_for_level(level);
        int n = snprintf(colored, sizeof(colored), "%s%.*s\033[0m\n", color, (int)len, line);
        if (n > 0) {
            write_all_best_effort(logger->err_fd, colored, (size_t)n);
        }
    } else {
        char plain[EVENTORA_LOG_MAX_RECORD_BYTES + 1U];
        size_t copy_len = (len < EVENTORA_LOG_MAX_RECORD_BYTES) ? len : (EVENTORA_LOG_MAX_RECORD_BYTES - 1U);
        memcpy(plain, line, copy_len);
        plain[copy_len] = '\n';
        write_all_best_effort(logger->err_fd, plain, copy_len + 1U);
    }
}

static void emit_stderr_internal_warn(const eventora_logger_t *logger,
                                      const char *reason,
                                      const char *detail,
                                      int err_no) {
    char msg_buf[256];
    if (err_no != 0) {
        snprintf(msg_buf, sizeof(msg_buf), "%s: %s", detail, strerror(err_no));
    } else {
        snprintf(msg_buf, sizeof(msg_buf), "%s", detail);
    }

    eventora_log_record_t warn_rec = {
        .level = EVENTORA_LOG_WARN,
        .conn_id = 0U,
        .fd = -1,
        .addr = NULL,
        .username = NULL,
        .command = "LOGGER",
        .status_code = 0,
        .reason = reason,
        .elapsed_ms = 0,
        .message = msg_buf
    };

    int64_t sec = 0;
    int32_t msec = 0;
    get_timestamp_now(logger, &sec, &msec);

    char line[EVENTORA_LOG_MAX_RECORD_BYTES + 1U];
    size_t len = eventora_log_format_record(&warn_rec, sec, msec, line, sizeof(line));
    write_stderr_line(logger, EVENTORA_LOG_WARN, line, len);
}

static void write_formatted_line(eventora_logger_t *logger,
                                 eventora_log_level_t level,
                                 const char *line,
                                 size_t len) {
    char line_nl[EVENTORA_LOG_MAX_RECORD_BYTES + 1U];
    size_t copy_len = (len < EVENTORA_LOG_MAX_RECORD_BYTES) ? len : (EVENTORA_LOG_MAX_RECORD_BYTES - 1U);
    memcpy(line_nl, line, copy_len);
    line_nl[copy_len] = '\n';
    size_t len_nl = copy_len + 1U;

    if (logger->file_enabled) {
        if (logger->file_paused) {
            int64_t now_sec = get_retry_now_sec(logger);
            if (now_sec < logger->last_reopen_attempt_sec) {
                logger->last_reopen_attempt_sec = now_sec;
            } else if (now_sec - logger->last_reopen_attempt_sec >= logger->cfg.reopen_interval_sec) {
                logger->last_reopen_attempt_sec = now_sec;
                int open_errno = 0;
                intptr_t new_handle = call_open(logger, logger->log_path_copy, &open_errno);
                if (new_handle >= 0) {
                    logger->file_handle = new_handle;
                    logger->file_paused = false;
                    logger->warned_write_error = false;
                }
            }
        }

        if (!logger->file_paused && logger->file_handle >= 0) {
            int write_errno = 0;
            if (!call_write(logger, logger->file_handle, line_nl, len_nl, &write_errno)) {
                call_close(logger, logger->file_handle);
                logger->file_handle = -1;
                logger->file_paused = true;
                logger->last_reopen_attempt_sec = get_retry_now_sec(logger);
                if (!logger->warned_write_error) {
                    logger->warned_write_error = true;
                    emit_stderr_internal_warn(logger,
                                              "LOG_WRITE_ERROR",
                                              "runtime log file write failed; pausing file writes",
                                              write_errno);
                }
            }
        }
    }

    write_stderr_line(logger, level, line, copy_len);
}

static void emit_dropped_warning(eventora_logger_t *logger, uint64_t dropped_count) {
    char msg_buf[64];
    snprintf(msg_buf, sizeof(msg_buf), "dropped=%llu", (unsigned long long)dropped_count);

    eventora_log_record_t warn_rec = {
        .level = EVENTORA_LOG_WARN,
        .conn_id = 0U,
        .fd = -1,
        .addr = NULL,
        .username = NULL,
        .command = "LOGGER",
        .status_code = 0,
        .reason = "QUEUE_FULL",
        .elapsed_ms = 0,
        .message = msg_buf
    };

    int64_t sec = 0;
    int32_t msec = 0;
    get_timestamp_now(logger, &sec, &msec);

    char line[EVENTORA_LOG_MAX_RECORD_BYTES + 1U];
    size_t len = eventora_log_format_record(&warn_rec, sec, msec, line, sizeof(line));
    write_formatted_line(logger, EVENTORA_LOG_WARN, line, len);
}

static void *logger_thread_main(void *arg) {
    eventora_logger_t *logger = (eventora_logger_t *)arg;
    eventora_log_queue_entry_t entry;

    for (;;) {
        uint64_t dropped_to_report = 0U;
        bool has_entry = false;

        pthread_mutex_lock(&logger->mutex);
        while (logger->count == 0U && !logger->stopping && logger->pending_dropped == 0U) {
            pthread_cond_wait(&logger->not_empty, &logger->mutex);
        }

        if (logger->count > 0U) {
            entry = logger->queue[logger->head];
            logger->head = (logger->head + 1U) % logger->capacity;
            logger->count--;
            has_entry = true;
            pthread_cond_signal(&logger->not_full);
        }

        if (logger->pending_dropped > 0U &&
            (logger->count < logger->capacity || (logger->stopping && logger->count == 0U))) {
            dropped_to_report = logger->pending_dropped;
            logger->pending_dropped = 0U;
        }

        bool should_exit = (logger->stopping && logger->count == 0U &&
                            !has_entry && dropped_to_report == 0U);
        pthread_mutex_unlock(&logger->mutex);

        if (should_exit) {
            break;
        }

        if (has_entry) {
            write_formatted_line(logger, entry.level, entry.line, entry.len);
        }

        if (dropped_to_report > 0U) {
            emit_dropped_warning(logger, dropped_to_report);
        }
    }

    return NULL;
}

eventora_logger_config_t eventora_logger_config_default(void) {
    eventora_logger_config_t cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.log_path = EVENTORA_DEFAULT_LOG_PATH;
    cfg.queue_capacity = EVENTORA_LOG_QUEUE_CAPACITY;
    cfg.min_level = EVENTORA_LOG_INFO;
    cfg.reopen_interval_sec = EVENTORA_LOG_REOPEN_INTERVAL_SEC;
    cfg.err_fd = STDERR_FILENO;
    return cfg;
}

static pthread_mutex_t g_tz_mutex = PTHREAD_MUTEX_INITIALIZER;

eventora_logger_t *eventora_logger_create(const eventora_logger_config_t *cfg) {
    pthread_mutex_lock(&g_tz_mutex);
    tzset();
    pthread_mutex_unlock(&g_tz_mutex);

    eventora_logger_config_t effective = (cfg != NULL) ? *cfg : eventora_logger_config_default();
    if (effective.queue_capacity == 0U) {
        effective.queue_capacity = EVENTORA_LOG_QUEUE_CAPACITY;
    }
    if (effective.reopen_interval_sec <= 0) {
        effective.reopen_interval_sec = EVENTORA_LOG_REOPEN_INTERVAL_SEC;
    }
    if (effective.min_level < EVENTORA_LOG_DEBUG || effective.min_level > EVENTORA_LOG_CRITICAL) {
        effective.min_level = EVENTORA_LOG_INFO;
    }

    eventora_logger_t *logger = (eventora_logger_t *)calloc(1U, sizeof(*logger));
    if (logger == NULL) {
        return NULL;
    }

    bool mutex_ok = false;
    bool not_empty_ok = false;
    bool not_full_ok = false;
    bool callers_done_ok = false;

    logger->cfg = effective;
    logger->capacity = effective.queue_capacity;
    logger->min_level = effective.min_level;
    logger->err_fd = (effective.err_fd <= 0) ? STDERR_FILENO : effective.err_fd;
    logger->file_handle = -1;

    logger->queue = (eventora_log_queue_entry_t *)calloc(logger->capacity, sizeof(*logger->queue));
    if (logger->queue == NULL) {
        goto fail;
    }

    if (effective.log_path != NULL && effective.log_path[0] != '\0') {
        size_t path_len = strlen(effective.log_path);
        logger->log_path_copy = (char *)malloc(path_len + 1U);
        if (logger->log_path_copy == NULL) {
            goto fail;
        }
        memcpy(logger->log_path_copy, effective.log_path, path_len + 1U);
    }

    if (pthread_mutex_init(&logger->mutex, NULL) != 0) {
        goto fail;
    }
    mutex_ok = true;

    if (pthread_cond_init(&logger->not_empty, NULL) != 0) {
        goto fail;
    }
    not_empty_ok = true;

    if (pthread_cond_init(&logger->not_full, NULL) != 0) {
        goto fail;
    }
    not_full_ok = true;

    if (pthread_cond_init(&logger->callers_done, NULL) != 0) {
        goto fail;
    }
    callers_done_ok = true;

    if (logger->log_path_copy != NULL) {
        int open_errno = 0;
        intptr_t handle = call_open(logger, logger->log_path_copy, &open_errno);
        if (handle >= 0) {
            logger->file_enabled = true;
            logger->file_handle = handle;
        } else {
            logger->file_enabled = false;
            emit_stderr_internal_warn(logger,
                                      "LOG_OPEN_FAILED",
                                      "failed to open log file at startup; continuing stderr-only",
                                      open_errno);
        }
    }

    if (pthread_create(&logger->thread, NULL, logger_thread_main, logger) != 0) {
        goto fail;
    }
    logger->thread_started = true;
    return logger;

fail:
    if (logger->file_handle >= 0) {
        call_close(logger, logger->file_handle);
    }
    if (callers_done_ok) {
        pthread_cond_destroy(&logger->callers_done);
    }
    if (not_full_ok) {
        pthread_cond_destroy(&logger->not_full);
    }
    if (not_empty_ok) {
        pthread_cond_destroy(&logger->not_empty);
    }
    if (mutex_ok) {
        pthread_mutex_destroy(&logger->mutex);
    }
    free(logger->log_path_copy);
    free(logger->queue);
    free(logger);
    return NULL;
}

void eventora_logger_destroy(eventora_logger_t *logger) {
    if (logger == NULL) {
        return;
    }

    pthread_mutex_lock(&logger->mutex);
    logger->stopping = true;
    pthread_cond_broadcast(&logger->not_empty);
    pthread_cond_broadcast(&logger->not_full);
    while (logger->active_callers > 0U) {
        pthread_cond_wait(&logger->callers_done, &logger->mutex);
    }
    pthread_mutex_unlock(&logger->mutex);

    if (logger->thread_started) {
        pthread_join(logger->thread, NULL);
        logger->thread_started = false;
    }

    if (logger->file_handle >= 0) {
        call_close(logger, logger->file_handle);
        logger->file_handle = -1;
    }

    pthread_cond_destroy(&logger->callers_done);
    pthread_cond_destroy(&logger->not_full);
    pthread_cond_destroy(&logger->not_empty);
    pthread_mutex_destroy(&logger->mutex);
    free(logger->log_path_copy);
    free(logger->queue);
    free(logger);
}

void eventora_logger_set_min_level(eventora_logger_t *logger, eventora_log_level_t min_level) {
    if (logger == NULL) {
        return;
    }
    if (min_level < EVENTORA_LOG_DEBUG || min_level > EVENTORA_LOG_CRITICAL) {
        return;
    }
    pthread_mutex_lock(&logger->mutex);
    logger->min_level = min_level;
    pthread_mutex_unlock(&logger->mutex);
}

eventora_log_level_t eventora_logger_get_min_level(eventora_logger_t *logger) {
    if (logger == NULL) {
        return EVENTORA_LOG_INFO;
    }
    pthread_mutex_lock(&logger->mutex);
    eventora_log_level_t level = logger->min_level;
    pthread_mutex_unlock(&logger->mutex);
    return level;
}

bool eventora_logger_log(eventora_logger_t *logger,
                         eventora_log_enqueue_mode_t mode,
                         const eventora_log_record_t *rec) {
    if (logger == NULL || rec == NULL) {
        return false;
    }

    pthread_mutex_lock(&logger->mutex);
    if (logger->stopping || (rec->level < logger->min_level)) {
        pthread_mutex_unlock(&logger->mutex);
        return false;
    }
    logger->active_callers++;
    pthread_mutex_unlock(&logger->mutex);

    int64_t sec = 0;
    int32_t msec = 0;
    get_timestamp_now(logger, &sec, &msec);

    eventora_log_queue_entry_t entry;
    entry.level = rec->level;
    entry.len = eventora_log_format_record(rec, sec, msec, entry.line, sizeof(entry.line));

    pthread_mutex_lock(&logger->mutex);
    bool queued = false;
    if (!logger->stopping) {
        if (mode == EVENTORA_LOG_NONBLOCK) {
            if (logger->count == logger->capacity) {
                logger->pending_dropped++;
                logger->total_dropped++;
            } else {
                queued = true;
            }
        } else {
            while (logger->count == logger->capacity && !logger->stopping) {
                pthread_cond_wait(&logger->not_full, &logger->mutex);
            }
            if (!logger->stopping) {
                queued = true;
            }
        }
    }

    if (queued) {
        logger->queue[logger->tail] = entry;
        logger->tail = (logger->tail + 1U) % logger->capacity;
        logger->count++;
        pthread_cond_signal(&logger->not_empty);
    }

    logger->active_callers--;
    if (logger->stopping && logger->active_callers == 0U) {
        pthread_cond_signal(&logger->callers_done);
    }
    pthread_mutex_unlock(&logger->mutex);
    return queued;
}

uint64_t eventora_logger_dropped_count(eventora_logger_t *logger) {
    if (logger == NULL) {
        return 0U;
    }
    pthread_mutex_lock(&logger->mutex);
    uint64_t dropped = logger->total_dropped;
    pthread_mutex_unlock(&logger->mutex);
    return dropped;
}
