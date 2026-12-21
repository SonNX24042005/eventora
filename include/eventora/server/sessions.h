#ifndef EVENTORA_SERVER_SESSIONS_H
#define EVENTORA_SERVER_SESSIONS_H

#include "eventora/common/config.h"
#include <stddef.h>
#include <stdint.h>

/* Chỉ luồng mạng thay đổi bảng phiên. Worker tra cứu bằng mã kết nối,
 * không giữ con trỏ tới socket hay bộ nhớ của peer. */
typedef struct eventora_sessions eventora_sessions_t;

typedef struct eventora_identity {
    int64_t user_id; /* 0 khi chưa đăng nhập */
    char username[33];
    unsigned failures;
} eventora_identity_t;

eventora_sessions_t *eventora_sessions_create(void);
void eventora_sessions_destroy(eventora_sessions_t *sessions);
uint64_t eventora_session_owner(eventora_sessions_t *sessions, int64_t user_id);
/* Sao chép các user_id dưới cùng một khóa đọc để phân trang nhất quán. */
size_t eventora_online_ids(eventora_sessions_t *sessions, int64_t ids[EVENTORA_MAX_CLIENTS]);
/* Trả về mã kết nối cũ, hoặc 0 nếu trước đó tài khoản chưa trực tuyến. */
uint64_t eventora_session_replace(eventora_sessions_t *sessions, int64_t user_id, uint64_t conn_id);
void eventora_session_remove(eventora_sessions_t *sessions, int64_t user_id, uint64_t conn_id);

#endif
