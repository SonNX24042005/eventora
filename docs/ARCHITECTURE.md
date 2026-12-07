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

> **Triển khai ở `gd02-01`.** Sơ đồ bên dưới mô tả kiến trúc đích. Phiên bản hiện tại dùng `poll()` trong `src/server/net/loop.c`. Chỉ luồng mạng sở hữu socket, hàng đợi từng kết nối và bộ đệm gửi nhận. Mỗi lần, luồng mạng giao một bản sao lệnh của mỗi kết nối cho nhóm luồng trong `src/server/net/pool.c`. Khi nhận kết quả qua hàng đợi và tín hiệu `eventfd`, luồng mạng kiểm tra `conn_id` để loại kết quả của kết nối đã đóng.

> **Lưu trữ ở `gd02-02`.** Khi biên dịch, CMake nhúng khối SQL ở mục 8 của [lược đồ cơ sở dữ liệu](./DATABASE_SCHEMA.md). Khi khởi động, `src/server/storage/database.c` kiểm tra phiên bản và khởi tạo `data/eventora.db` theo thư mục chạy server. Mỗi luồng xử lý có một kết nối SQLite riêng. Các hàm trong `src/server/storage/users.c` tạo, tra cứu và cập nhật bản ghi người dùng.

> **Tài khoản và phiên ở `gd02-03` và `gd02-04`.** `src/server/service/accounts.c` kiểm tra trạng thái phiên, tham số và quyền xem hồ sơ. `src/server/service/credentials.c` tạo và kiểm tra mật khẩu bằng PBKDF2-HMAC-SHA256. Trong `src/server/net/sessions.c`, mỗi `user_id` đang trực tuyến gắn với một `conn_id` trong RAM. Chỉ luồng mạng đổi chủ phiên. Mỗi lệnh nhận thông tin phiên khi được giao cho worker, nên `GET_PROFILE` gửi liền sau `LOGIN` thấy kết quả của lệnh đăng nhập. Phiên cũ bị thay thế nhận `199`. Bạn bè nhận `103` khi người dùng thực sự chuyển trạng thái trực tuyến hoặc ngoại tuyến.

> **Quan hệ bạn bè từ `gd03-02` đến `gd03-05`.** `src/server/service/friends.c` xử lý các lệnh kết bạn. `src/server/storage/friend_queries.c` đọc và ghi SQLite. Hai lời mời ngược chiều dùng chung một `request_id` và chuyển quan hệ sang `ACCEPTED`. Khi hủy kết bạn, server xóa quan hệ và các lời mời sự kiện `INVITED` giữa hai người trong cùng một giao dịch. Thông báo `101`, `102`, `104` và `114` chỉ được tạo sau khi giao dịch tương ứng thành công.

`GET_FRIENDS` lấy danh sách tài khoản đang trực tuyến một lần cho mỗi yêu cầu, xếp bạn trực tuyến lên trước và phân trang sau khi lọc. `GET_FRIEND_REQUESTS` trả lời mời đang chờ theo chiều `INCOMING` hoặc `OUTGOING`, mới nhất trước. Chạy `ctest --test-dir build -R integration_friends --output-on-failure` để kiểm tra cả năm lệnh qua TCP. Bài kiểm thử tạo dữ liệu sự kiện trực tiếp trong SQLite tạm để kiểm tra việc thu hồi lời mời khi hủy kết bạn.

### Quản lý sự kiện và giao diện ở giai đoạn 4

`src/server/service/events.c` kiểm tra tham số và quyền truy cập cho sáu lệnh sự kiện. `src/server/storage/event_queries.c` dùng chung điều kiện hiển thị cho danh sách, chi tiết, thành viên, sửa và xóa. Người không thấy sự kiện riêng tư nhận `404`. Người xem được sự kiện nhưng không phải chủ nhận `403` nếu sửa hoặc xóa. Khi phân trang, số lượng và các dòng `ITEM` được đọc trong cùng giao dịch.

Khi tạo sự kiện, server lưu sự kiện và vai trò người tổ chức trong cùng giao dịch. Khi chuyển sang riêng tư, server xóa yêu cầu đang chờ và lời mời do thành viên gửi. Khi xóa sự kiện, SQLite tự xóa các bản ghi liên quan qua khóa ngoại. Sau khi giao dịch thành công, server tạo các thông báo `112`, `114`, `120` hoặc `121` và chuyển tới đúng phiên đang trực tuyến.

`src/ui/window.c` quản lý phiên và chuyển màn hình. `src/ui/dashboard.c` hiển thị bạn bè và sự kiện. `src/ui/editor.c` xử lý biểu mẫu sự kiện. Trong `src/ui/channel.c`, một cặp socket nội bộ nối GTK với `eventora_client_run_configured()`. Lõi C chạy trên luồng riêng, dùng `poll()` để chờ lệnh và nhận dữ liệu TCP như CLI. Luồng GTK đọc phản hồi qua `g_unix_fd_add()`, xử lý riêng thông báo `1xx` và đợi đủ số dòng `ITEM` trước khi mở lại thao tác cho người dùng. Xem [quy tắc luồng của GTK 4](https://docs.gtk.org/gtk4/section-threading.html) và [hướng dẫn chạy](./RUN_UI.md).

Để kiểm tra riêng các lệnh tài khoản qua TCP, chạy `ctest --test-dir build -R integration_accounts --output-on-failure` sau khi biên dịch. Bài kiểm thử dùng cổng cục bộ do hệ điều hành chọn và tệp SQLite tạm. Phiên bản hiện tại dùng TCP thuần, vì vậy hãy dùng mật khẩu mẫu trong môi trường thử nghiệm.

```mermaid
flowchart LR
    subgraph Clients["Phía client"]
        CLI["eventora_cli (poll STDIN + socket)"]
        UI["eventora_ui (GTK 4 + socketpair)"]
        LibClient["libeventora_client (framing, auto PING 60s, tách 1xx)"]
        Tools["nc / telnet / load_tester"]

        CLI --> LibClient
        UI --> LibClient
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

Ở `gd03-01`, giả sử An và Bình là bạn và cùng trực tuyến. An gửi `LOGOUT` trong lúc Bình mới gõ `PI`. Bình nhận ngay `103` và có thể gõ tiếp `NG` để hoàn tất lệnh `PING`.

```mermaid
sequenceDiagram
    participant A as Client của An
    participant Net as Luồng mạng
    participant W as Luồng xử lý
    participant DB as SQLite
    participant B as Client của Bình

    A->>Net: LOGOUT
    Net->>W: Giao lệnh kèm mã kết nối của An
    W->>DB: Đọc danh sách bạn và ghi last_seen trong giao dịch
    DB-->>W: COMMIT thành công
    W->>Net: Trả kết quả kèm thông báo 103 qua hàng đợi và báo eventfd
    Net->>Net: Kiểm tra kết nối của An rồi gỡ phiên
    Net->>Net: Xếp thông báo vào bộ đệm của các bạn đang trực tuyến
    Net-->>A: 200 OK
    Net-->>B: 103 PUSH_FRIEND_STATUS của An, trạng thái OFFLINE
    B->>Net: PING
    Net-->>B: 200 PONG
```

- Trong `src/server/net/push.c`, `eventora_job_push()` sao chép danh sách người nhận và mã hóa mỗi thông báo một lần. Sau khi giao dịch thành công, luồng mạng kiểm tra phiên hiện tại của từng người nhận. Server bỏ qua người thực hiện, phiên cũ và người ngoại tuyến. Server không lưu thông báo để phát lại.
- Chỉ luồng mạng ghi vào bộ đệm gửi. `eventora_peer_complete()` thêm nguyên khối phản hồi, gồm cả các dòng `ITEM`. Thông báo không thể chen vào giữa khối. Riêng `199` được gửi trực tiếp đến kết nối sắp đóng, kể cả khi tài khoản đã chuyển sang kết nối khác.
- Trong `src/client/session.c`, `poll()` theo dõi cả bàn phím và socket. CLI hiển thị ngay thông báo. Ứng dụng C hoặc C++ có thể dùng `eventora_client_run_with_push()` để nhận riêng các khung `1xx` qua callback. Hàng đợi lệnh đang chờ chỉ thay đổi khi nhận phản hồi của lệnh.
- Chạy `ctest --test-dir build -R 'unit_auth|unit_push|unit_ping|integration_accounts' --output-on-failure` để kiểm tra xác thực và thông báo. Các ca tích hợp tạo sẵn quan hệ bạn bè trong SQLite tạm để kiểm tra `103` và thay phiên để kiểm tra `199`. Các mã của nghiệp vụ chưa triển khai dùng bản tin mẫu từ [đặc tả giao thức](./PROTOCOL_SPEC.md).

---

## 3. Bản đồ phụ thuộc các module C

Theo cấu trúc mục tiêu trong `CMakeLists.txt` và cây thư mục `include/`, `src/`, `tests/`:

```mermaid
flowchart TD
    subgraph Executables["Chương trình thực thi"]
        ServerBin["eventora_server (src/server/main.c)"]
        CliBin["eventora_cli (src/cli/main.c)"]
        UiBin["eventora_ui (src/ui/main.c)"]
    end

    subgraph CoreLibs["Thư viện tĩnh nội bộ"]
        subgraph ServerCore["eventora_server_core (src/server/)"]
            SrvCfg["server_config.c (đã có)"]
            SrvNet["net/ - poll, kết nối TCP, nhóm luồng"]
            SrvSvc["service/ - tài khoản, hồ sơ, phiên, bạn bè và sự kiện"]
            SrvStore["storage/ - SQLite, người dùng, quan hệ, sự kiện và số liệu đăng nhập"]
            SrvLog["log/ - ghi log bất đồng bộ"]

            SrvCfg --> SrvNet
            SrvNet -->|Khởi tạo kết nối SQLite| SrvStore
            SrvNet --> SrvSvc
            SrvSvc --> SrvStore
            SrvNet -.-> SrvLog
            SrvSvc -.-> SrvLog
            SrvStore -.-> SrvLog
        end

        Desktop["eventora_desktop (src/ui/)"]
        ClientLib["eventora_client (src/client/)"]
        ProtoLib["eventora_protocol (src/protocol/)"]
        CommonLib["eventora_common (src/common/clock.c, config.h)"]
    end

    subgraph External["Thư viện hệ thống"]
        Gtk["GTK 4 >= 4.8"]
        Threads["pthread"]
        SQLite["SQLite3 >= 3.37"]
        OpenSSL["OpenSSL Crypto + SSL"]
    end

    subgraph Tests["Kiểm thử (CTest + CI)"]
        UnitTests["tests/unit/ (coverage > 90%)"]
        SchemaTest["tests/schema/check_schema.py"]
        LoadTest["tests/integration/ và tests/load/ (dự kiến)"]
    end

    ServerBin --> ServerCore
    CliBin --> ClientLib
    UiBin --> Desktop
    Desktop --> ClientLib
    Desktop --> Gtk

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
