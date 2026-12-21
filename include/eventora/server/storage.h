#ifndef EVENTORA_SERVER_STORAGE_H
#define EVENTORA_SERVER_STORAGE_H

#include <sqlite3.h>
#include <stdint.h>

/* Khởi tạo một lần trước khi chạy pool. Mỗi worker dùng một kết nối riêng. */
int eventora_db_init(const char *path);
int eventora_db_open(const char *path, sqlite3 **out);
int eventora_db_close(sqlite3 *db);

/* Bản ghi nội bộ, không gửi trực tiếp tới client. Dự phòng 4 byte/ký tự UTF-8.
 * Email rỗng tương ứng NULL. Mốc thời gian tính theo giây Unix. */
typedef struct eventora_user {
    int64_t user_id;
    char username[33];
    uint8_t password_hash[32];
    uint8_t salt[16];
    int64_t pbkdf2_iterations;
    char full_name[100 * 4 + 1];
    char email[100 * 4 + 1];
    char bio[255 * 4 + 1];
    int64_t failed_login_count;
    int64_t locked_until;
    int64_t last_seen;
    int64_t created_at;
    int64_t updated_at;
} eventora_user_t;

/* Trả mã SQLite mở rộng. SQLITE_NOTFOUND nếu không có tài khoản,
 * SQLITE_CONSTRAINT_UNIQUE nếu trùng username. Các chuỗi phải kết thúc bằng NUL.
 * Khi tạo, updated_at bằng created_at và các bộ đếm lấy mặc định của lược đồ. */
int eventora_user_create(sqlite3 *db, const eventora_user_t *user, int64_t *id);
int eventora_user_by_id(sqlite3 *db, int64_t id, eventora_user_t *out);
int eventora_user_by_name(sqlite3 *db, const char *username, eventora_user_t *out);

/* Chỉ ghi nhóm cột tương ứng để các luồng không ghi đè dữ liệu của nhau. */
int eventora_user_update_profile(sqlite3 *db, const eventora_user_t *user);
int eventora_user_update_password(sqlite3 *db, const eventora_user_t *user);
int eventora_user_update_login(sqlite3 *db, int64_t id, int64_t failures, int64_t locked_until);
int eventora_user_set_last_seen(sqlite3 *db, int64_t id, int64_t last_seen);

#endif
