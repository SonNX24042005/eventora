# Eventora

Ứng dụng quản lý sự kiện và kết nối bạn bè.

## Tài liệu bảo vệ

- [Báo cáo Eventora (PDF, 19 trang)](./output/pdf/Bao-cao-Eventora.pdf) trình bày kiến trúc, giao thức TCP, các tình huống sử dụng và kết quả kiểm thử.
- [Slide thuyết trình nhóm 3 (PDF, 12 trang)](./output/slides/Eventora-Nhom-3.pdf) tóm tắt nội dung trình bày trong 10 phút.

## Chạy thử

Xem [hướng dẫn chạy giao diện GTK 4 trên Linux và Windows qua WSL 2](./docs/RUN_UI.md). Sau khi biên dịch, chạy `./build/eventora_server` và `./build/eventora_ui` trong hai terminal riêng. Có thể mở thêm `./build/eventora_cli` để đối chiếu bản tin TCP.

Mặc định Eventora dùng TCP thuần. Để bảo vệ mật khẩu, lệnh và thông báo trên đường truyền, [bật TLS cho cả server và từng client](./docs/RUN_UI.md#bật-tls-cho-server-cli-và-gtk).

Xem [cách chạy kiểm thử chịu tải](./docs/LOAD_TEST.md) và [kết quả đo bốn kịch bản](./docs/LOAD_RESULTS.md). Công cụ tự khởi động server cục bộ với dữ liệu tạm.

Dùng `cmake --build build --target check_resources` để [kiểm tra bộ nhớ và file descriptor bằng Valgrind](./docs/RESOURCE_CHECK.md).

Xem [báo cáo unit test và bằng chứng kiểm thử](./docs/TEST_EVIDENCE.md) để xuất HTML bằng LCOV, đối chiếu Netcat với Wireshark và xem biểu đồ tải.

## Tính năng cốt lõi

- **Đăng ký tài khoản mới**: tạo tài khoản người dùng mới trên hệ thống.
- **Đăng nhập**: xác thực và truy cập vào tài khoản để sử dụng các chức năng.
- **Tạo mới sự kiện**: khởi tạo sự kiện với đầy đủ thông tin gồm thời điểm, địa điểm, phân loại sự kiện (`private` hoặc `public`) và mô tả chi tiết.
- **Mời bạn bè**: gửi lời mời tham gia sự kiện tới danh sách bạn bè.
- **Phản hồi lời mời**: chấp nhận lời mời tham gia sự kiện từ bạn bè.
- **Đăng ký tham gia sự kiện công khai**: gửi yêu cầu xin tham gia một sự kiện `public` bất kỳ.
- **Duyệt yêu cầu tham gia**: người tổ chức chấp nhận yêu cầu tham gia sự kiện từ người dùng khác.

## Danh sách tính năng cần thiết và mức độ quan trọng

Bảng dưới đây liệt kê chi tiết các tính năng cần thiết của hệ thống, phân nhóm chức năng, điểm số đánh giá và mức độ quan trọng tương ứng:

| Thứ tự | Tính năng | Nhóm chức năng | Điểm số | Mức độ quan trọng |
| :---: | :--- | :--- | :---: | :--- |
| 1 | Xử lý truyền dòng | Hạ tầng mạng & giao thức | 1 điểm | Cần thiết (nền tảng giao thức) |
| 2 | Cài đặt cơ chế vào/ra socket trên server | Hạ tầng mạng & giao thức | 2 điểm | Cao (trọng tâm) |
| 3 | Đăng ký và quản lý tài khoản | Tài khoản & phiên làm việc | 2 điểm | Cao (trọng tâm) |
| 4 | Đăng nhập và quản lý phiên | Tài khoản & phiên làm việc | 2 điểm | Cao (trọng tâm) |
| 5 | Lấy danh sách sự kiện | Quản lý sự kiện | 1 điểm | Cần thiết |
| 6 | Tạo mới sự kiện | Quản lý sự kiện | 1 điểm | Cần thiết |
| 7 | Sửa thông tin sự kiện | Quản lý sự kiện | 1 điểm | Cần thiết |
| 8 | Xóa thông tin sự kiện | Quản lý sự kiện | 1 điểm | Cần thiết |
| 9 | Gửi lời mời kết bạn | Kết nối bạn bè | 1 điểm | Cần thiết |
| 10 | Chấp nhận/từ chối lời mời kết bạn | Kết nối bạn bè | 1 điểm | Cần thiết |
| 11 | Hủy kết bạn | Kết nối bạn bè | 1 điểm | Cần thiết |
| 12 | Hiển thị danh sách bạn bè | Kết nối bạn bè | 1 điểm | Cần thiết |
| 13 | Gửi lời mời tham gia sự kiện | Tham gia sự kiện | 1 điểm | Cần thiết |
| 14 | Chấp nhận lời mời tham gia | Tham gia sự kiện | 1 điểm | Cần thiết |
| 15 | Yêu cầu tham gia sự kiện | Tham gia sự kiện | 1 điểm | Cần thiết |
| 16 | Chấp nhận yêu cầu tham gia sự kiện | Tham gia sự kiện | 1 điểm | Cần thiết |
| 17 | Ghi log hoạt động | Hệ thống & giám sát | 1 điểm | Cần thiết |
| **Tổng** | **17 tính năng** | | **20 điểm** | |


