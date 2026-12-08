#include "request.h"
#include "eventora/server/event_queries.h"

typedef enum { INVITE, RESPOND, REQUEST, DECIDE } operation_t;
typedef enum { INVITED, PENDING, ACCEPTED, DECLINED, REJECTED } outcome_t;
static const char *const statuses[] = {
    [INVITED] = "INVITED", [PENDING] = "REQUEST_PENDING", [ACCEPTED] = "ACCEPTED",
    [DECLINED] = "DECLINED", [REJECTED] = "REJECTED"
};

typedef struct {
    call_t *call;
    operation_t op;
    eventora_event_t event;
    eventora_member_t member;
    outcome_t next;
    int error;
    const char *reason;
} change_t;

static int reject(change_t *x, int status, const char *reason) {
    x->error = status;
    x->reason = reason;
    return SQLITE_ABORT;
}

static int check_access(change_t *x) {
    call_t *c = x->call;
    const eventora_event_t *e = &x->event;
    int64_t actor = c->job->identity.user_id;
    bool owner = actor == e->creator_id;
    if (x->op == INVITE) {
        if (!owner && (strcmp(e->visibility, "PUBLIC") || strcmp(e->relation, "ACCEPTED"))) {
            return reject(x, 403, "NOT_AUTHORIZED_TO_INVITE");
        }
        const char *relation;
        int64_t request_id;
        int rc = eventora_relation(c->db, actor, x->member.id, &relation, &request_id);
        if (rc != SQLITE_OK) return rc;
        if (strcmp(relation, "FRIEND")) return reject(x, 403, "NOT_FRIENDS");
    }
    if (x->op == DECIDE) {
        if (!owner) return reject(x, 403, "NOT_EVENT_ORGANIZER");
        if (strcmp(x->member.status, "REQUEST_PENDING")) return reject(x, 404, "JOIN_REQUEST_NOT_FOUND");
    }
    if (x->op == RESPOND && strcmp(x->member.status, "INVITED")) {
        return reject(x, 404, "INVITATION_NOT_FOUND");
    }
    return SQLITE_OK;
}

/* Chỉ chủ sự kiện mới có thể nâng lời giới thiệu, mời lại người đã bị
 * từ chối hoặc nhận ngay người đang xin vào. */
static int invite(change_t *x) {
    eventora_member_t *m = &x->member;
    int64_t actor = x->call->job->identity.user_id;
    bool owner = actor == x->event.creator_id;
    if (!strcmp(m->status, "INVITED") && (!owner || m->invited_by == actor)) {
        return reject(x, 409, "INVITATION_PENDING");
    }
    if (!strcmp(m->status, "REQUEST_PENDING")) {
        if (!owner) return reject(x, 409, "JOIN_REQUEST_PENDING");
        x->next = ACCEPTED;
        return SQLITE_OK;
    }
    if (!owner && !strcmp(m->status, "REJECTED")) return reject(x, 409, "JOIN_REQUEST_REJECTED");
    x->next = INVITED;
    m->invited_by = actor;
    m->message[0] = 0;
    return eventora_user_by_id(x->call->db, actor, &x->call->user);
}

static int transition(change_t *x) {
    eventora_member_t *m = &x->member;
    if (x->op == DECIDE) {
        x->next = x->call->accept ? ACCEPTED : REJECTED;
        return SQLITE_OK;
    }
    if (!strcmp(m->status, "ACCEPTED")) return reject(x, 409, "ALREADY_MEMBER");
    if (x->op == INVITE) return invite(x);

    /* Xin vào khi đang được mời có cùng hiệu lực với đồng ý lời mời. */
    if (x->op == RESPOND && !x->call->accept) {
        x->next = DECLINED;
        return SQLITE_OK;
    }
    if (!strcmp(m->status, "REQUEST_PENDING")) return reject(x, 409, "JOIN_REQUEST_PENDING");
    if (!strcmp(m->status, "REJECTED")) return reject(x, 409, "JOIN_REQUEST_REJECTED");
    if (strcmp(m->status, "INVITED")) m->invited_by = 0;
    x->next = m->invited_by == x->event.creator_id ? ACCEPTED : PENDING;
    if (x->next == PENDING) strcpy(m->message, x->call->message);
    return SQLITE_OK;
}

static int write_change(sqlite3 *db, void *ctx) {
    change_t *x = ctx;
    call_t *c = x->call;
    if (!still_owner(c->job)) return SQLITE_ABORT;
    int64_t actor = c->job->identity.user_id;
    eventora_event_t *e = &x->event;
    int rc = eventora_event_get(db, actor, c->event_id, e);
    if (rc == SQLITE_NOTFOUND) return reject(x, 404, "EVENT_NOT_FOUND");
    if (rc != SQLITE_OK) return rc;

    int64_t id = x->op == INVITE || x->op == DECIDE ? c->input.user_id : actor;
    rc = eventora_member_get(db, e->id, id, c->input.username, &x->member);
    if (rc == SQLITE_NOTFOUND) return reject(x, 404, "USER_NOT_FOUND");
    if (rc != SQLITE_OK) return rc;
    rc = check_access(x);
    if (rc != SQLITE_OK) return rc;
    int64_t now = eventora_clock_now(c->clock);
    if (e->end <= now) return reject(x, 409, "EVENT_ALREADY_FINISHED");
    rc = transition(x);
    if (rc != SQLITE_OK) return rc;

    /* eventora_event_get đếm người đã tham gia trong cùng BEGIN IMMEDIATE.
     * Lời mời không giữ chỗ. Từ chối vẫn được phép khi đã đủ chỗ. */
    if ((x->next == ACCEPTED || x->next == PENDING) && e->capacity && e->participants >= e->capacity) {
        return reject(x, 409, "EVENT_CAPACITY_REACHED");
    }
    strcpy(x->member.status, statuses[x->next]);
    x->member.updated = now;
    return eventora_member_save(db, e->id, &x->member);
}

static bool notify(const change_t *x, int code, const char *name, int64_t recipient) {
    const eventora_event_t *e = &x->event;
    const eventora_member_t *m = &x->member;
    eventora_frame_t frame;
    eventora_frame_init(&frame);
    bool ok = eventora_frame_set_push(&frame, code, name) &&
              number(&frame, "event_id", e->id) && eventora_frame_add_field(&frame, "title", e->title);
    if (code == 110) {
        ok = ok && number(&frame, "start_time", e->start) && number(&frame, "inviter_id", m->invited_by) &&
             eventora_frame_add_field(&frame, "inviter_name", x->call->user.full_name) &&
             number(&frame, "pre_approved", m->invited_by == e->creator_id);
    }
    if (code == 111 || code == 113) {
        ok = ok && number(&frame, code == 111 ? "requester_id" : "user_id", m->id) &&
             eventora_frame_add_field(&frame, "username", m->username) &&
             eventora_frame_add_field(&frame, "full_name", m->full_name);
    }
    if (code == 111) {
        ok = ok && eventora_frame_add_field(&frame, "message", m->message) &&
             (!m->invited_by || number(&frame, "referred_by", m->invited_by));
    }
    if (code == 112 || code == 113) {
        ok = ok && eventora_frame_add_field(&frame, "result",
                                             x->next == PENDING ? "PENDING_APPROVAL" : m->status);
    }
    if (ok) ok = eventora_job_push(x->call->job, &frame, &recipient, 1);
    eventora_frame_destroy(&frame);
    return ok;
}

static bool notify_change(const change_t *x) {
    if (x->next == INVITED) return notify(x, 110, "PUSH_EVENT_INVITE", x->member.id);
    if (x->op == DECIDE || x->op == INVITE) return notify(x, 112, "PUSH_JOIN_DECIDED", x->member.id);
    if (x->member.invited_by &&
        !notify(x, 113, "PUSH_INVITATION_RESPONDED", x->member.invited_by)) return false;
    return x->next != PENDING || notify(x, 111, "PUSH_JOIN_REQ", x->event.creator_id);
}

static bool change_participation(call_t *c, operation_t op) {
    change_t x = {.call = c, .op = op};
    int rc = eventora_db_write(c->db, write_change, &x);
    if (x.error) return reply(c, x.error, x.reason);
    if (rc != SQLITE_OK) return database_error(c, rc);
    /* Chỉ gửi sau khi giao dịch đã commit, kể cả khi phải thử lại vì SQLITE_BUSY. */
    if (!notify_change(&x)) return false;
    bool created = x.next == INVITED || (op == REQUEST && x.next == PENDING);
    return reply(c, created ? 201 : 200, created ? "CREATED" : "OK") &&
           number(&c->reply, "event_id", c->event_id) &&
           ((op != INVITE && op != DECIDE) || number(&c->reply, "user_id", x.member.id)) &&
           eventora_frame_add_field(&c->reply, "status", x.member.status);
}

bool eventora_invite_to_event(call_t *c) {
    return change_participation(c, INVITE);
}

bool eventora_respond_event_invitation(call_t *c) {
    return change_participation(c, RESPOND);
}

bool eventora_request_join_event(call_t *c) {
    return change_participation(c, REQUEST);
}

bool eventora_decide_join_request(call_t *c) {
    return change_participation(c, DECIDE);
}
