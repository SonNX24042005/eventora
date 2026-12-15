#define _POSIX_C_SOURCE 200809L
#include "eventora/client/client.h"
#include "metrics.h"

#include <errno.h>
#include <netinet/in.h>
#include <netinet/tcp.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/time.h>
#include <time.h>
#include <unistd.h>

/* run.py tạo server và dữ liệu thử trên loopback trước khi chạy chương trình. */
typedef struct {
    int fd;
    int id;
    int64_t event, next_friend;
    eventora_rx_buf_t rx;
    eventora_frame_t frame;
} client_t;

static struct {
    char scenario;
    int users, sockets, threads;
    int64_t started, until, interval, last_login, event_start;
    client_t *clients;
    pthread_barrier_t gate;
    atomic_int remaining;
    atomic_bool failed;
} run;

static void fail(const char *message) {
    fprintf(stderr, "%s\n", message);
    exit(2);
}

static void wait_until(int64_t us) {
    struct timespec ts = {us / 1000000, (us % 1000000) * 1000};
    int rc;
    do {
        rc = clock_nanosleep(CLOCK_MONOTONIC, TIMER_ABSTIME, &ts, NULL);
    } while (rc == EINTR);
    if (rc) fail("Không thể chờ đồng hồ đơn điệu");
}

static void send_all(client_t *c, const char *data, size_t size) {
    int error;
    if (!eventora_send_all(c->fd, data, size, &error)) {
        fprintf(stderr, "Client %d không gửi được lệnh (%s)\n", c->id, strerror(error));
        exit(2);
    }
}

/* Giữ phần dòng chưa đọc cho lần tiếp theo, kể cả khi 20 phản hồi về cùng lúc. */
static void read_frame(client_t *c) {
    char line[EVENTORA_MAX_FRAME_SIZE];
    for (;;) {
        size_t len;
        eventora_frame_status_t status = eventora_rx_buf_pop_line(&c->rx, line, sizeof(line), &len);
        if (status == EVENTORA_FRAME_OK) {
            if (eventora_frame_decode_server_msg(line, len, &c->frame) != EVENTORA_FRAME_OK)
                fail("Phản hồi sai giao thức");
            if (c->frame.kind != EVENTORA_FRAME_KIND_PUSH) return;
            if (c->frame.status_code == 199) fail("Server kết thúc phiên khi đang đo");
            continue;
        }
        if (status != EVENTORA_FRAME_INCOMPLETE) fail("Khung phản hồi không hợp lệ");
        ssize_t n = recv(c->fd, eventora_rx_buf_write_ptr(&c->rx), eventora_rx_buf_avail(&c->rx), 0);
        if (n < 0 && errno == EINTR) continue;
        if (n <= 0 || !eventora_rx_buf_commit(&c->rx, (size_t)n)) {
            fprintf(stderr, "Client %d không nhận đủ phản hồi (%s)\n", c->id,
                    n < 0 ? strerror(errno) : "đã đóng kết nối");
            exit(2);
        }
    }
}

static const char *field(client_t *c, const char *key) {
    const eventora_field_t *f = eventora_frame_find_field(&c->frame, key);
    return f ? f->value : "";
}

static int64_t number(client_t *c, const char *key) {
    const char *s = field(c, key);
    char *end;
    errno = 0;
    long long value = strtoll(s, &end, 10);
    return errno || end == s || *end ? -1 : value;
}

static result_t receive_reply(client_t *c, command_t cmd) {
    read_frame(c);
    eventora_frame_t *r = &c->frame;
    if (r->kind != EVENTORA_FRAME_KIND_RESPONSE) fail("Nhận sai thứ tự khung phản hồi");
    if (cmd == LOGIN && r->status_code == 503 && !strcmp(r->head, "SERVER_BUSY")) return BUSY;
    bool created = cmd == CREATE || cmd == FRIEND || cmd == INVITE;
    if (r->status_code != (created ? 201 : 200)) return ERROR;
    if (cmd == PING) return !strcmp(r->head, "PONG") && !r->field_count ? SUCCESS : ERROR;
    if (strcmp(r->head, created ? "CREATED" : "OK")) return ERROR;
    switch (cmd) {
    case LOGIN:
        return number(c, "user_id") == c->id ? SUCCESS : ERROR;
    case LIST: {
        int64_t count = number(c, "count");
        if (count < 1 || count > 5) return ERROR;
        for (int i = 0; i < count; ++i) {
            read_frame(c);
            if (r->kind != EVENTORA_FRAME_KIND_ITEM || number(c, "event_id") <= 0 ||
                number(c, "creator_id") != c->id) fail("Danh sách sự kiện thiếu hoặc sai ITEM");
        }
        return SUCCESS;
    }
    case DETAIL:
    case UPDATE:
        return number(c, "event_id") == c->event && number(c, "creator_id") == c->id ? SUCCESS : ERROR;
    case CREATE: {
        int64_t id = number(c, "event_id");
        if (id <= 0 || number(c, "creator_id") != c->id) return ERROR;
        c->event = id;
        return SUCCESS;
    }
    case FRIEND:
        return number(c, "request_id") > 0 && !strcmp(field(c, "status"), "PENDING") ? SUCCESS : ERROR;
    case INVITE:
        return number(c, "event_id") == c->event && number(c, "user_id") == run.sockets + 1 &&
               !strcmp(field(c, "status"), "INVITED") ? SUCCESS : ERROR;
    default:
        return ERROR;
    }
}

static void record(client_t *c, command_t cmd, int64_t start, result_t result) {
    measure(cmd, start, result);
    if (result == ERROR && !atomic_exchange(&run.failed, true))
        fprintf(stderr, "Phản hồi ngoài dự kiến cho client %d (%d %s)\n",
                c->id, c->frame.status_code, c->frame.head);
}

static void request(client_t *c, command_t cmd, int step, bool timed) {
    char line[256];
    int n;
    switch (cmd) {
    case LOGIN:
        n = snprintf(line, sizeof(line), "LOGIN|username=load_%d|password=LocalFixture123\n", c->id);
        break;
    case PING:
        n = snprintf(line, sizeof(line), "PING\n");
        break;
    case LIST:
        n = snprintf(line, sizeof(line), "GET_EVENTS|scope=MINE|page_size=5\n");
        break;
    case DETAIL:
        n = snprintf(line, sizeof(line), "GET_EVENT_DETAIL|event_id=%lld\n", (long long)c->event);
        break;
    case CREATE:
        n = snprintf(line, sizeof(line), "CREATE_EVENT|title=Hoc TCP %d|location=Phong B1"
                     "|start_time=%lld|end_time=%lld|visibility=PUBLIC\n", step,
                     (long long)run.event_start, (long long)run.event_start + 3600);
        break;
    case UPDATE:
        n = snprintf(line, sizeof(line), "UPDATE_EVENT|event_id=%lld|location=Phong %d\n",
                     (long long)c->event, step);
        break;
    case FRIEND:
        n = snprintf(line, sizeof(line), "SEND_FRIEND_REQUEST|user_id=%lld\n", (long long)c->next_friend++);
        break;
    case INVITE:
        n = snprintf(line, sizeof(line), "INVITE_TO_EVENT|event_id=%lld|user_id=%d\n",
                     (long long)c->event, run.sockets + 1);
        break;
    default:
        fail("Lệnh không hợp lệ");
        return;
    }
    if (n <= 0 || (size_t)n >= sizeof(line)) fail("Không tạo được lệnh");
    int64_t start = now_us();
    send_all(c, line, (size_t)n);
    result_t result = receive_reply(c, cmd);
    if (timed) record(c, cmd, start, result);
    else if (result != SUCCESS) fail("Đăng nhập chuẩn bị thất bại");
}

static void split_detail(client_t *c) {
    char line[80];
    int len = snprintf(line, sizeof(line), "GET_EVENT_DETAIL|event_id=%d\r\n", c->id);
    int64_t start = now_us();
    for (int offset = 0, part = 0; offset < len; ++part) {
        int remaining = len - offset;
        int chunk = remaining <= 5 ? remaining : 2 + part % 4;
        if (remaining - chunk == 1) --chunk;
        send_all(c, line + offset, (size_t)chunk);
        offset += chunk;
        if (offset < len) wait_until(now_us() + 1000);
    }
    record(c, SPLIT, start, receive_reply(c, DETAIL));
}

static void batch(client_t *c) {
    char data[1024];
    size_t len = 0;
    for (int i = 0; i < 10; ++i) {
        int n = snprintf(data + len, sizeof(data) - len, "PING\nGET_EVENT_DETAIL|event_id=%d\n", c->id);
        if (n <= 0 || (size_t)n >= sizeof(data) - len) fail("Không tạo được nhóm lệnh");
        len += (size_t)n;
    }
    int64_t start = now_us();
    if (send(c->fd, data, len, MSG_NOSIGNAL) != (ssize_t)len)
        fail("Không gửi đủ 20 lệnh trong một lần send");
    /* Mỗi phản hồi có cùng thời điểm gửi. Kiểm tra cả thứ tự PONG và chi tiết. */
    for (int i = 0; i < 20; ++i)
        record(c, BATCH, start, receive_reply(c, i % 2 ? DETAIL : PING));
}

static void mixed(client_t *c) {
    const command_t cycle[] = {PING, LIST, DETAIL, CREATE, UPDATE, FRIEND, INVITE};
    const int size = (int)(sizeof(cycle) / sizeof(*cycle));
    int64_t due = run.started + run.interval * (c->id - 1) / run.sockets;
    for (int step = 0; due < run.until; ++step) {
        wait_until(due);
        if (now_us() >= run.until) break;
        if (c->id <= run.users) request(c, cycle[(c->id - 1 + step) % size], step, true);
        else if (c->id == run.users + 1) split_detail(c);
        else batch(c);
        /* Mỗi phiên chỉ có một thao tác đang chờ, không gửi bù dồn khi bị chậm. */
        due += run.interval;
        if (due < now_us()) due = now_us();
    }
}

static void *worker(void *arg) {
    client_t *c = arg;
    if (run.scenario == 'C' || run.scenario == 'D' || (run.scenario == 'B' && c->id > run.users))
        request(c, LOGIN, 0, false);
    pthread_barrier_wait(&run.gate);
    pthread_barrier_wait(&run.gate);
    if (run.scenario == 'A') {
        /* Chia các socket cho tối đa 16 luồng, giữ tất cả mở suốt lượt đo. */
        for (int64_t due = run.started; due < run.until; due += 1000000) {
            wait_until(due);
            for (int i = c->id - 1; i < run.users; i += run.threads)
                request(&run.clients[i], PING, 0, true);
        }
    } else if (run.scenario == 'B') {
        if (c->id <= run.users) {
            request(c, LOGIN, 0, true);
            if (atomic_fetch_sub(&run.remaining, 1) == 1) run.last_login = now_us();
        } else {
            /* Đo lệnh nhanh trên phiên có sẵn trong lúc nhóm xác thực đang bận. */
            do {
                request(c, PING, 0, true);
                request(c, DETAIL, 0, true);
                wait_until(now_us() + 50000);
            } while (atomic_load(&run.remaining));
        }
    } else {
        mixed(c);
    }
    return NULL;
}

static int argument(const char *s, int min, int max) {
    char *end;
    long v = strtol(s, &end, 10);
    if (!*s || *end || v < min || v > max) fail("Tham số ngoài phạm vi");
    return (int)v;
}

static void connect_clients(int port) {
    eventora_client_config_t cfg = eventora_client_config_default();
    cfg.port = (uint16_t)port;
    run.clients = calloc((size_t)run.sockets, sizeof(client_t));
    if (!run.clients) fail("Không đủ bộ nhớ tạo client");
    for (int i = 0; i < run.sockets; ++i) {
        client_t *c = &run.clients[i];
        c->id = i + 1;
        c->event = c->id;
        c->next_friend = run.sockets + 2;
        eventora_rx_buf_init(&c->rx);
        eventora_frame_init(&c->frame);
        c->fd = eventora_client_connect(&cfg);
        if (c->fd < 0) {
            perror("Không mở được kết nối thử tải");
            exit(2);
        }
        int on = 1;
        struct timeval timeout = {.tv_sec = 120};
        if (setsockopt(c->fd, IPPROTO_TCP, TCP_NODELAY, &on, sizeof(on)) ||
            setsockopt(c->fd, SOL_SOCKET, SO_RCVTIMEO, &timeout, sizeof(timeout)) ||
            setsockopt(c->fd, SOL_SOCKET, SO_SNDTIMEO, &timeout, sizeof(timeout)))
            fail("Không cấu hình được socket");
    }
}

int main(int argc, char **argv) {
    if (argc != 6 || strlen(argv[1]) != 1 || !strchr("ABCD", argv[1][0])) {
        fprintf(stderr, "Cách dùng: load_tester A|B|C|D PORT CLIENTS SECONDS INTERVAL_MS\n"
                        "Chạy tests/load/run.py để tự tạo server và dữ liệu cục bộ.\n");
        return argc == 2 && !strcmp(argv[1], "--help") ? 0 : 2;
    }
    run.scenario = argv[1][0];
    int port = argument(argv[2], 1, 65535);
    run.users = argument(argv[3], 1, run.scenario == 'A' ? 2000 : 1000);
    int seconds = argument(argv[4], 1, 600);
    run.interval = argument(argv[5], 50, 1000) * 1000;
    run.sockets = run.users + (run.scenario == 'B' ? 1 : run.scenario == 'D' ? 2 : 0);
    run.threads = run.scenario == 'A' && run.users > 16 ? 16 : run.sockets;
    run.event_start = time(NULL) + 86400;
    atomic_init(&run.remaining, run.users);
    atomic_init(&run.failed, false);
    connect_clients(port);
    pthread_t *threads = calloc((size_t)run.threads, sizeof(*threads));
    if (!threads || pthread_barrier_init(&run.gate, NULL, (unsigned)run.threads + 1))
        fail("Không khởi tạo được nhóm luồng");
    for (int i = 0; i < run.threads; ++i) {
        if (pthread_create(&threads[i], NULL, worker, &run.clients[i]))
            fail("Không tạo đủ luồng thử tải");
    }
    pthread_barrier_wait(&run.gate);
    run.started = now_us();
    run.until = run.started + (int64_t)seconds * 1000000;
    pthread_barrier_wait(&run.gate);
    for (int i = 0; i < run.threads; ++i) pthread_join(threads[i], NULL);
    pthread_barrier_destroy(&run.gate);
    free(threads);
    if (run.scenario != 'B') wait_until(run.until);
    int64_t end = run.scenario == 'B' ? run.last_login : now_us();
    for (int i = 0; i < run.sockets; ++i) {
        client_t *c = &run.clients[i];
        if (run.scenario == 'D' && i >= run.users) {
            send_all(c, "QUIT\n", 5);
            read_frame(c);
            if (c->frame.status_code != 200 || strcmp(c->frame.head, "BYE"))
                fail("Còn dư phản hồi sau lượt thử truyền dòng");
        }
        close(c->fd);
        eventora_frame_destroy(&c->frame);
    }
    free(run.clients);
    report(run.started, end);
    return atomic_load(&run.failed) ? 1 : 0;
}
