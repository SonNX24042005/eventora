# Kiến trúc tổng thể hệ thống — Eventora

| Thông tin tài liệu | Chi tiết |
| :--- | :--- |
| **Tên dự án** | **Eventora** — ứng dụng quản lý sự kiện và kết nối bạn bè |
| **Mã tài liệu** | `DOC-ARCH-01` |
| **Đường dẫn tệp** | `docs/ARCHITECTURE.md` |
| **Phiên bản** | `1.0.0` |
| **Ngày lập** | 30/11/2026 |
| **Tài liệu nguồn** | [FEATURE_SPEC.md](./FEATURE_SPEC.md) (`v2.0.1`), [DATABASE_SCHEMA.md](./DATABASE_SCHEMA.md) (`v1.0.0`), [PROTOCOL_SPEC.md](./PROTOCOL_SPEC.md) (`v1.0.1`), `CMakeLists.txt` |

Tài liệu này tóm lược bức tranh tổng thể kiến trúc của hệ thống **Eventora** dưới dạng sơ đồ để nắm nhanh luồng hoạt động và ranh giới module. Chi tiết nghiệp vụ, lược đồ dữ liệu và định dạng bản tin giữ nguyên tại ba tài liệu đặc tả gốc, không lặp lại ở đây.

---

## 1. Kiến trúc tổng thể và mô hình đa luồng (client – server)

```mermaid
flowchart LR
    subgraph Clients["Phía client"]
        CLI["eventora_cli (poll STDIN + socket)"]
        UI["Giao diện UI (dự kiến GĐ 4-5)"]
        LibClient["libeventora_client (framing, auto PING 60s, tách 1xx)"]
        Tools["nc / telnet / load_tester"]

        CLI --> LibClient
        UI -.-> LibClient
    end

    subgraph Server["Tiến trình eventora_server"]
        subgraph NetLayer["Luồng mạng (1 network thread - không chặn)"]
            Epoll["Vòng lặp epoll level-triggered (listen_fd, client_fd, eventfd, signalfd)"]
            Session["client_session_t (conn_id 64-bit, refcount, FSM, rx_buf 64KiB, inbox 32, tx_buf 1MiB)"]
            Epoll <--> Session
        end

        subgraph Queues["Hàng đợi điều phối phiên"]
            ReadyQ["ready_queue (20 lệnh thường, cờ scheduled bảo đảm FIFO)"]
            AuthQ["auth_queue (REGISTER, LOGIN, CHANGE_PASSWORD)"]
        end

        subgraph Workers["Nhóm luồng xử lý"]
            WorkerPool["worker pool (mặc định 8 luồng - service + SQLite conn riêng)"]
            AuthPool["auth pool (mặc định 4 luồng - PBKDF2-HMAC-SHA256 + SQLite conn riêng)"]
        end

        subgraph SharedState["Trạng thái RAM và lưu trữ"]
            SessionMap["session_map trong RAM (user_id -> session, pthread_rwlock_t)"]
            DB["SQLite WAL: data/eventora.db (users, friendships, events, event_participants)"]
        end

        subgraph Logging["Ghi log bất đồng bộ (FEAT-17)"]
            LogQ["log_queue (8192 mục, mutex + cond)"]
            Logger["1 luồng logger riêng"]
            LogOut["logs/eventora_server.log + stderr"]
            LogQ --> Logger --> LogOut
        end

        Session -->|"tách khung xong"| ReadyQ
        Session -->|"lệnh băm mật khẩu"| AuthQ
        ReadyQ --> WorkerPool
        AuthQ --> AuthPool

        WorkerPool <-->|"rwlock + refcount"| SessionMap
        AuthPool <-->|"rwlock + refcount"| SessionMap
        WorkerPool <-->|"BEGIN IMMEDIATE"| DB
        AuthPool <-->|"BEGIN IMMEDIATE"| DB

        WorkerPool -->|"ghi tx_buf + đánh thức eventfd"| Epoll
        AuthPool -->|"ghi tx_buf + đánh thức eventfd"| Epoll

        Epoll -.->|"không chờ nếu đầy"| LogQ
        WorkerPool -.->|"chờ nếu đầy"| LogQ
        AuthPool -.->|"chờ nếu đầy"| LogQ
    end

    LibClient <-->|"TCP :8888 (tùy chọn --tls)"| Epoll
    Tools <-->|"TCP :8888"| Epoll
```

**Ghi chú chốt ý:**
- `network thread` không bao giờ chặn: không truy vấn SQLite, không băm mật khẩu, không chờ ghi đĩa log.
- Mỗi phiên chỉ nằm trong `ready_queue` hoặc `auth_queue` tối đa một lần tại một thời điểm (nhờ cờ `scheduled`), bảo đảm phản hồi đúng thứ tự FIFO ngay cả khi client gửi liên tiếp (`pipelining`).
- Thứ tự lấy khóa cố định để tránh deadlock: `session_map` → khóa phiên (`inbox` / `tx_buf`) → khóa hàng đợi.

---

## 2. Luồng xử lý một yêu cầu kèm thông báo đẩy `1xx`

Ví dụ minh họa bằng lệnh `SEND_FRIEND_REQUEST` (cùng mẫu xử lý cho các lệnh tạo/cập nhật/xóa sự kiện, mời bạn và duyệt tham gia):

```mermaid
sequenceDiagram
    participant A as "Client A (người gửi)"
    participant Net as "network thread (epoll)"
    participant Q as "ready_queue"
    participant W as "worker thread"
    participant DB as "SQLite (WAL)"
    participant Map as "session_map (rwlock)"
    participant Log as "logger thread"
    participant B as "Client B (đang online)"

    A->>Net: TCP bytes (SEND_FRIEND_REQUEST)
    Net->>Net: recv() -> rx_buf -> tách khung -> đẩy vào inbox A
    Note over Net: Nếu inbox đầy (32 khung), tạm gỡ EPOLLIN để backpressure
    Net->>Q: Đưa phiên A vào ready_queue (đặt cờ scheduled)
    Q->>W: Worker lấy phiên A và lấy 1 khung đầu inbox

    W->>W: Kiểm tra cú pháp, trạng thái phiên, miền giá trị (bước 1-4)
    W->>DB: BEGIN IMMEDIATE -> kiểm tra tồn tại/nghiệp vụ -> INSERT -> COMMIT
    DB-->>W: Commit thành công (request_id)

    W->>Net: Khóa tx_buf A -> ghi 201 CREATED -> mở khóa
    W->>Map: Khóa đọc -> tra phiên B theo user_id -> tăng refcount B
    Map-->>W: Con trỏ client_session_t của B (nếu online)
    W->>Net: Khóa tx_buf B -> ghi 101 PUSH_FRIEND_REQ -> giảm refcount B
    W->>Net: Ghi eventfd đánh thức epoll_wait()
    W->>Log: Đẩy bản ghi log INFO vào log_queue
    W->>Q: Nếu inbox A còn khung -> đưa A về cuối queue; ngược lại xóa scheduled

    Net->>A: Bật EPOLLOUT -> send() xả tx_buf A (201 CREATED) -> gỡ EPOLLOUT
    Net->>B: Bật EPOLLOUT -> send() xả tx_buf B (101 PUSH_FRIEND_REQ) -> gỡ EPOLLOUT
```

**Ghi chú chốt ý:**
- Thông báo đẩy `1xx` chỉ được ghi vào `tx_buf` của người nhận sau khi giao dịch SQLite `COMMIT` thành công. Với phản hồi danh sách nhiều dòng (`200|OK` + `N` dòng `ITEM`), worker giữ khóa `tx_buf` trọn khối để `1xx` không chen vào giữa.
- Nếu người nhận đang offline (không có trong `session_map`), server không lưu thông báo; người nhận lấy lại dữ liệu qua lệnh truy vấn bù tương ứng khi đăng nhập lại.

---

## 3. Bản đồ phụ thuộc các module C

Theo cấu trúc mục tiêu trong `CMakeLists.txt` và cây thư mục `include/`, `src/`, `tests/`:

```mermaid
flowchart TD
    subgraph Executables["Chương trình thực thi"]
        ServerBin["eventora_server (src/server/main.c)"]
        CliBin["eventora_cli (src/cli/main.c)"]
        UiBin["UI ứng dụng (dự kiến GĐ 4-5)"]
    end

    subgraph CoreLibs["Thư viện tĩnh nội bộ"]
        subgraph ServerCore["eventora_server_core (src/server/)"]
            SrvCfg["server_config.c (đã có)"]
            SrvNet["net/ - epoll, session, thread pool (chưa code)"]
            SrvSvc["service/ - 23 lệnh nghiệp vụ (chưa code)"]
            SrvStore["storage/ - SQLite DAO, DDL, Q1-Q13 (chưa code)"]
            SrvLog["log/ - async logger (chưa code)"]

            SrvCfg --> SrvNet
            SrvNet --> SrvSvc
            SrvSvc --> SrvStore
            SrvNet -.-> SrvLog
            SrvSvc -.-> SrvLog
            SrvStore -.-> SrvLog
        end

        ClientLib["eventora_client (src/client/)"]
        ProtoLib["eventora_protocol (src/protocol/)"]
        CommonLib["eventora_common (src/common/clock.c, config.h)"]
    end

    subgraph External["Thư viện hệ thống"]
        Threads["pthread"]
        SQLite["SQLite3 >= 3.37"]
        OpenSSL["OpenSSL Crypto + SSL"]
    end

    subgraph Tests["Kiểm thử (CTest + CI)"]
        UnitTests["tests/unit/ (coverage > 90%)"]
        SchemaTest["tests/schema/check_schema.py"]
        LoadTest["tests/integration/ và tests/load/ (chưa code)"]
    end

    ServerBin --> ServerCore
    CliBin --> ClientLib
    UiBin -.-> ClientLib

    ServerCore --> ProtoLib
    ServerCore --> CommonLib
    ServerCore --> Threads
    ServerCore --> SQLite
    ServerCore --> OpenSSL

    ClientLib --> ProtoLib
    ClientLib --> CommonLib
    ClientLib --> Threads
    ClientLib --> OpenSSL

    ProtoLib --> CommonLib

    UnitTests -.-> CommonLib
    UnitTests -.-> ProtoLib
    UnitTests -.-> ServerCore
    UnitTests -.-> ClientLib
    LoadTest -.-> ServerBin
```

**Ghi chú chốt ý:**
- `eventora_common` và `eventora_protocol` là hai thư viện dùng chung giữa server và client, giúp giữ nhất quán định dạng khung bản tin và dễ đo độ bao phủ `> 90%` độc lập.
- Trong `eventora_server_core`, luồng phụ thuộc đi một chiều `net/` → `service/` → `storage/` (cả ba tầng cùng ghi qua `log/`), tạo ranh giới rõ để các thành viên phát triển song song.

---

## 4. Liên kết tài liệu chi tiết

- Yêu cầu chức năng, phân quyền, tham số mặc định và tiêu chí nghiệm thu: [FEATURE_SPEC.md](./FEATURE_SPEC.md)
- Sơ đồ ERD, DDL `STRICT`, chỉ mục, trigger và 13 truy vấn mẫu: [DATABASE_SCHEMA.md](./DATABASE_SCHEMA.md)
- Văn phạm ABNF, đặc tả 23 lệnh, 12 thông báo đẩy `1xx` và 37 mã lỗi: [PROTOCOL_SPEC.md](./PROTOCOL_SPEC.md)
- Lộ trình triển khai theo tuần và phân công thành viên: [ROADMAP.md](../ROADMAP.md)
