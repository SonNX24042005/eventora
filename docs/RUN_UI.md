# Chạy Eventora trên Linux và Windows qua WSL 2

Bản hướng dẫn ngày 21/12/2026 dùng Ubuntu 24.04, C11 và GTK 4. Đã kiểm thử trên Linux với GTK 4.14.5, SQLite 3.45.1 và màn hình ảo Xvfb. Các bước Windows dựa trên tài liệu của Microsoft, chưa được chạy trên máy Windows trong lần kiểm thử này.

Cả server và ứng dụng GTK chạy trong cùng môi trường Linux. Trên Windows, WSLg hiển thị cửa sổ GTK trên màn hình Windows. Dự án hiện chưa cung cấp tệp `.exe` chạy trực tiếp trên Windows.

## 1. Chuẩn bị Windows

Nếu đang dùng Linux, chuyển tới bước 2.

Theo [hướng dẫn ứng dụng đồ họa của Microsoft](https://learn.microsoft.com/en-us/windows/wsl/tutorials/gui-apps), dùng Windows 11 hoặc Windows 10 từ build 19044, WSL 2 và trình điều khiển đồ họa phù hợp. Mở PowerShell với quyền quản trị. Nếu chưa cài Ubuntu, xem danh sách và chọn Ubuntu 24.04.

```powershell
wsl --list --online
wsl --install -d Ubuntu-24.04
```

Khởi động lại khi Windows yêu cầu. Mở Ubuntu và tạo tài khoản Linux lần đầu. Nếu đã cài Ubuntu, có thể dùng luôn bản hiện có. Kiểm tra trong PowerShell.

```powershell
wsl --update
wsl --list --verbose
```

Cột `VERSION` cần hiện `2`. Nếu đang là `1`, sao lưu dữ liệu quan trọng trước khi chuyển đổi. Thay `Ubuntu-24.04` bằng đúng tên ở cột `NAME` nếu khác.

```powershell
wsl --set-version Ubuntu-24.04 2
```

Mở Ubuntu từ menu Start hoặc dùng `wsl -d Ubuntu-24.04`. Xem thêm [cách cài đặt và kiểm tra WSL của Microsoft](https://learn.microsoft.com/en-us/windows/wsl/install). Từ đây thực hiện các lệnh trong Ubuntu.

## 2. Cài thư viện và biên dịch

Đặt mã nguồn trong thư mục cá nhân Linux. Mở terminal tại thư mục `eventora` chứa `CMakeLists.txt`. Khi chuyển mã giữa hai máy, dùng thư mục biên dịch mới để CMake tìm lại thư viện của máy hiện tại.

```bash
sudo apt update
sudo apt install build-essential cmake pkg-config libsqlite3-dev libssl-dev libgtk-4-dev python3 xvfb xauth lcov
pkg-config --modversion gtk4
cmake -S . -B build -DEVENTORA_BUILD_UI=ON -DEVENTORA_BUILD_TESTS=ON
cmake --build build --parallel 3
```

CMake dùng `pkg-config` để tìm GTK từ 4.8. Xem [tài liệu biên dịch GTK 4](https://docs.gtk.org/gtk4/compiling.html) và [gói phát triển trên Ubuntu 24.04](https://packages.ubuntu.com/noble/libgtk-4-dev). Nếu thiếu GTK, CMake cảnh báo và vẫn cho biên dịch server cùng CLI. Sau khi cài thư viện, chạy lại cả hai lệnh CMake. Để chủ động bỏ qua giao diện, dùng `-DEVENTORA_BUILD_UI=OFF`.

## 3. Mở server và giao diện

Mở hai terminal trong cùng bản Ubuntu, cùng thư mục `eventora`. Chạy server trước ở terminal thứ nhất.

```bash
./build/eventora_server
```

Giữ terminal này mở. Server lắng nghe trên cổng `8888`, lưu dữ liệu vào `data/eventora.db` và ghi log trong `logs/eventora_server.log`. Dùng tài khoản thử nghiệm trên mạng tin cậy vì giai đoạn 4 còn dùng TCP thuần và server mặc định lắng nghe trên mọi địa chỉ IPv4.

Tại terminal thứ hai, mở cửa sổ GTK.

```bash
./build/eventora_ui
```

Ứng dụng kết nối tới `127.0.0.1:8888` khi bạn đăng nhập hoặc đăng ký. Để dừng server, nhấn `Ctrl+C` trong terminal thứ nhất. Khi mở lại, chạy server từ cùng thư mục để dùng lại tệp dữ liệu.

## 4. Thử nhanh với hai tài khoản

1. Chọn **Tạo tài khoản mới**, đăng ký và đăng nhập bằng tài khoản An. Dùng mật khẩu mẫu dài 8–64 ký tự.
2. Chọn **Tạo sự kiện**. Nhập tên “Học TCP”, địa điểm “Phòng B1”, giữ giờ gợi ý rồi lưu. Thời gian hiển thị theo múi giờ của máy chạy giao diện. Sự kiện phải bắt đầu trong tương lai và kéo dài từ 15 phút đến 30 ngày.
3. Mở thêm một terminal và chạy lại `./build/eventora_ui` để đăng ký tài khoản Bình. Bình thấy sự kiện công khai, mở được chi tiết và không có nút sửa, xóa.
4. An mở sự kiện, chọn **Sự kiện riêng tư** rồi lưu. Bình bấm nút tải lại bên cạnh ô tìm kiếm. Sự kiện biến mất khỏi danh sách nếu Bình chưa được mời hoặc chưa tham gia.
5. An có thể lọc **Tôi tổ chức**, chọn sự kiện, bấm **Xóa sự kiện** rồi **Xác nhận xóa**. Để xem và xóa sự kiện cũ, bật **Cả sự kiện đã kết thúc**.
6. Màn hình **Bạn bè** hiển thị danh sách, tìm theo tên và cập nhật trạng thái trực tuyến. Khi cần tạo quan hệ bạn bè, dùng các lệnh giai đoạn 3 qua `./build/eventora_cli`. Đăng xuất khỏi giao diện trước khi dùng lại cùng tài khoản trong CLI để tránh thay phiên.

Để xem danh sách thành viên qua CLI, đăng nhập, gửi `GET_EVENTS|scope=MINE`, lấy `event_id` của sự kiện rồi gửi `GET_EVENT_MEMBERS|event_id=1` với mã vừa nhận thay cho `1`. Xem mục 4.4 của [đặc tả giao thức](./PROTOCOL_SPEC.md) để thử đủ sáu lệnh. Luồng gửi lời mời tham gia và duyệt yêu cầu thuộc giai đoạn 5.

## 5. Kiểm tra khi gặp lỗi

- **Không có tệp `build/eventora_ui`**. Kiểm tra `pkg-config --modversion gtk4` và chạy lại bước 2. Khi dùng WSL, cài gói thư viện bên trong Ubuntu.
- **Cửa sổ không mở trên Windows**. Kiểm tra `wsl --list --verbose` trong PowerShell. Lưu công việc trong tất cả phiên WSL trước khi chạy `wsl --update` rồi `wsl --shutdown`. Mở lại Ubuntu và chạy lại cả server lẫn giao diện. Có thể thử `GSK_RENDERER=cairo ./build/eventora_ui` nếu lỗi hiển thị liên quan đến tăng tốc đồ họa.
- **Không kết nối được**. Kiểm tra terminal server có báo cổng đang bận hay không. Chạy cả hai chương trình trong cùng bản Ubuntu. Có thể dùng `./build/eventora_cli` và nhập `PING` để kiểm tra phản hồi `200|PONG`.
- **Tài khoản bị đưa về màn hình đăng nhập**. Mỗi tài khoản chỉ có một phiên trực tuyến. Khi mở hai cửa sổ để demo, hãy dùng hai tài khoản khác nhau.

## 6. Chạy kiểm thử

```bash
ctest --test-dir build -R 'unit_events|integration_events|integration_ui' --output-on-failure
```

Cần thấy cả ba bài kiểm thử. `integration_ui` dùng Xvfb và `xauth` để mở cửa sổ GTK trong màn hình ảo. Các bài tích hợp dùng cổng riêng và SQLite tạm, không dùng tài khoản của bạn. Dữ liệu lời mời và yêu cầu chờ duyệt được tạo trực tiếp trong cơ sở dữ liệu thử nghiệm để kiểm tra việc dọn dữ liệu và gửi thông báo.

Để đo độ bao phủ dòng toàn bộ thư viện lõi và giao diện, bật cờ coverage và chạy bộ kiểm thử đầy đủ.

```bash
cmake -S . -B build -DEVENTORA_BUILD_UI=ON -DEVENTORA_BUILD_TESTS=ON -DEVENTORA_ENABLE_COVERAGE=ON
cmake --build build --parallel 3
./scripts/coverage.sh build 90
```

Báo cáo nằm trong `build/coverage_html/index.html`. Ngưỡng đạt là trên 90% số dòng.
