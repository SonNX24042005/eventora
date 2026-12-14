# Chạy Eventora trên Linux và Windows qua WSL 2

Bản hướng dẫn ngày 22/12/2026 dùng Ubuntu 24.04, C11 và GTK 4. Đã kiểm thử trên Linux với GTK 4.14.5, SQLite 3.45.1 và màn hình ảo Xvfb. Các bước Windows dựa trên tài liệu của Microsoft, chưa được chạy trên máy Windows trong lần kiểm thử này.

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
sudo apt install build-essential cmake pkg-config libsqlite3-dev libssl-dev openssl libgtk-4-dev python3 xvfb xauth lcov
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

Giữ terminal này mở. Server lắng nghe trên cổng `8888`, lưu dữ liệu vào `data/eventora.db` và ghi log trong `logs/eventora_server.log`. Lệnh mặc định dùng TCP thuần trên mọi địa chỉ IPv4. Chỉ dùng tài khoản thử nghiệm trên mạng tin cậy với chế độ này. Để giới hạn kết nối trong máy, thêm `--bind 127.0.0.1`.

Tại terminal thứ hai, mở cửa sổ GTK.

```bash
./build/eventora_ui
```

Ứng dụng kết nối tới `127.0.0.1:8888` khi bạn đăng nhập hoặc đăng ký. Để dừng server, nhấn `Ctrl+C` trong terminal thứ nhất. Khi mở lại, chạy server từ cùng thư mục để dùng lại tệp dữ liệu.

### Bật TLS cho server, CLI và GTK

Từ `gd05-06`, mỗi lần chạy server chọn một chế độ cho cả cổng. Bật `--tls` ở server và ở tất cả cửa sổ kết nối đến cổng đó. GTK dùng chung lõi mạng với CLI nên bạn có thể chỉ mở GTK.

Ở terminal thứ nhất, từ thư mục gốc dự án, tạo chứng chỉ tự ký có hạn một ngày để thử trên máy. Ví dụ dùng [`openssl req` của OpenSSL 3.0](https://docs.openssl.org/3.0/man1/openssl-req/), đã chạy với phiên bản 3.0.13. Thư mục tạm giữ riêng khóa, chứng chỉ, dữ liệu và log của lần thử.

```bash
umask 077
demo=$(mktemp -d)
printf 'Thư mục thử nghiệm: %s\n' "$demo"
openssl req -x509 -newkey ec -pkeyopt ec_paramgen_curve:P-256 -noenc -days 1 \
  -subj "/CN=localhost" -addext "subjectAltName=DNS:localhost,IP:127.0.0.1" \
  -addext "extendedKeyUsage=serverAuth" \
  -keyout "$demo/server.key" -out "$demo/server.pem"
bin="$PWD/build"
(cd "$demo" && "$bin/eventora_server" --bind 127.0.0.1 --port 9443 \
  --tls --cert server.pem --key server.key)
```

Đợi dòng `Server đang lắng nghe TLS tại 127.0.0.1:9443`. Ở terminal thứ hai, cũng từ thư mục gốc, thay nội dung giữa hai dấu nháy đơn bằng đường dẫn thư mục vừa in. Kiểm tra CLI trước nếu muốn thấy phản hồi `200|PONG` và `200|BYE`, sau đó mở giao diện.

```bash
demo='<thư mục vừa in>'
printf 'PING\nQUIT\n' | ./build/eventora_cli --host 127.0.0.1 --port 9443 --tls --ca "$demo/server.pem"
./build/eventora_ui --host localhost --port 9443 --tls --ca "$demo/server.pem"
```

Tên cửa sổ `Eventora · TLS` cho biết bạn đã chọn chế độ TLS. Khi bấm đăng ký hoặc đăng nhập, client kiểm tra chứng chỉ và đối chiếu `--host` trước khi gửi lệnh. Nếu thất bại, ứng dụng báo lỗi và dừng kết nối. Muốn mở thêm cửa sổ, lặp lại lệnh GTK với cùng tệp `--ca`. Dừng server bằng `Ctrl+C` rồi xóa thư mục thử nghiệm khi không cần dữ liệu nữa.

- `--cert` trỏ tới tệp PEM chứa chứng chỉ server và các chứng chỉ trung gian nếu có. `--key` trỏ tới khóa riêng PEM tương ứng, không đặt mật khẩu. Chỉ cho tài khoản chạy server đọc khóa. Không gửi khóa cho client hay lưu khóa vào Git.
- Với chứng chỉ tự ký ở ví dụ trên, `--ca` trỏ tới bản sao đáng tin cậy của `server.pem`. Với chứng chỉ do CA riêng cấp, dùng tệp PEM của CA đó. Bỏ `--ca` nếu CA đã được [OpenSSL tin cậy theo cấu hình mặc định](https://docs.openssl.org/3.0/man3/SSL_CTX_load_verify_locations/).
- Chứng chỉ ví dụ chỉ khớp với `localhost` và `127.0.0.1`. Khi kết nối qua mạng, cấu hình `--bind` trên server và dùng chứng chỉ có tên DNS hoặc địa chỉ IP khớp với `--host` của client. Server hiện lắng nghe trên IPv4.

## 4. Thử giao diện bằng nhiều tài khoản

Mở hai cửa sổ bằng cách chạy lệnh GTK ở mục 3 hai lần với cùng cấu hình kết nối. Mỗi cửa sổ kết nối độc lập với cùng server. Đăng nhập bằng hai tài khoản khác nhau vì đăng nhập lại cùng tài khoản sẽ kết thúc phiên cũ.

### Hồ sơ và bạn bè

1. Tạo tài khoản An và Bình, mỗi người có một tên đăng nhập riêng. Dùng mật khẩu thử nghiệm dài 8–64 ký tự. Email có thể bỏ trống.
2. An mở **Hồ sơ**, sửa họ tên, email hoặc giới thiệu rồi chọn **Lưu hồ sơ**. Để đổi mật khẩu, điền mật khẩu hiện tại và nhập mật khẩu mới hai lần.
3. An mở **Bạn bè** → **Thêm bạn**, nhập đúng tên đăng nhập của Bình rồi chọn **Tìm tài khoản**. Thêm lời nhắn nếu muốn và bấm **Gửi lời mời kết bạn**.
4. Bình mở **Thông báo** rồi bấm vào lời mời hoặc vào **Bạn bè** và chọn **Lời mời đến**. Bấm **Chấp nhận**. An có thể kiểm tra **Tất cả bạn bè**, **Đang trực tuyến** hoặc **Lời mời đã gửi**.
5. Để thử hủy kết bạn sau khi thử xong các bước mời sự kiện, mở **Hồ sơ** của người bạn, bấm **Hủy kết bạn** rồi xác nhận. Các lời mời tham gia sự kiện còn chờ giữa hai người sẽ bị thu hồi.

### Tổ chức, mời bạn và duyệt tham gia

1. An mở **Sự kiện** → **Tạo sự kiện**, nhập tên “Học TCP”, địa điểm “Phòng B1” và lưu. Sự kiện phải bắt đầu trong tương lai, kéo dài từ 15 phút đến 30 ngày. Giờ hiển thị theo múi giờ của máy chạy giao diện.
2. An mở lại sự kiện, chọn **Mời bạn bè**, tìm Bình và bấm **Mời**. Danh sách **Đã mời** cho biết những ai chưa trả lời. Lời mời không giữ chỗ.
3. Bình mở **Thông báo** hoặc lọc sự kiện **Được mời**, mở sự kiện và chọn **Chấp nhận lời mời**. Vì An là chủ sự kiện nên Bình được tham gia ngay nếu còn chỗ. An bấm **Thành viên** để kiểm tra.
4. Tạo sự kiện công khai thứ hai. Lần này Bình tự mở sự kiện, nhập lời nhắn rồi chọn **Xin tham gia**. An mở sự kiện → **Chờ duyệt** → **Duyệt** hoặc **Từ chối**. Bình nhận kết quả nếu đang trực tuyến. Trong lúc chờ, Bình có thể lọc sự kiện **Chờ duyệt**.
5. Để thử lời giới thiệu, mở cửa sổ thứ ba cho Chi và kết bạn với Bình. Trong sự kiện công khai đầu tiên, Bình chọn **Giới thiệu bạn**, tìm Chi rồi bấm **Giới thiệu**. Sau khi Chi đồng ý, An vẫn cần duyệt yêu cầu.
6. An có thể lọc **Tôi tổ chức**, sửa sự kiện rồi lưu hoặc chọn **Xóa sự kiện** → **Xác nhận xóa**. Dùng biểu tượng lịch để lọc theo giờ bắt đầu, bật **Cả sự kiện đã kết thúc** để xem sự kiện cũ.

### Thông báo

Khi có hoạt động mới, ứng dụng hiện thông báo ngắn ở đầu cửa sổ. Mục **Thông báo** lưu tối đa 50 mục gần nhất trong bộ nhớ của phiên. Bấm vào một mục để xem sự kiện hoặc danh sách liên quan. Khi đăng xuất, ứng dụng xóa lịch sử của phiên. Khi đăng nhập lại, server trả về số lời mời kết bạn, lời mời sự kiện và yêu cầu chờ duyệt hiện có. Mỗi nhóm có việc đang chờ được hiển thị thành một mục riêng.

### Thử mời bạn và duyệt yêu cầu qua CLI

Để đối chiếu với các nút trên GTK, có thể dùng ba terminal chạy `./build/eventora_cli`, mỗi terminal đăng nhập một tài khoản khác nhau. Nếu tài khoản đang mở trên GTK, đăng nhập lại qua CLI sẽ kết thúc phiên GTK của tài khoản đó.

Giả sử An tổ chức một sự kiện công khai còn ít nhất hai chỗ. An và Bình đã kết bạn, Chi chưa được mời. An gửi `GET_EVENTS|scope=MINE` để lấy mã sự kiện. Trong các lệnh sau, thay `1`, `binh_tran` và `chi_le` bằng mã sự kiện và tên tài khoản thực tế.

1. An gửi `INVITE_TO_EVENT|event_id=1|username=binh_tran`. Bình nhận `110` với `pre_approved=1`.
2. Bình gửi `RESPOND_EVENT_INVITATION|event_id=1|action=ACCEPT`. Bình nhận `status=ACCEPTED` và An nhận `113`.
3. Chi gửi `REQUEST_JOIN_EVENT|event_id=1|message=Cho mình tham gia với`. Chi nhận `status=REQUEST_PENDING` và An nhận `111`.
4. An gửi `GET_EVENT_MEMBERS|event_id=1|status=REQUEST_PENDING` để xem danh sách chờ, rồi gửi `DECIDE_JOIN_REQUEST|event_id=1|username=chi_le|action=ACCEPT`. Chi nhận `112` với `result=ACCEPTED`.
5. An gửi `GET_EVENT_MEMBERS|event_id=1` để kiểm tra danh sách. Bình và Chi có thể kiểm tra bằng `GET_EVENTS|scope=JOINED`.

Thử lại với sự kiện khác và thay `ACCEPT` bằng `REJECT` ở bước 2 hoặc 4. Người được mời từ chối thì có thể tự xin lại. Nếu chủ sự kiện đã từ chối yêu cầu, chỉ chủ sự kiện mới có thể mời lại. Xem mục 4.6 của [đặc tả giao thức](./PROTOCOL_SPEC.md) để thử trường hợp thành viên giới thiệu bạn cho chủ sự kiện.

## 5. Kiểm tra khi gặp lỗi

- **Không có tệp `build/eventora_ui`**. Kiểm tra `pkg-config --modversion gtk4` và chạy lại bước 2. Khi dùng WSL, cài gói thư viện bên trong Ubuntu.
- **Cửa sổ không mở trên Windows**. Kiểm tra `wsl --list --verbose` trong PowerShell. Lưu công việc trong tất cả phiên WSL trước khi chạy `wsl --update` rồi `wsl --shutdown`. Mở lại Ubuntu và chạy lại cả server lẫn giao diện. Có thể thử `GSK_RENDERER=cairo ./build/eventora_ui` nếu lỗi hiển thị liên quan đến tăng tốc đồ họa.
- **Không kết nối được**. Kiểm tra terminal server có báo cổng đang bận hay không. Chạy cả hai chương trình trong cùng bản Ubuntu. Có thể dùng `./build/eventora_cli` và nhập `PING` để kiểm tra phản hồi `200|PONG`.
- **Tài khoản bị đưa về màn hình đăng nhập**. Mỗi tài khoản chỉ có một phiên trực tuyến. Khi mở hai cửa sổ để demo, hãy dùng hai tài khoản khác nhau.

## 6. Chạy kiểm thử

Để kiểm tra TLS, chạy lệnh sau. `integration_tls` dùng server và CLI thật. `integration_tls_ui` kiểm tra lỗi chứng chỉ và kịch bản ba cửa sổ GTK bằng Xvfb. Các bài này tạo chứng chỉ, cơ sở dữ liệu và cổng thử nghiệm riêng. Bạn không cần mở server trước.

```bash
ctest --test-dir build -R integration_tls --output-on-failure
```

Để kiểm tra thêm các chức năng sự kiện và giao diện với cấu hình TCP mặc định, chạy nhóm sau.

```bash
ctest --test-dir build -R 'unit_events|integration_events|integration_ui|unit_participation|integration_participation' --output-on-failure
```

Cần thấy cả năm bài kiểm thử. `integration_ui` dùng Xvfb và `xauth` để mở cửa sổ GTK trong màn hình ảo. Kịch bản ba cửa sổ kiểm tra cập nhật hồ sơ, đổi mật khẩu, kết bạn, mời, giới thiệu, phản hồi, duyệt và từ chối, giữ nội dung chưa lưu, thông báo trực tuyến và đăng nhập lại. Các bài tích hợp dùng cổng riêng và SQLite tạm, không dùng tài khoản của bạn. `integration_participation` kiểm tra bảng chuyển trạng thái, khôi phục danh sách sau khi đăng nhập lại và hai tài khoản cùng tranh chỗ cuối.

Để đo độ bao phủ dòng toàn bộ thư viện lõi và giao diện, bật cờ coverage và chạy bộ kiểm thử đầy đủ.

```bash
cmake -S . -B build -DEVENTORA_BUILD_UI=ON -DEVENTORA_BUILD_TESTS=ON -DEVENTORA_ENABLE_COVERAGE=ON
cmake --build build --parallel 3
./scripts/coverage.sh build 90
```

Báo cáo nằm trong `build/coverage_html/index.html`. Ngưỡng đạt là trên 90% số dòng.

### Đo riêng unit test tham gia sự kiện ở `gd05-07`

`tests/unit/test_participation.c` kiểm tra cả bốn lệnh mời, phản hồi lời mời, xin tham gia và duyệt yêu cầu. Ví dụ, khi Chi đồng ý lời giới thiệu của Bình, bài kiểm thử kiểm tra An nhận yêu cầu duyệt `111`, Bình nhận phản hồi `113` và Chi vẫn ở trạng thái `REQUEST_PENDING`. Các ca khác kiểm tra lời mời trùng, chỗ cuối, hai sự kiện của cùng người dùng và việc hoàn tác khi ghi SQLite thất bại.

Sau khi biên dịch với `EVENTORA_ENABLE_COVERAGE=ON` như trên, dùng các lệnh sau để đo riêng `src/server/service/participation.c`. Lệnh đầu đặt lại bộ đếm của lần chạy trước. Báo cáo HTML toàn dự án đã tạo ở trên vẫn được giữ nguyên.

```bash
lcov --zerocounters --directory build
ctest --test-dir build -R '^unit_participation$' --no-tests=error -V
lcov --capture --directory build --include '*/src/server/service/participation.c' \
  --branch-coverage --output-file build/coverage_participation.info
genhtml --branch-coverage build/coverage_participation.info \
  --output-directory build/coverage_participation_html
```

Mở `build/coverage_participation_html/index.html` và đối chiếu cột độ bao phủ dòng với ngưỡng trên 90%. Độ bao phủ nhánh được báo cáo riêng. Các lệnh dùng [CTest 3.28](https://cmake.org/cmake/help/v3.28/manual/ctest.1.html), [LCOV 2.0](https://manpages.ubuntu.com/manpages/noble/man1/lcov.1.html) và [genhtml trên Ubuntu 24.04](https://manpages.ubuntu.com/manpages/noble/man1/genhtml.1.html).
