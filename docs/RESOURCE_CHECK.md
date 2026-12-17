# Kiểm tra bộ nhớ và file descriptor

`gd06-02` kiểm tra xem Eventora có giải phóng bộ nhớ và đóng tệp, socket khi thoát hay không. Mỗi tệp hay socket đang mở được hệ điều hành cấp một số gọi là *file descriptor* (FD). Khi chương trình kết thúc, phép kiểm tra chỉ chấp nhận ba FD chuẩn dành cho đầu vào, đầu ra và lỗi.

## Kết quả ngày 22/12/2026

Máy thử chạy Ubuntu 24.04.5, GCC 13.3.0, CMake 3.28.3, SQLite 3.45.1, OpenSSL 3.0.13, GTK 4.14.5 và Valgrind 3.22.0. Valgrind được giải nén cục bộ từ [gói của Ubuntu 24.04](https://packages.ubuntu.com/noble/valgrind).

| Chương trình dưới Memcheck | Cách kết thúc | Lỗi | Heap còn cấp phát | FD ngoài ba FD chuẩn |
| --- | --- | ---: | ---: | ---: |
| Server TCP | `SIGTERM` | 0 | 0 byte | 0 |
| CLI TCP | `QUIT` | 0 | 0 byte | 0 |
| Server TLS | `SIGINT` | 0 | 0 byte | 0 |
| CLI TLS | `QUIT` | 0 | 0 byte | 0 |
| 18 chương trình unit test C | Kết thúc kiểm thử | 0 | 0 byte | 0 |
| `integration_server_io` | Tiến trình cha và con đều thoát | 0 | 0 byte | 0 |

Cả Debug và Release đều biên dịch sạch, gồm cả GTK. Đã kiểm tra đủ `-Wall -Wextra -Wpedantic -Werror` trong 57 lệnh biên dịch của mỗi cấu hình. CTest đạt 31/31 bài. GTK được kiểm thử qua CTest, ngoài phạm vi đo Memcheck ở bảng trên.

**Lỗi đã sửa.** CTest ban đầu vẫn đạt nhưng Memcheck báo `strlen` đọc dữ liệu chưa khởi tạo trong `test_logger_sanitization_utf8_and_truncation`. Mảng `huge_ctrl` trong `tests/unit/test_logger.c` được ghi theo từng nhóm ba ký tự. Hai byte giữa nhóm cuối và ký tự kết thúc chưa được gán giá trị. Bài kiểm thử giờ đặt `'\0'` ngay sau nhóm cuối. Chạy lại `unit_logger` cho kết quả 0 lỗi. Không cần sửa mã logger của server.

## Chạy lại

Từ gốc dự án trên Linux, chuẩn bị [các phụ thuộc biên dịch và GTK](./RUN_UI.md), Python 3, `openssl` và `valgrind` trong `PATH`. Bật kiểm thử khi cấu hình CMake. Chạy các lệnh sau trong Bash với các thư mục build riêng.

```bash
(
  set -e
  for mode in Debug Release; do
    cmake -S . -B "build/$mode" -DCMAKE_BUILD_TYPE="$mode" \
      -DEVENTORA_BUILD_TESTS=ON -DEVENTORA_BUILD_UI=ON \
      -DEVENTORA_ENABLE_WERROR=ON -DEVENTORA_ENABLE_COVERAGE=OFF
    cmake --build "build/$mode" --parallel 3
  done
  ctest --test-dir build/Debug --output-on-failure
  cmake --build build/Debug --target check_resources
)
```

Target `check_resources` chạy độc lập với CTest. Nhật ký nằm trong `memcheck/` của thư mục build được chọn. Ví dụ trên tạo `build/Debug/memcheck/`. Lượt kiểm tra trên máy phát triển lưu tại `build/memcheck/`. Các tệp `server-tcp.log`, `cli-tcp.log`, `server-tls.log` và `cli-tls.log` ghi kết quả từng chương trình. Thư mục `unit/` chứa log kiểm thử C.

## Kịch bản và điều kiện đạt

`tests/load/check_resources.py` dùng cổng tự chọn trên `127.0.0.1`, SQLite tạm và chứng chỉ tạm cho TLS. Mỗi lượt chuẩn bị dữ liệu trước khi chạy server và CLI dưới Memcheck.

1. CLI đăng nhập, lấy danh sách sự kiện, đổi địa điểm, mời bạn, đăng xuất và thoát.
2. Tám kết nối đồng thời, trong đó một phiên đã đăng nhập, gửi mỗi phiên 40 lệnh `PING`. Chương trình kiểm tra đủ 320 phản hồi `PONG`.
3. Một kết nối khác bỏ dở dòng lệnh TCP hoặc gửi sai bắt tay TLS. Phiên đã đăng nhập phải nhận thêm một `PONG`. Lượt TLS còn giữ một kết nối chưa bắt tay.
4. Khi server nhận tín hiệu dừng, cả tám phiên phải nhận `199|PUSH_SESSION_TERMINATED|reason=SERVER_SHUTDOWN` rồi đọc đến cuối luồng. Kết nối chưa bắt tay cũng phải đóng.

Memcheck dùng `--leak-check=full --show-leak-kinds=all --errors-for-leak-kinds=all --track-fds=yes --error-exitcode=97`. Chương trình đọc cả log vì chỉ kiểm tra mã thoát có thể bỏ sót FD còn mở. Mỗi tiến trình phải có đủ ba dòng tổng kết sau, bỏ qua tiền tố PID và phần thống kê lỗi bị bỏ qua.

```text
FILE DESCRIPTORS: 3 open (3 std) at exit.
in use at exit: 0 bytes in 0 blocks
ERROR SUMMARY: 0 errors from 0 contexts
```

Kết quả chỉ áp dụng cho những luồng đã chạy. Valgrind làm chậm chương trình nên [đo hiệu năng](./LOAD_TEST.md) được thực hiện riêng theo [đặc tả tính năng](./FEATURE_SPEC.md). Xem thêm [tùy chọn Valgrind 3.22 trên Ubuntu 24.04](https://manpages.ubuntu.com/manpages/noble/man1/valgrind.1.html), [hướng dẫn Memcheck](https://valgrind.org/docs/manual/mc-manual.html) và [các cờ cảnh báo của GCC 13.3](https://gcc.gnu.org/onlinedocs/gcc-13.3.0/gcc/Warning-Options.html).
