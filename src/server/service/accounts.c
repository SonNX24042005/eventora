#include "request.h"
#include "credentials.h"

#include <openssl/crypto.h>
#include <stdlib.h>
#include <string.h>

static bool invalid(call_t *c, const char *key) {
    return reply(c, 400, "INVALID_FIELD") && eventora_frame_add_field(&c->reply, "field", key);
}

static bool read_text(const eventora_field_t *f, char *dest, size_t cap, size_t min, size_t max) {
    const char *text;
    size_t len, count;
    eventora_text_trim(f->value, f->value_len, &text, &len);
    if (len >= cap || !eventora_utf8_codepoint_count(text, len, &count) ||
        count < min || count > max) {
        return false;
    }
    memcpy(dest, text, len);
    dest[len] = 0;
    return true;
}

static bool valid_email(const char *email) {
    if (!*email) return true;
    const char *at = strchr(email, '@');
    if (!at || at == email || strchr(at + 1, '@') || strchr(email, ' ')) return false;
    const char *domain = at + 1;
    const char *dot = strchr(domain, '.');
    return dot && dot != domain && domain[strlen(domain) - 1] != '.';
}

static bool read_id(const char *text, int64_t *id) {
    int64_t n = 0;
    for (; *text; ++text) {
        int digit = *text - '0';
        if (digit < 0 || digit > 9 || n > (INT64_MAX - digit) / 10) return false;
        n = n * 10 + digit;
    }
    *id = n;
    return n > 0;
}

static bool read_field(call_t *c, const eventora_field_t *f) {
    eventora_user_t *u = &c->input;
    if (!strcmp(f->key, "bio")) {
        return read_text(f, u->bio, sizeof(u->bio), 0, 255);
    }
    if (!eventora_text_is_single_line(f->value, f->value_len)) return false;
    if (!strcmp(f->key, "username")) {
        return read_text(f, u->username, sizeof(u->username), 3, 32) &&
               strspn(u->username, "abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ0123456789_")
                   == strlen(u->username);
    }
    if (!strcmp(f->key, "user_id")) return read_id(f->value, &u->user_id);
    if (!strcmp(f->key, "full_name")) return read_text(f, u->full_name, sizeof(u->full_name), 2, 100);
    if (!strcmp(f->key, "email")) {
        return read_text(f, u->email, sizeof(u->email), 0, 100) && valid_email(u->email);
    }

    if (!strcmp(f->key, "message")) return read_text(f, c->message, sizeof(c->message), 0, 200);
    if (!strcmp(f->key, "keyword")) return read_text(f, c->keyword, sizeof(c->keyword), 1, 50);
    if (!strcmp(f->key, "request_id")) return read_id(f->value, &c->request_id);
    if (!strcmp(f->key, "page")) return read_id(f->value, &c->page);
    if (!strcmp(f->key, "page_size")) {
        return read_id(f->value, &c->page_size) && c->page_size <= EVENTORA_MAX_PAGE_SIZE;
    }
    if (!strcmp(f->key, "action")) {
        c->accept = !strcmp(f->value, "ACCEPT");
        return c->accept || !strcmp(f->value, "REJECT");
    }
    if (!strcmp(f->key, "direction")) {
        c->outgoing = !strcmp(f->value, "OUTGOING");
        return c->outgoing || !strcmp(f->value, "INCOMING");
    }
    if (!strcmp(f->key, "filter_status")) {
        c->online_only = !strcmp(f->value, "ONLINE_ONLY");
        return c->online_only || !strcmp(f->value, "ALL");
    }

    /* Các trường còn lại trong danh sách cho phép đều là mật khẩu. */
    bool fresh = !strcmp(f->key, "new_password");
    size_t min = fresh || !strcmp(c->request.head, "REGISTER") ? 8 : 1;
    /* Bộ giải mã đã loại ký tự điều khiển ASCII. Mật khẩu cũng loại nhóm C1. */
    for (size_t i = 0; i + 1 < f->value_len; ++i) {
        if ((unsigned char)f->value[i] == 0xc2 && (unsigned char)f->value[i + 1] <= 0x9f) {
            return false;
        }
    }
    size_t count;
    if (!eventora_utf8_codepoint_count(f->value, f->value_len, &count) ||
        count < min || count > 64) return false;
    if (fresh) c->new_password = f->value;
    else c->password = f->value;
    return true;
}

static bool register_user(call_t *c) {
    eventora_user_t *u = &c->input;
    int rc = eventora_user_by_name(c->db, u->username, &c->user);
    if (rc == SQLITE_OK) return reply(c, 409, "USERNAME_ALREADY_EXISTS");
    if (rc != SQLITE_NOTFOUND) return database_error(c, rc);
    if (!eventora_password_set(u, c->password, c->iterations)) return false;
    u->created_at = eventora_clock_now(c->clock);
    rc = eventora_user_create(c->db, u, &u->user_id);
    /* Có thể có một REGISTER khác cùng tên vừa hoàn tất trong lúc băm. */
    if (rc == SQLITE_CONSTRAINT_UNIQUE) return reply(c, 409, "USERNAME_ALREADY_EXISTS");
    if (rc != SQLITE_OK) return database_error(c, rc);
    return reply(c, 201, "CREATED") && number(&c->reply, "user_id", u->user_id);
}

static bool profile(call_t *c) {
    eventora_user_t *u = &c->user;
    eventora_frame_t *out = &c->reply;
    int64_t viewer = c->job->identity.user_id;
    const char *relation;
    int64_t request_id;
    int rc = eventora_relation(c->db, viewer, u->user_id, &relation, &request_id);
    if (rc != SQLITE_OK) return database_error(c, rc);
    if (!reply(c, 200, "OK") || !number(out, "user_id", u->user_id) ||
        !eventora_frame_add_field(out, "username", u->username) ||
        !eventora_frame_add_field(out, "full_name", u->full_name) ||
        !eventora_frame_add_field(out, "bio", u->bio) ||
        !number(out, "created_at", u->created_at) || !number(out, "last_seen", u->last_seen) ||
        !eventora_frame_add_field(out, "relation", relation)) return false;
    if (request_id) return number(out, "request_id", request_id);
    if (viewer == u->user_id || !strcmp(relation, "FRIEND")) {
        bool online = viewer == u->user_id || eventora_session_owner(c->job->sessions, u->user_id);
        return eventora_frame_add_field(out, "email", u->email) &&
               eventora_frame_add_field(out, "online_status", online ? "ONLINE" : "OFFLINE");
    }
    return true;
}

static bool get_profile(call_t *c) {
    if (c->input.user_id && *c->input.username) return invalid(c, "username");
    int64_t id = c->input.user_id ? c->input.user_id : c->job->identity.user_id;
    int rc = *c->input.username ? eventora_user_by_name(c->db, c->input.username, &c->user)
                                : eventora_user_by_id(c->db, id, &c->user);
    if (rc == SQLITE_NOTFOUND) return reply(c, 404, "USER_NOT_FOUND");
    return rc == SQLITE_OK ? profile(c) : database_error(c, rc);
}

static int save_profile(sqlite3 *db, void *context) {
    call_t *c = context;
    if (!still_owner(c->job)) return SQLITE_ABORT;
    eventora_user_t *u = &c->user;
    int rc = eventora_user_by_id(db, c->job->identity.user_id, u);
    if (rc != SQLITE_OK) return rc;
    if (eventora_frame_find_field(&c->request, "full_name")) strcpy(u->full_name, c->input.full_name);
    if (eventora_frame_find_field(&c->request, "email")) strcpy(u->email, c->input.email);
    if (eventora_frame_find_field(&c->request, "bio")) strcpy(u->bio, c->input.bio);
    u->updated_at = eventora_clock_now(c->clock);
    return eventora_user_update_profile(db, u);
}

static bool update_profile(call_t *c) {
    if (!c->request.field_count) return reply(c, 400, "NOTHING_TO_UPDATE");
    int rc = eventora_db_write(c->db, save_profile, c);
    return rc == SQLITE_OK ? profile(c) : database_error(c, rc);
}

static bool wrong_password(call_t *c, bool changing) {
    if (++c->job->identity.failures >= EVENTORA_MAX_FAILED_LOGINS_PER_CONN) {
        c->job->action = EV_ATTEMPT_LIMIT;
    }
    return changing ? reply(c, 403, "OLD_PASSWORD_INCORRECT") : reply(c, 401, "INVALID_CREDENTIALS");
}

static bool locked(call_t *c, int64_t now) {
    return reply(c, 403, "ACCOUNT_LOCKED") &&
           number(&c->reply, "retry_after", c->user.locked_until - now);
}

/* Đọc lại dưới khóa ghi vì luồng khác có thể vừa đổi mật khẩu hoặc khóa tài khoản
 * trong lúc worker đang tính PBKDF2. Không ghi đè bộ đếm bằng dữ liệu cũ. */
static int finish_credentials(sqlite3 *db, void *context) {
    call_t *c = context;
    bool changing = c->new_password != NULL;
    if (changing && !still_owner(c->job)) return SQLITE_ABORT;
    eventora_user_t current;
    int rc = eventora_user_by_id(db, c->user.user_id, &current);
    if (rc != SQLITE_OK) return rc;
    if (CRYPTO_memcmp(current.password_hash, c->user.password_hash, sizeof(current.password_hash))) {
        return SQLITE_ABORT;
    }
    int64_t now = eventora_clock_now(c->clock);
    if (!changing && current.locked_until > now) {
        c->user.locked_until = current.locked_until;
        return SQLITE_AUTH;
    }
    if (!c->verified) {
        if (++current.failed_login_count >= EVENTORA_ACCOUNT_LOCK_THRESHOLD) {
            current.failed_login_count = 0;
            current.locked_until = now + EVENTORA_ACCOUNT_LOCK_DURATION_SEC;
        }
        return eventora_user_update_login(db, current.user_id, current.failed_login_count,
                                          current.locked_until);
    }
    if (changing || c->upgrade) {
        c->input.user_id = current.user_id;
        c->input.updated_at = changing ? now : current.updated_at;
        rc = eventora_user_update_password(db, &c->input);
        if (changing || rc != SQLITE_OK) return rc;
    }
    c->user = current;
    if (current.failed_login_count || current.locked_until) {
        rc = eventora_user_update_login(db, current.user_id, 0, 0);
        if (rc != SQLITE_OK) return rc;
    }
    return eventora_login_counts(db, current.user_id, now, &c->counts);
}

static bool login(call_t *c) {
    eventora_job_t *job = c->job;
    eventora_user_t *u = &c->user;
    int rc = eventora_user_by_name(c->db, c->input.username, u);
    if (rc == SQLITE_NOTFOUND) return wrong_password(c, false);
    if (rc != SQLITE_OK) return database_error(c, rc);
    int64_t now = eventora_clock_now(c->clock);
    if (u->locked_until > now) return locked(c, now);
    if (!eventora_password_verify(u, c->password, &c->verified)) return false;
    c->upgrade = c->verified && u->pbkdf2_iterations < c->iterations;
    if (c->upgrade && !eventora_password_set(&c->input, c->password, c->iterations)) return false;
    rc = eventora_db_write(c->db, finish_credentials, c);
    if (rc == SQLITE_AUTH) return locked(c, now);
    if (rc == SQLITE_ABORT) return wrong_password(c, false);
    if (rc != SQLITE_OK) return database_error(c, rc);
    if (!c->verified) return wrong_password(c, false);
    rc = eventora_friend_ids(c->db, u->user_id, &c->friends, &c->friend_count);
    if (rc != SQLITE_OK) return database_error(c, rc);
    job->identity.user_id = u->user_id;
    strcpy(job->identity.username, u->username);
    job->identity.failures = 0;
    job->action = EV_LOGIN;
    return reply(c, 200, "OK") && number(&c->reply, "user_id", u->user_id) &&
           eventora_frame_add_field(&c->reply, "username", u->username) &&
           eventora_frame_add_field(&c->reply, "full_name", u->full_name) &&
           number(&c->reply, "pending_friend_requests", c->counts.requests) &&
           number(&c->reply, "pending_event_invitations", c->counts.invitations) &&
           number(&c->reply, "pending_join_requests", c->counts.joins);
}

static bool change_password(call_t *c) {
    int rc = eventora_user_by_id(c->db, c->job->identity.user_id, &c->user);
    if (rc != SQLITE_OK) return database_error(c, rc);
    if (!eventora_password_verify(&c->user, c->password, &c->verified)) return false;
    if (!c->verified) return wrong_password(c, true);
    if (!strcmp(c->password, c->new_password)) return reply(c, 422, "PASSWORD_UNCHANGED");
    if (!eventora_password_set(&c->input, c->new_password, c->iterations)) return false;
    rc = eventora_db_write(c->db, finish_credentials, c);
    if (rc == SQLITE_ABORT) return wrong_password(c, true);
    if (rc != SQLITE_OK) return database_error(c, rc);
    c->job->identity.failures = 0;
    return reply(c, 200, "OK");
}

static int record_departure(sqlite3 *db, void *context) {
    call_t *c = context;
    eventora_job_t *job = c->job;
    int64_t id = job->identity.user_id;
    if (job->action != EV_DISCONNECT && !still_owner(job)) return SQLITE_ABORT;
    int rc = eventora_friend_ids(db, id, &c->friends, &c->friend_count);
    if (rc != SQLITE_OK) return rc;
    eventora_user_t user;
    rc = eventora_user_by_id(db, id, &user);
    if (rc != SQLITE_OK || user.last_seen >= job->last_seen) return rc;
    return eventora_user_set_last_seen(db, id, job->last_seen);
}

static bool leave(call_t *c) {
    bool quit = !strcmp(c->request.head, "QUIT");
    eventora_job_t *job = c->job;
    if (job->identity.user_id) {
        job->last_seen = eventora_clock_now(c->clock);
        int rc = eventora_db_write(c->db, record_departure, c);
        if (rc != SQLITE_OK) return database_error(c, rc);
    }
    job->action = quit ? EV_QUIT : EV_LOGOUT;
    return reply(c, 200, quit ? "BYE" : "OK");
}

static bool ping(call_t *c) {
    return reply(c, 200, "PONG");
}

typedef struct {
    const char *name;
    enum { ANY, GUEST, USER } access;
    bool (*run)(call_t *);
    size_t required;
    const char *keys[5];
} command_t;

/* Các khóa bắt buộc đứng trước, theo thứ tự báo lỗi của giao thức. */
static const command_t commands[] = {
    {"PING", ANY, ping, 0, {NULL}},
    {"QUIT", ANY, leave, 0, {NULL}},
    {"LOGOUT", USER, leave, 0, {NULL}},
    {"LOGIN", GUEST, login, 2, {"username", "password"}},
    {"REGISTER", GUEST, register_user, 3, {"username", "password", "full_name", "email"}},
    {"GET_PROFILE", USER, get_profile, 0, {"user_id", "username"}},
    {"UPDATE_PROFILE", USER, update_profile, 0, {"full_name", "email", "bio"}},
    {"CHANGE_PASSWORD", USER, change_password, 2, {"old_password", "new_password"}},
    {"SEND_FRIEND_REQUEST", USER, eventora_send_friend_request, 0, {"user_id", "username", "message"}},
    {"RESPOND_FRIEND_REQUEST", USER, eventora_respond_friend_request, 2, {"request_id", "action"}},
    {"UNFRIEND", USER, eventora_unfriend, 0, {"user_id", "username"}},
    {"GET_FRIENDS", USER, eventora_get_friends, 0, {"filter_status", "keyword", "page", "page_size"}},
    {"GET_FRIEND_REQUESTS", USER, eventora_get_friend_requests, 0, {"direction", "page", "page_size"}}
};

static bool dispatch(call_t *c) {
    static const char *const protected_commands[] = {
        "GET_EVENTS", "GET_EVENT_DETAIL", "GET_EVENT_MEMBERS", "CREATE_EVENT", "UPDATE_EVENT",
        "DELETE_EVENT", "INVITE_TO_EVENT", "RESPOND_EVENT_INVITATION",
        "REQUEST_JOIN_EVENT", "DECIDE_JOIN_REQUEST"
    };
    eventora_job_t *job = c->job;
    if (eventora_frame_decode_request(job->line, job->len, &c->request) != EVENTORA_FRAME_OK) {
        job->command = "DECODE";
        return reply(c, 400, "MALFORMED_FRAME");
    }
    const command_t *cmd = NULL;
    for (size_t i = 0; i < sizeof(commands) / sizeof(*commands); ++i) {
        if (!strcmp(c->request.head, commands[i].name)) {
            cmd = &commands[i];
            break;
        }
    }
    if (!cmd) {
        for (size_t i = 0; i < sizeof(protected_commands) / sizeof(*protected_commands); ++i) {
            if (!job->identity.user_id && !strcmp(c->request.head, protected_commands[i])) {
                return reply(c, 401, "AUTHENTICATION_REQUIRED");
            }
        }
        return reply(c, 400, "UNKNOWN_COMMAND");
    }
    job->command = cmd->name;
    if (cmd->access == GUEST && job->identity.user_id) return reply(c, 400, "ALREADY_AUTHENTICATED");
    if (cmd->access == USER && !job->identity.user_id) return reply(c, 401, "AUTHENTICATION_REQUIRED");
    const char *unknown;
    if (!eventora_frame_validate_allowed_keys(&c->request, cmd->keys,
                                               sizeof(cmd->keys) / sizeof(*cmd->keys), &unknown)) {
        return invalid(c, unknown);
    }
    bool target_required = cmd->run == eventora_send_friend_request || cmd->run == eventora_unfriend;
    if (target_required) {
        bool has_id = eventora_frame_find_field(&c->request, "user_id") != NULL;
        bool has_name = eventora_frame_find_field(&c->request, "username") != NULL;
        if (has_id == has_name) return invalid(c, has_name ? "username" : "user_id");
    }
    for (size_t i = 0; cmd->keys[i]; ++i) {
        const eventora_field_t *f = eventora_frame_find_field(&c->request, cmd->keys[i]);
        if (f ? !read_field(c, f) : i < cmd->required) return invalid(c, cmd->keys[i]);
    }
    if (target_required &&
        (c->input.user_id == job->identity.user_id ||
         (*c->input.username && !sqlite3_stricmp(c->input.username, job->identity.username)))) {
        return reply(c, 400, "CANNOT_TARGET_SELF");
    }
    if (cmd->access == GUEST) strcpy(job->log_username, c->input.username);
    if (!c->db && cmd->run != ping && (cmd->access != ANY || job->identity.user_id)) {
        return reply(c, 500, "INTERNAL_ERROR");
    }
    job->renew_idle = true;
    return cmd->run(c);
}

static bool push_presence(call_t *c) {
    if (!c->friend_count) return true;
    eventora_job_t *job = c->job;
    eventora_frame_t frame;
    eventora_frame_init(&frame);
    bool ok = eventora_frame_set_push(&frame, 103, "PUSH_FRIEND_STATUS") &&
              number(&frame, "user_id", job->identity.user_id) &&
              eventora_frame_add_field(&frame, "username", job->identity.username) &&
              eventora_frame_add_field(&frame, "status", job->action == EV_LOGIN ? "ONLINE" : "OFFLINE") &&
              number(&frame, "last_seen", job->last_seen) &&
              eventora_job_push(job, &frame, c->friends, c->friend_count);
    eventora_frame_destroy(&frame);
    return ok;
}

/* Cả tiêu đề và các dòng ITEM được giao cho luồng mạng trong cùng một job. */
static bool encode_reply(call_t *c) {
    eventora_tx_buf_t *out = &c->job->reply;
    if (eventora_tx_buf_append_frame(out, &c->reply, EVENTORA_EOL_CRLF) != EVENTORA_TX_OK) return false;
    size_t length;
    const uint8_t *items = eventora_tx_buf_peek(&c->items, &length);
    return !length || eventora_tx_buf_append(out, items, length) == EVENTORA_TX_OK;
}

void eventora_handle_request(eventora_job_t *job, sqlite3 *db) {
    eventora_handle_request_with_policy(job, db, NULL, EVENTORA_PBKDF2_ITERATIONS);
}

void eventora_handle_request_with_policy(eventora_job_t *job, sqlite3 *db,
                                         const eventora_clock_t *clock, unsigned iterations) {
    call_t c = {.db = db, .job = job, .clock = clock, .iterations = iterations};
    if (job->action == EV_DISCONNECT) {
        int rc = eventora_db_write(db, record_departure, &c);
        job->status = rc == SQLITE_OK && push_presence(&c) ? 200 : 500;
        free(c.friends);
        return;
    }
    eventora_frame_init(&c.request);
    eventora_frame_init(&c.reply);
    eventora_identity_t original = job->identity;
    c.page = 1;
    c.page_size = EVENTORA_DEFAULT_PAGE_SIZE;
    eventora_tx_buf_init(&c.items, EVENTORA_MAX_TX_BUFFER);
    if (!dispatch(&c) ||
        ((job->action == EV_LOGIN || job->action == EV_LOGOUT || job->action == EV_QUIT) &&
         !push_presence(&c)) ||
        !encode_reply(&c)) {
        eventora_tx_buf_consume(&job->reply, eventora_tx_buf_len(&job->reply));
        job->action = EV_KEEP;
        job->identity = original;
        job->status = 500;
        job->reason = "INTERNAL_ERROR";
    }
    free(c.friends);
    eventora_tx_buf_destroy(&c.items);
    if (c.request.storage) OPENSSL_cleanse(c.request.storage, c.request.storage_len);
    eventora_frame_destroy(&c.request);
    eventora_frame_destroy(&c.reply);
    OPENSSL_cleanse(&c, sizeof(c));
}
