# Evently

Evently là ứng dụng web tiếng Việt để khám phá sự kiện, lên lịch gặp gỡ và kết nối bạn bè. Khách có thể xem sự kiện công khai. Thành viên có thể tổ chức sự kiện, gửi yêu cầu tham gia, kết bạn và nhận lời mời.

## Chạy ứng dụng

Yêu cầu Node.js 18 trở lên. Không cần cài package ngoài.

```bash
npm start
```

Mở `http://localhost:3000`. Client TCP trên cùng máy kết nối đến `127.0.0.1:4000` bằng JSON Lines. Đặt `PORT` để đổi cổng web và `SOCKET_PORT` để đổi cổng TCP.

## Giao diện sự kiện

Mở `http://localhost:3000/#events` để khám phá sự kiện công khai. Danh sách mặc định hiển thị theo **dòng thời gian dọc**, nhóm theo ngày, ở tab **Sắp tới**. Bấm **Bộ lọc** cạnh ô tìm kiếm để mở bảng có nhóm mục bên trái và các ô chọn bên phải. Có thể chọn nhiều loại hoạt động, khoảng thời gian và khu vực, xem trước số kết quả rồi bấm **Áp dụng**. Đóng bảng sẽ bỏ các thay đổi chưa áp dụng; có thể gỡ từng điều kiện hoặc xóa tất cả. Bộ lọc dùng được cả khi chưa đăng nhập. Chuyển sang sự kiện đã qua để lọc 7/30 ngày gần đây. Khi tạo/sửa sự kiện, có thể chọn loại hoạt động và nhập khu vực.

Khách có thể xem danh sách và chi tiết sự kiện công khai. Khi chọn tham gia hoặc tạo sự kiện, ứng dụng mở hộp thoại đăng nhập. Đăng nhập thành công sẽ mở lại sự kiện đã chọn hoặc mở biểu mẫu tạo sự kiện, tùy thao tác ban đầu. Thành viên bấm **Gửi yêu cầu tham gia** để chủ sự kiện xét duyệt.

## Checklist chức năng

| Chức năng | Node (web và TCP) | C (web và TCP) |
|---|---|---|
| Đăng ký, đăng nhập bằng email, đăng xuất, sửa tên và giới thiệu | Có | Có |
| Xem sự kiện công khai, xem chi tiết, tìm kiếm và lọc | Có | Dùng cùng giao diện và API |
| Tạo, sửa và xóa sự kiện công khai hoặc riêng tư | Có | Có |
| Gửi yêu cầu tham gia, duyệt hoặc từ chối | Có | Có |
| Tìm bạn, gửi và trả lời lời mời kết bạn, hủy kết bạn | Có | Có |
| Mời trực tiếp bạn bè và trả lời lời mời trong hộp thư | Có | Có |
| Xem và lọc nhật ký cá nhân | Có | Dùng cùng giao diện. `activity` trả 100 mục gần nhất. |
| Ảnh bìa sự kiện | Hiển thị ảnh có sẵn trên dữ liệu mẫu | Có trường `cover` trong dữ liệu trả về khi sự kiện đã có ảnh |

Sự kiện riêng tư chỉ hiển thị với chủ sự kiện, người có lời mời đang chờ hoặc đã chấp nhận, và người đã tham gia. Nút Google trên giao diện hiện là chỗ giữ cho tích hợp OAuth. Xem [checklist kỹ thuật và lịch sử sửa lỗi](docs/c-server-plan.md).

## Dữ liệu sự kiện mẫu

Dừng server trước khi tạo dữ liệu, sau đó chạy:

```bash
npm run seed:demo
npm start
```

Lệnh tạo tối đa 8 sự kiện công khai mẫu (7 sắp tới, 1 đã qua) theo múi giờ Việt Nam. Khi chạy lại, lệnh dùng lại bản ghi mẫu, cập nhật lịch và điền loại hoạt động hoặc khu vực còn thiếu. Lệnh sao lưu file hiện có vào thư mục tạm trước khi ghi thay đổi. Git bỏ qua file `data.json` mặc định.

## Kiểm tra

[Hướng dẫn kiểm thử theo rubric](docs/huong-dan-kiem-thu.md) có các bước thao tác, kết quả mong đợi và ví dụ giao nhận giữa web, server và client TCP.

```bash
npm test
```

Bộ kiểm tra Node bao gồm API HTTP chạy trên cổng cục bộ tạm và các bài kiểm tra logic giao diện mô phỏng DOM. Kiểm thử API dùng dữ liệu tạm. Kiểm thử TCP C dùng cổng cục bộ và SQLite tạm.

## Máy chủ C đang phát triển

Bản C phục vụ giao diện `public/` ở [http://127.0.0.1:3001](http://127.0.0.1:3001) và nhận TCP JSON Lines ở `127.0.0.1:4001`. Hai cổng dùng chung SQLite `evently-dev.sqlite3` theo mặc định. Tạo tài khoản riêng khi thử C. Công cụ nhập tài khoản, sự kiện và token từ `data.json` vẫn đang chờ.

Để giữ tài khoản và sự kiện khi dừng rồi bật lại server, khởi động từ thư mục gốc hoặc truyền lại cùng đường dẫn tuyệt đối vào `--db`. Nút **Đăng xuất** trên thanh điều hướng thu hồi phiên hiện tại. Sau đó bạn có thể đăng nhập lại bằng tài khoản đã lưu.

Build cần CMake 3.16+, trình biên dịch C11, json-c 0.16+, llhttp, SQLite 3.38+ và OpenSSL 1.1.1+. Cài Python 3 để CTest đăng ký bài `tcp-stream`, gồm kiểm thử TCP, HTTP và luồng qua cả hai cổng. Nếu thiếu Python, CTest chạy hai bài C `jsonl-envelope` và `services`. Trên macOS với Homebrew, truyền `-DOPENSSL_ROOT_DIR="$(brew --prefix openssl@3)"` nếu CMake cần đường dẫn OpenSSL.

```bash
cmake -S server-c -B server-c/build
cmake --build server-c/build
ctest --test-dir server-c/build --output-on-failure
./server-c/build/evently-server --http-port 3001 --tcp-port 4001 --db evently-dev.sqlite3
```

Trong terminal khác, gửi một yêu cầu thử qua client C:

```bash
printf '%s\n' '{"id":"demo","action":"echo","payload":{"text":"Xin chào Evently"}}' | ./server-c/build/evently-tcp 4001
```

Sau `register` hoặc `login`, truyền `data.token` vào trường `token` của các yêu cầu cần đăng nhập. TCP hỗ trợ nhiều yêu cầu JSON Lines trên cùng kết nối. Thêm `-DEVENTLY_SANITIZE=ON` khi cấu hình một thư mục build riêng để chạy ASan và UBSan.

- `public-events` dùng được với khách. `events` liệt kê sự kiện công khai và sự kiện riêng tư mà tài khoản được quyền xem.
- `event-create` và `event-update` dùng `title`, `location`, `startsAt` theo giờ UTC (ví dụ `2032-02-29T08:00:00.000Z`), `visibility`, `description`, `category` và `area`. Khi sửa hoặc xóa, truyền thêm `id` của sự kiện.
- `join-request` dùng `eventId`. Chủ sự kiện dùng `join-requests` để xem yêu cầu chờ duyệt rồi gọi `join-respond` với `requestId` và `accept` kiểu boolean.
- `users`, `friends` và `friend-requests` trả danh bạ và lời mời kết bạn đến. Dùng `userId` cho `friend-request` hoặc `friend-remove`. Với `friend-respond`, gửi `requestId` và `accept`.
- Chủ sự kiện gọi `invite` với `eventId` và `userId` của bạn bè. Người nhận xem `inbox` và gọi `invitation-respond` với `invitationId` và `accept`. Mỗi cặp sự kiện và người nhận có một lời mời trực tiếp. Yêu cầu tự tham gia sự kiện công khai có thể gửi lại sau khi bị từ chối.

### Thử giao nhận giữa web và TCP

1. Đăng nhập bằng tài khoản chủ sự kiện trên web C, tạo một sự kiện **Công khai** ở tương lai.
2. Mở `./server-c/build/evently-tcp 4001` trong terminal và gửi `{"id":"list","action":"public-events"}`. Tìm tên vừa tạo trong `data` và chép `id` của sự kiện.
3. Đăng nhập tài khoản thứ hai qua TCP bằng `login`. Gửi `{"id":"join","action":"join-request","payload":{"eventId":"ID_SỰ_KIỆN"},"token":"TOKEN_KHÁCH"}`. Kiểm tra phản hồi có `id:"join"` và `ok:true`.
4. Tải lại web của chủ sự kiện và mở **Hộp thư → Xin tham gia**. Bấm **Duyệt yêu cầu**.
5. Qua TCP, gọi `events` kèm token của khách. Kiểm tra sự kiện có `request:"accepted"` và `joined:true`.

### Theo dõi web trực tiếp trong client TCP

Khởi động server thử nghiệm với `--trace-web`, rồi chạy client ở một terminal khác:

```bash
./server-c/build/evently-server --http-port 3001 --tcp-port 4001 --db evently-dev.sqlite3 --trace-web
```

```bash
./server-c/build/evently-tcp 4001 --watch
```

Mở hoặc tải lại trang [Sự kiện](http://127.0.0.1:3001/#events). Mỗi `POST /api` hiện hai dòng **CLIENT → SERVER** và **SERVER → CLIENT** với cùng số thứ tự. Luồng theo dõi hiện tên action và mã HTTP, giữ nội dung biểu mẫu, mật khẩu và token riêng tư. Dùng **DevTools → Network** khi cần đối chiếu payload hoặc response đầy đủ. Nhấn **Ctrl+C** để thoát chế độ xem.

### Lưu nhật ký giao tiếp HTTP và TCP

Bật `--log-exchanges` khi chạy server C để lưu các lượt gọi `POST /api` và yêu cầu JSON Lines đã được bộ xử lý TCP nhận. Dùng lại đường dẫn `--db` khi khởi động lại để tiếp tục ghi vào cùng file.

```bash
./server-c/build/evently-server --db evently-dev.sqlite3 --log-exchanges
```

Bảng `client_exchanges` lưu thời điểm UTC, giao thức, địa chỉ và cổng nguồn, ID kết nối do server đặt, số thứ tự trong kết nối và ID tài khoản khi xác thực. Mỗi dòng còn có action, `ok`, mã HTTP nếu có, số phần tử nếu phản hồi là một danh sách và thời gian xử lý. HTTP ghi `sent` hoặc `send_failed` theo kết quả ghi socket. TCP ghi `prepared` khi worker đã tạo phản hồi để gửi. Các kết quả này mô tả phía server.

```bash
sqlite3 -readonly -header -column evently-dev.sqlite3 <<'SQL'
SELECT x.id, x.at, x.protocol, x.client_address || ':' || x.client_port AS client,
       COALESCE(u.name, 'Khách') AS account, x.action, x.ok,
       x.http_status, x.response_stage, x.response_items, x.duration_ms
FROM client_exchanges AS x
LEFT JOIN users AS u ON u.id = x.actor_id
ORDER BY x.id DESC LIMIT 20;
SQL
```

Nhật ký giao tiếp chỉ lưu thông tin tóm tắt. Nội dung request và response, ID tùy ý do client nhập, mật khẩu và token được giữ ngoài bản ghi. `--trace-web` là tuỳ chọn riêng để xem tóm tắt HTTP trực tiếp trong terminal.

### Quản trị trên bản C

Mở [Quản trị](http://127.0.0.1:3001/#admin) bằng tài khoản đã được cấp quyền. Trang hiển thị số tài khoản, phiên, sự kiện, yêu cầu đang chờ, nhật ký hoạt động và nhật ký giao tiếp.

**Khôi phục dữ liệu mẫu** đưa `test@gmail.com` về bộ mẫu để thử lại. Thao tác thay thế sự kiện do tài khoản test tạo, bạn bè, lời mời và yêu cầu tham gia liên quan. Tài khoản giữ email, mật khẩu và lịch sử nhật ký rồi cần đăng nhập lại. Để có đủ bạn bè và tình huống tương tác, hãy tạo các tài khoản demo bằng lệnh seed C bên dưới trước khi khôi phục.

Để cấp quyền trên một SQLite thử nghiệm mới, đăng ký tài khoản quản trị bằng mật khẩu do bạn chọn. Sau đó chạy lệnh cục bộ với đúng file server đang dùng:

```bash
sqlite3 evently-dev.sqlite3 "INSERT OR IGNORE INTO admin_accounts(user_id)
  SELECT id FROM users WHERE email='admin@gmail.com';"
```

Tải lại trang hoặc đăng nhập lại để thấy mục **Quản trị**. Server kiểm tra quyền cho cả HTTP và TCP.

### Dữ liệu demo cho bản C

Chạy bản C với một file SQLite dành cho thử nghiệm, rồi mở terminal khác và truyền đúng đường dẫn file đang dùng:

```bash
python3 scripts/seed-c-demo.py --db evently-dev.sqlite3
```

Bộ dữ liệu thêm 10 tài khoản và 18 sự kiện. Đăng nhập bằng `linh@demo.evently.test` để thử hầu hết các chức năng. Các tài khoản demo dùng chung mật khẩu `EventlyDemo2026!`.

| Muốn thử | Dữ liệu đã chuẩn bị |
|---|---|
| Tìm kiếm và bộ lọc | Sự kiện thuộc nhiều loại và khu vực, có cả sự kiện sắp tới, 2/14/45 ngày trước, ảnh bìa có sẵn và sự kiện không ảnh |
| Bạn bè | Linh có 4 bạn, 2 lời mời đến và 1 lời mời đã gửi |
| Hộp thư | Linh có 2 lời mời sự kiện và 3 yêu cầu tham gia cần duyệt. Dùng `mai@demo.evently.test` để nhận lời mời vào **Bữa tối riêng của Linh** |
| Quyền riêng tư | `an@demo.evently.test` tổ chức **Đêm phim riêng của An** và đã mời Linh. **Bữa tối chỉ nhóm của An** không có lời mời cho Linh. Dùng `tram@demo.evently.test` để kiểm tra vai trò người ngoài |
| Trạng thái đăng ký | Linh đang chờ duyệt **Design & Coffee**, đã tham gia **Dạo hồ sáng sớm**, và có thể gửi lại yêu cầu cho **Một ngày làm việc cùng nhau** |
| Sửa/xóa và nhật ký | Dùng **Thử làm gốm buổi sáng** do Linh tổ chức để thử sửa hoặc xóa. Mở **Nhật ký** để xem hành động |

Script chỉ thêm bộ dữ liệu một lần cho mỗi file. Dùng một file SQLite thử nghiệm mới để dựng lại các trạng thái ban đầu.

## Socket JSON Lines

Mỗi yêu cầu là một JSON object trên một dòng, gồm `id`, `action`, `payload` và `token` (nếu đã đăng nhập). Phản hồi cũng là một JSON object trên một dòng. Ví dụ:

```json
{"id":"1","action":"register","payload":{"name":"Minh Anh","email":"minh@example.com","password":"matkhau123"}}
```

Riêng bản Node lưu dữ liệu tại `data.json` ở thư mục gốc của repo. Đặt `DATA_FILE` để dùng file khác và dùng cùng giá trị khi chạy các lệnh seed. API web trên cả Node và C dùng `POST /api` với body `{ "action": "...", "payload": {} }` và token trong header `Authorization: Bearer ...`.

Phản hồi TCP thành công có dạng `{"id":"1","ok":true,"data":{}}` và phản hồi lỗi có dạng `{"id":"1","ok":false,"error":"..."}`. Bản C giữ ID hợp lệ khi trả lỗi nghiệp vụ. Bản Node hiện trả `id:null` khi xử lý lỗi TCP.

## Dữ liệu mẫu bạn bè và lời mời

Đăng ký ít nhất một tài khoản trên bản Node, rồi dừng server và chạy `npm run seed:social`. Mở lại bằng `npm start`. Lệnh chọn tài khoản từ phiên còn hạn được lưu sau cùng, hoặc tài khoản thường đầu tiên nếu không có phiên phù hợp.

Bộ dữ liệu mẫu gồm 8 hồ sơ, 4 bạn bè, 2 lời mời kết bạn đến và 1 lời mời đã gửi. Tài khoản được chọn có 6 sự kiện mẫu tự tổ chức, 2 lời mời tham gia nhận được và 2 lời mời đã gửi, 3 yêu cầu chờ duyệt và 1 yêu cầu tham gia đã gửi. Lệnh cũng tạo hoặc cập nhật bộ sự kiện công khai của `seed:demo`.

Dữ liệu hiện có được sao lưu vào thư mục tạm trước khi thêm. Các bản ghi mẫu có khóa nhận diện để tránh tạo trùng. Ảnh bìa SVG được lưu trong `public/assets/events`; có thể tạo lại bằng `python3 scripts/generate-demo-covers.py`.
