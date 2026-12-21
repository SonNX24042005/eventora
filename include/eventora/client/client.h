#ifndef EVENTORA_CLIENT_CLIENT_H
#define EVENTORA_CLIENT_CLIENT_H

#include "eventora/protocol/protocol.h"

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Cấu hình kết nối của thư viện lõi libeventora_client */
typedef struct eventora_client_config {
    const char *host;
    uint16_t port;
    uint32_t ping_interval_sec;
} eventora_client_config_t;

/* Khởi tạo cấu hình mặc định cho libeventora_client */
eventora_client_config_t eventora_client_config_default(void);

/* Kiểm tra tính hợp lệ của cấu hình client */
bool eventora_client_config_validate(const eventora_client_config_t *cfg);

/* Kết nối TCP đến địa chỉ IPv4 trong cấu hình. Bên gọi đóng socket sau khi
 * dùng. Trả về -1 và đặt errno nếu không kết nối được. */
int eventora_client_connect(const eventora_client_config_t *cfg);

/* Đọc từng lệnh từ input_fd và hiển thị phản hồi đến khi server đóng.
 * Bên gọi vẫn sở hữu socket, đầu vào và đầu ra. */
bool eventora_client_run(int fd, int input_fd, FILE *output);

/* Giữ phiên bằng PING. Sau IDLE_TIMEOUT của khách, mở lại khi có lệnh mới.
 * Bên gọi đóng *fd hiện tại nếu còn mở khi hàm trả về. */
bool eventora_client_run_configured(int *fd, const eventora_client_config_t *cfg,
                                    int input_fd, FILE *output);

/* Nếu có callback, chuyển riêng các khung 1xx cho callback thay vì in ra
 * output. Khung và các trường chỉ hợp lệ trong thời gian gọi callback. */
typedef void (*eventora_push_fn)(const eventora_frame_t *frame, void *ctx);
bool eventora_client_run_with_push(int *fd, const eventora_client_config_t *cfg,
                                   int input_fd, FILE *output, eventora_push_fn on_push, void *ctx);

/* Trả về phiên bản hiện tại của libeventora_client */
const char *eventora_client_version(void);

#ifdef __cplusplus
}
#endif

#endif /* EVENTORA_CLIENT_CLIENT_H */
