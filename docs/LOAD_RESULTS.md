# Kết quả kiểm thử chịu tải của Eventora

Xem [biểu đồ so sánh bốn kịch bản](./evidence/load.svg) và [cách tạo lại từ CSV](./TEST_EVIDENCE.md#biểu-đồ-chịu-tải).

Đo ngày 22/12/2026 trên Ubuntu 24.04.5, Intel Core i5-12450HX với 12 CPU logic và khoảng 15 GiB RAM. Server và công cụ chạy cùng máy qua TCP thuần trên `127.0.0.1`. Bản Release dùng GCC 13.3.0, SQLite 3.45.1, OpenSSL 3.0.13, 8 luồng xử lý thường, 4 luồng xác thực, tắt coverage. Mỗi lượt dùng server, cổng và SQLite riêng. Xem [hướng dẫn chạy](./LOAD_TEST.md) và [dữ liệu theo từng lệnh](./load-results.csv).

## A. Giữ kết nối

Mỗi mức chạy 5 giây, mỗi kết nối gửi một `PING` mỗi giây. Tất cả 18.000 lệnh nhận đúng `200|PONG`.

| Kết nối | Phản hồi đúng | Yêu cầu/giây | p50 (ms) | p95 (ms) | p99 (ms) |
| ---: | ---: | ---: | ---: | ---: | ---: |
| 100 | 500 | 100,00 | 0,168 | 5,984 | 10,611 |
| 500 | 2.500 | 499,99 | 0,366 | 0,882 | 7,689 |
| 1.000 | 5.000 | 999,99 | 0,553 | 1,585 | 5,658 |
| 2.000 | 10.000 | 1.999,98 | 0,590 | 1,750 | 3,193 |

Số descriptor của server trước và sau mỗi mức đều là 33. Kết quả này xác nhận khả năng giữ kết nối trong thời gian đo. Xem [kết quả Valgrind khi tắt server](./RESOURCE_CHECK.md) ở `gd06-02`.

## B. Đăng nhập đồng thời

100 tài khoản cùng đăng nhập với 600.000 vòng PBKDF2. Cả 100 thành công trong 3,750 giây, trung bình **26,66 lượt đăng nhập/giây**. Không ghi nhận `503 SERVER_BUSY` hay lỗi khác.

| Lệnh | Mẫu thành công | p50 (ms) | p95 (ms) | p99 (ms) |
| --- | ---: | ---: | ---: | ---: |
| `LOGIN` | 100 | 1.867,032 | 3.519,447 | 3.687,373 |
| `PING` | 75 | 0,149 | 0,235 | 2,515 |
| `GET_EVENT_DETAIL` | 75 | 0,291 | 0,368 | 0,462 |

Người đăng nhập trong đợt này có thể chờ vài giây. Trong cùng thời gian, cả hai lệnh nhanh của phiên đã đăng nhập giữ `p95` dưới 1 ms. Mục tiêu 50 ms áp dụng cho các lệnh nhanh.

## C. Tải hỗn hợp

Ở cấu hình mặc định, 100 phiên gửi một lệnh mỗi 500 ms trong 60 giây, hoàn tất **12.000/12.000 yêu cầu**, tương đương 200 yêu cầu/giây. Cả bảy lệnh đều đạt `p95 < 50 ms` và tỷ lệ lỗi ngoài dự kiến là 0%.

Ở lượt bổ sung, 1.000 phiên gửi một lệnh mỗi giây trong 60 giây. Cả **60.000/60.000 yêu cầu** thành công, tương đương **999,89 yêu cầu/giây**. Giá trị `p95` cao nhất là 8,278 ms ở lệnh lấy danh sách, dưới ngưỡng 50 ms. Hai lượt khác nhau cả số phiên lẫn nhịp gửi mỗi phiên.

| Lệnh | p95 với 100 phiên (ms) | p50 với 1.000 phiên (ms) | p95 với 1.000 phiên (ms) | p99 với 1.000 phiên (ms) |
| --- | ---: | ---: | ---: | ---: |
| `PING` | 0,203 | 0,432 | 0,876 | 1,202 |
| `GET_EVENTS` | 1,825 | 4,728 | 8,278 | 10,593 |
| `GET_EVENT_DETAIL` | 0,505 | 0,625 | 0,952 | 1,443 |
| `CREATE_EVENT` | 0,815 | 0,787 | 1,998 | 3,378 |
| `UPDATE_EVENT` | 0,823 | 0,802 | 2,000 | 3,914 |
| `SEND_FRIEND_REQUEST` | 0,526 | 0,638 | 1,920 | 4,053 |
| `INVITE_TO_EVENT` | 0,889 | 0,824 | 2,494 | 3,643 |

## D. Kiểm tra truyền dòng trong lúc server đang bận

Trong 60 giây, 100 phiên chính hoàn tất 12.000/12.000 lệnh hỗn hợp. Giá trị `p95` cao nhất của nhóm là 1,968 ms cho `GET_EVENTS`. Hai phiên phụ nhận đúng **2.520/2.520 phản hồi**.

| Cách gửi | Phản hồi đúng | p50 (ms) | p95 (ms) | p99 (ms) |
| --- | ---: | ---: | ---: | ---: |
| Chia lệnh xem chi tiết thành các mảnh 2–5 byte | 120 | 8,861 | 9,309 | 9,663 |
| Gộp 20 lệnh, lặp 120 lần | 2.400 | 1,334 | 2,751 | 3,821 |

Độ trễ của lệnh bị chia nhỏ bao gồm cả thời gian công cụ chủ động nghỉ 1 ms giữa các mảnh. Tổng thông lượng của D, tính cả hai phiên phụ, là khoảng 242 yêu cầu/giây.

## Phạm vi của kết quả

Đây là số đo từng lượt trên một máy, có giới hạn nhịp gửi. Độ trễ tính từ khi bắt đầu gửi đến khi đọc đủ phản hồi thành công. Các lượt C và D không tính thời gian đăng nhập chuẩn bị. Số liệu không xác định thông lượng tối đa, độ trễ trên mạng bên ngoài, hiệu năng TLS hay thời gian GTK hiển thị giao diện.
