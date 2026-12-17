# Đo khả năng chịu tải của Eventora

`gd06-01` đo thời gian từ khi client gửi lệnh tới khi nhận đủ phản hồi. [Kết quả đo trên máy phát triển](./LOAD_RESULTS.md) đi kèm [dữ liệu CSV](./load-results.csv). Các ngưỡng lấy từ mục 6 của [đặc tả tính năng](./FEATURE_SPEC.md).

## Chạy thử

Chạy từ gốc dự án trên Linux. Cần CMake, trình biên dịch C11, thư viện phát triển SQLite và OpenSSL, cùng Python 3. Xem [các gói trên Ubuntu](./RUN_UI.md). Không cần mở GTK hoặc khởi động server trước.

```bash
cmake -S . -B build/load-release -DCMAKE_BUILD_TYPE=Release \
  -DEVENTORA_ENABLE_COVERAGE=OFF -DEVENTORA_BUILD_UI=OFF
cmake --build build/load-release --parallel 3 --target load_tester eventora_server
python3 -B tests/load/run.py --build build/load-release --smoke
```

Lượt ngắn dùng 4 client chính, giúp phát hiện lỗi giao thức và lỗi thiết lập môi trường. Mỗi kết nối cần một descriptor. Nếu giới hạn mềm thấp, chương trình [nâng giới hạn tệp mở trong tiến trình chạy thử](https://docs.python.org/3.12/library/resource.html#resource.setrlimit) trong phạm vi giới hạn cứng. Để chạy đủ bốn kịch bản, giới hạn cứng cần từ 2.016 trở lên. Máy thử dùng giới hạn mềm 4.096.

```bash
python3 -B tests/load/run.py --build build/load-release --output build/load.csv
```

Tệp CSV phải là tệp mới. Bỏ `--output` để chỉ in ra terminal. Dùng `--scenario` để chạy riêng một kịch bản, ví dụ tăng số phiên hoặc thay đổi nhịp gửi.

```bash
python3 -B tests/load/run.py --build build/load-release --scenario A --hold 10
python3 -B tests/load/run.py --build build/load-release --scenario B --clients 100
python3 -B tests/load/run.py --build build/load-release --scenario C --clients 1000 --seconds 60 --interval-ms 1000
python3 -B tests/load/run.py --build build/load-release --scenario D --clients 100 --seconds 60 --interval-ms 500
```

`tests/load/run.py` tự mở một tiến trình `eventora_server` cho từng lượt trên `127.0.0.1` với cổng riêng, dùng TCP thuần. SQLite và log nằm trong thư mục tạm. Khi kết thúc, chương trình dừng server và dọn dữ liệu. Không trỏ tới server đang có người dùng. Mỗi tài khoản thử có tên riêng. Để giảm thời gian chuẩn bị, các tài khoản giả dùng chung bản ghi mật khẩu của một lần `REGISTER` trong cơ sở dữ liệu tạm. Server vẫn kiểm tra mật khẩu thật sự bằng số vòng PBKDF2 mặc định ở từng lần `LOGIN`.

## Công cụ gửi những gì?

| Lượt | Tải mặc định | Điều kiện kiểm tra |
| --- | --- | --- |
| A | Lần lượt 100, 500, 1.000 và 2.000 kết nối. Mỗi mức giữ 5 giây, mỗi kết nối gửi một `PING` mỗi giây. | Mỗi lệnh nhận đúng `200\|PONG`. Số descriptor mở của server trở về mức ban đầu sau khi đóng kết nối. |
| B | 100 kết nối gửi `LOGIN` cùng lúc. Một phiên đã đăng nhập gửi `PING` và `GET_EVENT_DETAIL` trong thời gian đó. | Đếm riêng `503 SERVER_BUSY` khi đăng nhập. Hai lệnh nhanh phải có `p95 < 50 ms`. |
| C | 100 phiên đăng nhập trước, luân phiên 7 lệnh trong 60 giây. Các phiên bắt đầu lệch nhau, mỗi phiên gửi một thao tác sau mỗi 500 ms. | Tỷ lệ lỗi ngoài dự kiến dưới 0,1% tổng số yêu cầu của nhóm 7 lệnh và `p95 < 50 ms` cho từng lệnh. |
| D | Chạy như C và thêm hai phiên kiểm tra truyền dòng trong cùng khoảng thời gian. | Các lệnh thử truyền dòng phải nhận đủ phản hồi, đúng thứ tự và đúng nội dung được kiểm tra. |

Bảy lệnh ở C gồm `PING`, `GET_EVENTS`, `GET_EVENT_DETAIL`, `CREATE_EVENT`, `UPDATE_EVENT`, `SEND_FRIEND_REQUEST` và `INVITE_TO_EVENT`. Mỗi phiên có sự kiện riêng, một người bạn để mời và các tài khoản khác nhau để gửi yêu cầu kết bạn. Các tài khoản nhận lời mời ở trạng thái ngoại tuyến. Đây là tải có nhịp gửi định trước. Nếu phản hồi chưa về, phiên chờ xong mới gửi tiếp. Thông lượng đạt được không phải công suất tối đa của server.

Ở D, `SPLIT` gửi một lệnh xem chi tiết thành các mảnh 2–5 byte cách nhau 1 ms. `BATCH20` gửi một lần 10 cặp `PING` và `GET_EVENT_DETAIL` xen kẽ. Công cụ đo riêng từng phản hồi từ cùng thời điểm gửi nhóm lệnh. Hai phiên gửi `QUIT` cuối lượt để phát hiện phản hồi dư.

## Đọc kết quả

- `ok_per_sec` là số phản hồi thành công chia cho thời gian đo. `ok`, `busy` và `errors` lần lượt đếm thành công, đăng nhập bị báo bận và lỗi ngoài dự kiến.
- `p50_ms`, `p95_ms` và `p99_ms` lấy mẫu thành công của từng loại lệnh, xếp tăng dần rồi chọn vị trí `ceil(p × N / 100)`, tính từ 1. Đồng hồ bắt đầu trước khi gửi. Với `GET_EVENTS`, phép đo chỉ kết thúc sau đủ `count` dòng `ITEM`. Thông báo đẩy không được tính là trả lời cho lệnh.
- `clients` là số phiên chính. `connections` tính thêm các phiên đo phụ. `fd_before` và `fd_after` là số descriptor ở hai thời điểm, chỉ giúp phát hiện chênh lệch. `gd06-02` [kiểm tra tài nguyên bằng Valgrind](./RESOURCE_CHECK.md) trong lượt riêng.
- Chương trình trả mã 0 khi các điều kiện kiểm tra đạt. Khi có lỗi hoặc thiếu mẫu cần thiết, chương trình trả mã khác 0. `--smoke` bỏ qua ngưỡng độ trễ. Không dùng kết quả lượt ngắn để kết luận về hiệu năng.

`tests/load/load_tester.c` dùng luồng POSIX, bộ đệm và bộ giải mã giao thức chung của Eventora. `tests/load/metrics.c` ghi thời gian và tính các phân vị. Tham khảo [đồng hồ đơn điệu trên Linux](https://man7.org/linux/man-pages/man3/clock_gettime.3.html), [đồng bộ luồng POSIX](https://man7.org/linux/man-pages/man3/pthread_barrier_wait.3p.html) và [thư mục tạm của Python 3.12](https://docs.python.org/3.12/library/tempfile.html), đối chiếu ngày 22/12/2026.
