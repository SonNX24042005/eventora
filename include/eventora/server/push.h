#ifndef EVENTORA_SERVER_PUSH_H
#define EVENTORA_SERVER_PUSH_H

#include "eventora/server/peer.h"

/* Worker gọi sau COMMIT. Job giữ bản sao danh sách người nhận và khung đã
 * mã hóa. Mã 199 đi thẳng tới kết nối bị đóng, kể cả khi đã mất quyền sở hữu. */
bool eventora_job_push(eventora_job_t *job, const eventora_frame_t *frame,
                       const int64_t *user_ids, size_t count);
void eventora_job_clear_pushes(eventora_job_t *job);

/* Chỉ luồng mạng gọi. Bỏ qua phiên không phù hợp. Trả false nếu cần đóng
 * riêng kết nối này vì không thể xếp thông báo vào bộ đệm gửi. */
bool eventora_peer_queue_pushes(eventora_peer_t *peer, const eventora_job_t *job);

#endif
