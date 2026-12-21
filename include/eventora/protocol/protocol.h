#ifndef EVENTORA_PROTOCOL_PROTOCOL_H
#define EVENTORA_PROTOCOL_PROTOCOL_H

#include "eventora/common/config.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Trạng thái kết quả tách khung và giải mã bản tin theo dòng (FEAT-01) */
typedef enum eventora_frame_status {
    EVENTORA_FRAME_OK = 0,
    EVENTORA_FRAME_INCOMPLETE = 1,
    EVENTORA_FRAME_TOO_LARGE = -1,
    EVENTORA_FRAME_MALFORMED = -2
} eventora_frame_status_t;

/* Loại bản tin theo văn phạm ABNF trong docs/PROTOCOL_SPEC.md mục 2.2 */
typedef enum eventora_frame_kind {
    EVENTORA_FRAME_KIND_REQUEST = 0,  /* <COMMAND>[|k=v...] */
    EVENTORA_FRAME_KIND_RESPONSE = 1, /* <2xx/4xx/5xx>|<REASON>[|k=v...] */
    EVENTORA_FRAME_KIND_ITEM = 2,     /* ITEM[|k=v...] */
    EVENTORA_FRAME_KIND_PUSH = 3      /* <1xx>|<PUSH_NAME>[|k=v...] */
} eventora_frame_kind_t;

/* Ký tự kết thúc dòng khi mã hóa khung bản tin */
typedef enum eventora_eol {
    EVENTORA_EOL_CRLF = 0, /* "\r\n" (mặc định chiều Server -> Client) */
    EVENTORA_EOL_LF = 1    /* "\n" */
} eventora_eol_t;

/* Kết quả thao tác với bộ đệm gửi tx_buf */
typedef enum eventora_tx_status {
    EVENTORA_TX_OK = 0,
    EVENTORA_TX_ERR_INVALID = -1,
    EVENTORA_TX_ERR_OVERFLOW = -2,
    EVENTORA_TX_ERR_NOMEM = -3,
    EVENTORA_TX_ERR_FRAME = -4
} eventora_tx_status_t;

/* Kết quả xả bộ đệm gửi qua socket không chặn */
typedef enum eventora_tx_flush_status {
    EVENTORA_TX_FLUSH_DONE = 0,       /* Đã xả hết toàn bộ dữ liệu trong tx_buf */
    EVENTORA_TX_FLUSH_WOULDBLOCK = 1, /* Gặp EAGAIN/EWOULDBLOCK, còn dữ liệu chờ EPOLLOUT */
    EVENTORA_TX_FLUSH_ERROR = -1      /* Lỗi socket thật (EPIPE, ECONNRESET...) */
} eventora_tx_flush_status_t;

#define EVENTORA_FRAME_INLINE_FIELDS 16U

/* Một cặp khóa=giá trị đã được giải mã/chuẩn bị để mã hóa */
typedef struct eventora_field {
    const char *key;
    size_t key_len;
    const char *value;
    size_t value_len;
} eventora_field_t;

/* Cấu trúc biểu diễn một khung bản tin giao thức eventora/1 */
typedef struct eventora_frame {
    eventora_frame_kind_t kind;
    int status_code;
    const char *head;
    size_t head_len;
    eventora_field_t inline_fields[EVENTORA_FRAME_INLINE_FIELDS];
    eventora_field_t *fields;
    size_t field_count;
    size_t field_cap;
    char *storage;
    size_t storage_cap;
    size_t storage_len;
} eventora_frame_t;

/* Bộ đệm nhận theo kết nối (per-client rx_buf, cố định 64 KiB) */
typedef struct eventora_rx_buf {
    uint8_t data[EVENTORA_MAX_FRAME_SIZE];
    size_t len;
} eventora_rx_buf_t;

/* Bộ đệm gửi co giãn theo kết nối (per-client tx_buf, tối đa MAX_TX_BUFFER = 1 MiB) */
typedef struct eventora_tx_buf {
    uint8_t *data;
    size_t cap;
    size_t head;
    size_t tail;
    size_t max_size;
} eventora_tx_buf_t;

/* Hàm gửi byte trừu tượng phục vụ unit test và bọc socket POSIX */
typedef int64_t (*eventora_send_fn)(void *ctx, const void *data, size_t len, int *out_errno);

/* Trả về tên phiên bản giao thức hiện hành ("eventora/1") */
const char *eventora_protocol_version(void);

/* Chuyển mã trạng thái tách khung thành chuỗi đọc được để ghi log hoặc kiểm thử */
const char *eventora_frame_status_str(eventora_frame_status_t status);

/* ---- Kiểm tra UTF-8 và xử lý văn bản trường (PROTOCOL_SPEC mục 2.3) ---- */

/* Kiểm tra chuỗi UTF-8 hợp lệ theo RFC 3629 (cho phép các byte trong phạm vi đầu vào) */
bool eventora_utf8_validate(const char *s, size_t len);

/* Đếm số Unicode code point trong chuỗi UTF-8; trả về false nếu UTF-8 không hợp lệ */
bool eventora_utf8_codepoint_count(const char *s, size_t len, size_t *out_count);

/* Kiểm tra trường một dòng sau unescape (không chứa '\r', '\n', '\t') */
bool eventora_text_is_single_line(const char *s, size_t len);

/* Cắt khoảng trắng hai đầu (' ', '\t', '\r', '\n'); không áp dụng cho trường mật khẩu */
void eventora_text_trim(const char *s, size_t len, const char **out_ptr, size_t *out_len);

/* ---- Bộ đệm nhận rx_buf & tách khung theo dòng (FEAT-01) ---- */

void eventora_rx_buf_init(eventora_rx_buf_t *rx);
void eventora_rx_buf_reset(eventora_rx_buf_t *rx);
size_t eventora_rx_buf_pending_len(const eventora_rx_buf_t *rx);
size_t eventora_rx_buf_avail(const eventora_rx_buf_t *rx);
uint8_t *eventora_rx_buf_write_ptr(eventora_rx_buf_t *rx);
bool eventora_rx_buf_commit(eventora_rx_buf_t *rx, size_t n);
bool eventora_rx_buf_has_line(const eventora_rx_buf_t *rx);

/* Đẩy tối đa số byte còn trống vào rx_buf; trả về số byte đã nhận vào bộ đệm */
size_t eventora_rx_buf_push(eventora_rx_buf_t *rx, const void *data, size_t len);

/*
 * Tách một dòng hoàn chỉnh từ rx_buf (kết thúc '\n', tự bỏ '\r' liền trước).
 * - EVENTORA_FRAME_OK: có một dòng hợp lệ (phần thân > 0 byte, NUL-terminated trong out_buf).
 * - EVENTORA_FRAME_INCOMPLETE: chưa đủ '\n' và chưa chạm MAX_FRAME_SIZE.
 * - EVENTORA_FRAME_MALFORMED: dòng rỗng ("\n" hoặc "\r\n"); dòng rỗng đã được loại bỏ khỏi rx_buf.
 * - EVENTORA_FRAME_TOO_LARGE: rx_buf đầy MAX_FRAME_SIZE nhưng chưa có '\n' (đặt lại rx_buf).
 */
eventora_frame_status_t eventora_rx_buf_pop_line(eventora_rx_buf_t *rx,
                                                 char *out_buf,
                                                 size_t out_cap,
                                                 size_t *out_len);

/* ---- Khung bản tin ABNF & escape/unescape (PROTOCOL_SPEC mục 2.2–2.3) ---- */

void eventora_frame_init(eventora_frame_t *frame);
void eventora_frame_reset(eventora_frame_t *frame);
void eventora_frame_destroy(eventora_frame_t *frame);

bool eventora_frame_set_request(eventora_frame_t *frame, const char *command);
bool eventora_frame_set_response(eventora_frame_t *frame, int status_code, const char *reason);
bool eventora_frame_set_item(eventora_frame_t *frame);
bool eventora_frame_set_push(eventora_frame_t *frame, int push_code, const char *push_name);

bool eventora_frame_add_field(eventora_frame_t *frame, const char *key, const char *value);
bool eventora_frame_add_field_n(eventora_frame_t *frame,
                                const char *key,
                                const char *value,
                                size_t value_len);

/* Tra cứu trường theo khóa; trả về NULL nếu không tồn tại */
const eventora_field_t *eventora_frame_find_field(const eventora_frame_t *frame, const char *key);

/*
 * Kiểm tra tất cả khóa trong frame có nằm trong danh sách allowed_keys hay không.
 * Nếu gặp khóa lạ, trả về false và gán tên khóa đó vào *out_unknown_key.
 */
bool eventora_frame_validate_allowed_keys(const eventora_frame_t *frame,
                                          const char *const *allowed_keys,
                                          size_t allowed_count,
                                          const char **out_unknown_key);

/* Giải mã một dòng bản tin (không kèm '\r\n' / '\n' cuối dòng) */
eventora_frame_status_t eventora_frame_decode(const char *line,
                                              size_t len,
                                              eventora_frame_t *out_frame);

/* Giải mã riêng khung yêu cầu (Client -> Server) */
eventora_frame_status_t eventora_frame_decode_request(const char *line,
                                                      size_t len,
                                                      eventora_frame_t *out_frame);

/* Giải mã riêng khung từ Server -> Client (RESPONSE / ITEM / PUSH) */
eventora_frame_status_t eventora_frame_decode_server_msg(const char *line,
                                                         size_t len,
                                                         eventora_frame_t *out_frame);

/* Mã hóa khung bản tin kèm ký tự kết thúc dòng; kiểm tra UTF-8, khóa, escape và MAX_FRAME_SIZE */
eventora_frame_status_t eventora_frame_encode(const eventora_frame_t *frame,
                                              eventora_eol_t eol,
                                              char *out_buf,
                                              size_t out_cap,
                                              size_t *out_len);

/* ---- Bộ đệm gửi tx_buf & hàm send_all (FEAT-01) ---- */

void eventora_tx_buf_init(eventora_tx_buf_t *tx, size_t max_size);
void eventora_tx_buf_destroy(eventora_tx_buf_t *tx);
size_t eventora_tx_buf_len(const eventora_tx_buf_t *tx);
const uint8_t *eventora_tx_buf_peek(const eventora_tx_buf_t *tx, size_t *out_len);
void eventora_tx_buf_consume(eventora_tx_buf_t *tx, size_t n);

/* Ghi nguyên tử khối byte vào tx_buf; nếu vượt max_size thì hủy ghi và trả EVENTORA_TX_ERR_OVERFLOW */
eventora_tx_status_t eventora_tx_buf_append(eventora_tx_buf_t *tx, const void *data, size_t len);

/* Mã hóa và ghi nguyên tử một khung bản tin vào tx_buf */
eventora_tx_status_t eventora_tx_buf_append_frame(eventora_tx_buf_t *tx,
                                                  const eventora_frame_t *frame,
                                                  eventora_eol_t eol);

/* Mã hóa và ghi nguyên tử nhiều khung liên tiếp (ví dụ 200|OK + N dòng ITEM) */
eventora_tx_status_t eventora_tx_buf_append_frames(eventora_tx_buf_t *tx,
                                                   const eventora_frame_t *frames,
                                                   size_t count,
                                                   eventora_eol_t eol);

/* Xả tx_buf bằng hàm gửi tùy chỉnh (non-blocking) hoặc socket POSIX (MSG_NOSIGNAL) */
eventora_tx_flush_status_t eventora_tx_buf_flush_with_fn(eventora_tx_buf_t *tx,
                                                         eventora_send_fn send_fn,
                                                         void *ctx,
                                                         int *out_errno);
eventora_tx_flush_status_t eventora_tx_buf_flush_fd(eventora_tx_buf_t *tx,
                                                    int fd,
                                                    int *out_errno);

/* Gửi toàn bộ len byte (dùng cho socket blocking ở client, tự thử lại khi gặp EINTR) */
bool eventora_send_all_with_fn(const void *data,
                               size_t len,
                               eventora_send_fn send_fn,
                               void *ctx,
                               int *out_errno);
bool eventora_send_all(int fd, const void *data, size_t len, int *out_errno);

#ifdef __cplusplus
}
#endif

#endif /* EVENTORA_PROTOCOL_PROTOCOL_H */
