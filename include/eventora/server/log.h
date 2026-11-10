#ifndef EVENTORA_SERVER_LOG_H
#define EVENTORA_SERVER_LOG_H

#include "eventora/common/clock.h"
#include "eventora/common/config.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct sockaddr;

/* Kích thước tối đa của mỗi bản ghi log (tính bằng byte, bao gồm '\n' khi xuất) */
#define EVENTORA_LOG_MAX_RECORD_BYTES 1024U
/* Chu kỳ thử mở lại tệp log sau lỗi ghi khi đang chạy (giây) */
#define EVENTORA_LOG_REOPEN_INTERVAL_SEC 60

/*
 * Ký tự điều khiển (0x00-0x1F và 0x7F) trong các trường đầu vào do người dùng cung cấp
 * được escape thành "\n" (LF), "\r" (CR) và "\xNN" dùng chữ số hex viết HOA (0-9A-F).
 * Chuỗi UTF-8 hợp lệ (>= 0x80) được giữ nguyên.
 */

/* Mức log hoạt động theo docs/FEATURE_SPEC.md mục 4.17 */
typedef enum eventora_log_level {
    EVENTORA_LOG_DEBUG = 0,
    EVENTORA_LOG_INFO = 1,
    EVENTORA_LOG_WARN = 2,
    EVENTORA_LOG_ERROR = 3,
    EVENTORA_LOG_CRITICAL = 4
} eventora_log_level_t;

/* Chế độ đưa bản ghi vào hàng đợi khi đầy */
typedef enum eventora_log_enqueue_mode {
    EVENTORA_LOG_BLOCK = 0,   /* Luồng worker/auth: chờ đến khi có chỗ trống */
    EVENTORA_LOG_NONBLOCK = 1 /* Luồng mạng: bỏ bản ghi mới ngay nếu đầy */
} eventora_log_enqueue_mode_t;

/* Giao diện I/O tệp có thể thay thế trong unit test (NULL = dùng POSIX open/write/close) */
typedef struct eventora_log_file_ops {
    intptr_t (*open_fn)(void *ctx, const char *path, int *out_errno);
    bool (*write_fn)(void *ctx, intptr_t handle, const char *data, size_t len, int *out_errno);
    void (*close_fn)(void *ctx, intptr_t handle);
    void *ctx;
} eventora_log_file_ops_t;

/* Giao diện lấy thời gian có độ phân giải mili-giây (NULL = clock hoặc clock_gettime) */
typedef void (*eventora_log_time_fn)(void *ctx, int64_t *out_sec, int32_t *out_msec);

/* Giao diện kiểm tra terminal cho err_fd (NULL = dùng POSIX isatty) */
typedef int (*eventora_log_isatty_fn)(void *ctx, int fd);

/* Cấu hình khởi tạo module ghi log */
typedef struct eventora_logger_config {
    const char *log_path;           /* Mặc định EVENTORA_DEFAULT_LOG_PATH */
    size_t queue_capacity;          /* 0 -> EVENTORA_LOG_QUEUE_CAPACITY */
    eventora_log_level_t min_level; /* Mặc định EVENTORA_LOG_INFO (DEBUG tắt mặc định) */
    int64_t reopen_interval_sec;    /* <= 0 -> EVENTORA_LOG_REOPEN_INTERVAL_SEC (60) */
    eventora_clock_t clock;         /* Đồng hồ cho chu kỳ mở lại tệp (và fallback giây) */
    eventora_log_time_fn time_fn;   /* Tùy chọn lấy giây + mili-giây cho timestamp */
    void *time_ctx;
    eventora_log_file_ops_t file_ops;
    eventora_log_isatty_fn isatty_fn;
    void *isatty_ctx;
    int err_fd;                     /* <= 0 mặc định dùng STDERR_FILENO */
} eventora_logger_config_t;

/* Dữ liệu đầu vào của một bản ghi log hoạt động */
typedef struct eventora_log_record {
    eventora_log_level_t level;
    uint64_t conn_id;
    int fd;
    const struct sockaddr *addr;
    const char *username;
    const char *command;
    int status_code;
    const char *reason;
    int64_t elapsed_ms;
    const char *message;
} eventora_log_record_t;

typedef struct eventora_logger eventora_logger_t;

/* Trả về cấu hình logger mặc định theo docs/FEATURE_SPEC.md */
eventora_logger_config_t eventora_logger_config_default(void);

/* Khởi tạo logger và luồng nền; nếu mở log_path thất bại lúc khởi động sẽ cảnh báo ra stderr và tiếp tục chỉ ghi stderr */
eventora_logger_t *eventora_logger_create(const eventora_logger_config_t *cfg);

/* Ra tín hiệu dừng, rút cạn toàn bộ bản ghi còn trong hàng đợi, join luồng và giải phóng tài nguyên */
void eventora_logger_destroy(eventora_logger_t *logger);

/* Cập nhật mức log tối thiểu theo cách an toàn đa luồng */
void eventora_logger_set_min_level(eventora_logger_t *logger, eventora_log_level_t min_level);

/* Lấy mức log tối thiểu hiện tại theo cách an toàn đa luồng */
eventora_log_level_t eventora_logger_get_min_level(eventora_logger_t *logger);

/* Đưa một bản ghi log vào hàng đợi; trả về true nếu đã xếp hàng, false nếu bị lọc, đang dừng hoặc bị bỏ do đầy hàng đợi ở chế độ NONBLOCK */
bool eventora_logger_log(eventora_logger_t *logger,
                         eventora_log_enqueue_mode_t mode,
                         const eventora_log_record_t *rec);

/* Lấy tổng số bản ghi đã bị bỏ qua do đầy hàng đợi ở chế độ NONBLOCK */
uint64_t eventora_logger_dropped_count(eventora_logger_t *logger);

/* Chuyển mức log sang chuỗi chuẩn ("DEBUG", "INFO", "WARN", "ERROR", "CRITICAL") */
const char *eventora_log_level_str(eventora_log_level_t level);

/*
 * Định dạng một bản ghi log chuẩn (không kèm '\n' cuối dòng), đã lọc dữ liệu nhạy cảm,
 * escape ký tự điều khiển và cắt ngắn để tổng độ dài (kể cả '\n' khi ghi) <= EVENTORA_LOG_MAX_RECORD_BYTES.
 * Trả về độ dài chuỗi đã ghi vào out_buf (không tính '\0').
 */
size_t eventora_log_format_record(const eventora_log_record_t *rec,
                                  int64_t sec,
                                  int32_t msec,
                                  char *out_buf,
                                  size_t out_size);

#endif /* EVENTORA_SERVER_LOG_H */
