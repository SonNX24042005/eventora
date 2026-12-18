# Bằng chứng kiểm thử Eventora

Ngày 22/12/2026, **22/22 bài unit test đạt, bao phủ 91,02% số dòng**. Khi chạy riêng toàn bộ CTest, 34/34 bài đạt. Ba luồng TCP bắt bằng Wireshark khớp từng byte với lệnh gửi và phản hồi của Netcat.

## Độ bao phủ unit test

`gd06-03` yêu cầu tổng độ bao phủ dòng **lớn hơn 90%**. Mẫu số gồm 34 tệp C trong `src/` và hai tệp tiêu đề có mã thực thi. LCOV tính cả ba tệp `main.c` dù unit test không chạy trực tiếp các hàm khởi động. Mỗi hàng bên dưới ghi số đã chạy trên tổng số, chỉ tính các tệp nằm trực tiếp trong thư mục đó.

| Thư mục | Dòng | Hàm | Nhánh |
| --- | ---: | ---: | ---: |
| `src/cli` | 0/29 | 0/2 | 0/24 |
| `src/client` | 209/242 | 21/21 | 172/256 |
| `src/common` | 65/78 | 8/9 | 48/98 |
| `src/protocol` | 760/827 | 61/61 | 543/700 |
| `src/server` | 30/82 | 2/4 | 36/78 |
| `src/server/log` | 588/642 | 43/43 | 407/510 |
| `src/server/net` | 606/694 | 51/51 | 397/588 |
| `src/server/service` | 780/804 | 73/73 | 886/1.140 |
| `src/server/storage` | 539/562 | 55/55 | 335/480 |
| `src/ui` | 1.301/1.399 | 96/99 | 554/855 |
| **Tổng** | **4.878/5.359** | **410/418** | **3.378/4.729** |
| **Tỷ lệ** | **91,02%** | **98,09%** | **71,43%** |

Hai lượt cuối cho cùng số dòng và hàm. Số nhánh của `src/server/log` ở lượt trước là 408/510, chênh một nhánh so với ảnh dưới. Chưa xác định nguyên nhân chênh lệch. Ngưỡng áp dụng cho tổng số dòng. Các bài chạy CLI thật và kiểm thử tích hợp GTK được kiểm tra riêng.

![Bảng LCOV của 22 bài unit test](./evidence/coverage.png)

### Cách đo

- `scripts/coverage.sh` đặt lại bộ đếm, lấy dữ liệu ban đầu từ `.gcno` để tính cả tệp chưa chạy, dùng [bộ lọc của CTest 3.28](https://cmake.org/cmake/help/v3.28/manual/ctest.1.html#cmdoption-ctest-R) để chỉ chạy `^unit_`, rồi ghép kết quả và giữ mã thuộc `src/`. Phép kiểm tra thất bại nếu thiếu bất kỳ tệp C nào, không có dữ liệu nhánh hoặc tỷ lệ dòng chưa vượt ngưỡng.
- `tests/unit/test_ui.c` dùng cửa sổ GTK trên Xvfb, kiểm tra lệnh gửi qua socket nội bộ và đưa phản hồi mẫu vào hàm nhận. Một đầu TCP giả lập kiểm tra riêng việc đọc phản hồi và đóng kênh. Các ca gồm đăng nhập, hồ sơ, bạn bè, sửa sự kiện, duyệt thành viên, lời mời và thông báo.
- `tests/unit/test_loop.c` thay hàm xử lý nghiệp vụ bằng kết quả cố định để kiểm tra giới hạn kết nối, đổi chủ phiên, dừng server và TLS. `tests/unit/loop_tls.py` tạo chứng chỉ tạm. Bài kiểm tra phía client dùng một đầu OpenSSL giả lập.
- Máy đo chạy Ubuntu 24.04.5, GCC 13.3.0, GTK 4.14.5 và [LCOV 2.0](https://github.com/linux-test-project/lcov/blob/v2.0/man/lcov.1) bản `2.0-4ubuntu2`. Cấu hình Debug bật `--coverage` và `-Werror`. Release cũng đạt 22/22 unit test.

### Chạy lại từ gốc dự án

Chuẩn bị [môi trường GTK](./RUN_UI.md), `lcov`, `xvfb-run`, `xauth`, Python 3 và `openssl`. Sau khi biên dịch, tạo báo cáo trước rồi chạy các kiểm thử còn lại. GitHub Actions cũng dùng thứ tự này.

```bash
cmake -S . -B build/gd06-03 -DCMAKE_BUILD_TYPE=Debug \
  -DEVENTORA_BUILD_TESTS=ON -DEVENTORA_BUILD_UI=ON \
  -DEVENTORA_ENABLE_WERROR=ON -DEVENTORA_ENABLE_COVERAGE=ON
cmake --build build/gd06-03 --parallel 3
cmake --build build/gd06-03 --target coverage
ctest --test-dir build/gd06-03 -E '^unit_' --output-on-failure
```

Mở `build/gd06-03/coverage_html/index.html` để xem từng thư mục, tệp và dòng. Dữ liệu gốc nằm trong `build/gd06-03/coverage.info`. HTML làm tròn đến một chữ số thập phân. Script so sánh với ngưỡng trước khi làm tròn.

## Kiểm thử giao thức bằng Netcat

`gd06-04` dùng server riêng trên `127.0.0.1`, cổng `39069` trong lần chụp. Các lệnh đều dùng TCP thuần và không gửi thông tin đăng nhập. Ảnh là kết quả của [OpenBSD Netcat trên Ubuntu 24.04](https://manpages.ubuntu.com/manpages/noble/man1/nc_openbsd.1.html) bản `1.226-1ubuntu2`.

![Ba lượt gửi lệnh thật qua Netcat](./evidence/netcat.png)

| Thử nghiệm | Kết quả quan sát |
| --- | --- |
| Ba lệnh kết thúc bằng LF | Nhận `PONG`, `401 AUTHENTICATION_REQUIRED` khi xem danh sách với tư cách khách, rồi `BYE`. |
| Ba lệnh gửi qua `nc -C` | Netcat đổi LF thành CRLF. Server trả hai `PONG` rồi `BYE` theo đúng thứ tự. |
| Gửi `PI`, đợi 200 ms, gửi `NG` và phần còn lại | Server đợi đủ dòng rồi trả đúng một `PONG` và một `BYE`. |
| 65.536 byte, thử cả LF và CRLF | Khung được tiếp nhận. `GET_EVENTS` trả `401` do thiếu đăng nhập. Cùng kết nối vẫn nhận `PONG` và `BYE`. |
| 65.537 byte, thử cả LF và CRLF | Server trả `400 FRAME_TOO_LARGE` và đóng kết nối, không xử lý các lệnh phía sau. |

Chạy `python3 -B tests/load/check_netcat.py --build build/gd06-03` để kiểm tra lại [bảy kết quả](./evidence/netcat.txt). Script tự mở server và SQLite tạm. Độ dài tính cả ký tự kết thúc dòng theo [đặc tả giao thức](./PROTOCOL_SPEC.md).

## Kiểm chứng bằng Wireshark

Mở [bản ghi TCP](./evidence/eventora.pcap) bằng Wireshark. [Dumpcap](https://www.wireshark.org/docs/man-pages/dumpcap.html) 4.2.2 ghi 52 gói, 0 gói bị bỏ, giới hạn ở `lo` với bộ lọc `tcp port 39069 and host 127.0.0.1`. Bản ghi gồm ba lượt trong ảnh Netcat. Bốn ca độ dài khung được chạy riêng.

![Wireshark hiển thị dữ liệu của cả ba luồng TCP](./evidence/wireshark.png)

Trong [Wireshark](https://www.wireshark.org/docs/man-pages/wireshark.html) 4.2.2, lọc `tcp.len > 0` để xem 17 gói mang dữ liệu. Cột `Payload` trong ảnh dùng trường `data.text`. Có thể chọn một gói rồi mở `Follow TCP Stream` để xem nội dung ghép lại.

- Luồng 0 có cả ba lệnh trong gói 4. Các gói 6, 8 và 10 trả lời theo thứ tự.
- Luồng 1 có các cặp byte `0d 0a` trong gói 20, 24 và 28. Đây là dấu kết dòng CRLF.
- Luồng 2 có `PI` ở gói 42, `NG\nQUIT\n` ở gói 44, `PONG` ở gói 46 và `BYE` ở gói 48. TCP có thể chia dữ liệu khác đi trong lần chạy sau.

Có thể đối chiếu trực tiếp với [TShark](https://www.wireshark.org/docs/man-pages/tshark.html) 4.2.2 từ gốc dự án.

```bash
tshark -n -r docs/evidence/eventora.pcap -Y 'tcp.len > 0' \
  -o data.show_as_text:TRUE -T fields -e frame.number -e tcp.stream -e data.text
```

## Biểu đồ chịu tải

Biểu đồ dùng [dữ liệu CSV đã đo ở gd06-01](./load-results.csv). Lệnh `python3 scripts/load_chart.py` tạo lại SVG. Hai lượt tải hỗn hợp khác nhau cả số phiên lẫn khoảng cách giữa các lệnh. Xem [cấu hình và kết quả chi tiết](./LOAD_RESULTS.md) trước khi so sánh.

![Thông lượng, độ trễ đăng nhập, tải hỗn hợp và truyền dòng](./evidence/load.svg)
