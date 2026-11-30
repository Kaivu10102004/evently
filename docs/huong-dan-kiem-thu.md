# Hướng dẫn kiểm thử Evently

Bản C chạy giao diện web, API HTTP và TCP JSON Lines trong cùng tiến trình. Trình duyệt gửi `POST /api`; client TCP gửi một đối tượng JSON trên mỗi dòng. Hai giao thức dùng chung bộ xử lý nghiệp vụ, tài khoản, phiên và cơ sở dữ liệu SQLite.

## Đối chiếu rubric

| Hạng mục | Điểm | Bằng chứng cần thấy khi demo |
|---|---:|---|
| Xử lý truyền dòng | 1 | Dòng JSON gửi dở chưa có phản hồi. Sau LF, server trả một dòng đúng ID. Gửi hai dòng trong một lần ghi vẫn nhận đủ hai phản hồi theo thứ tự. |
| Cơ chế vào/ra socket trên server | 2 | `evently-server` nhận kết nối TCP, đọc và ghi qua socket. Mở hai terminal gửi đồng thời vẫn có phản hồi. Mã có socket nonblocking, `poll()`, bộ đệm và vị trí ghi tiếp. |
| Đăng ký và quản lý tài khoản | 2 | Tạo tài khoản, từ chối email trùng, sửa tên và giới thiệu, tải lại thấy thông tin mới. |
| Đăng nhập và quản lý phiên | 2 | Từ chối sai mật khẩu, đăng nhập đúng trả token, dùng token lấy hồ sơ, đăng xuất làm token cũ hết hiệu lực. |
| Lấy danh sách sự kiện | 1 | Khách thấy sự kiện công khai. Thành viên thấy thêm sự kiện riêng tư mà họ được quyền xem. |
| Tạo sự kiện | 1 | Lưu đúng tên, thời điểm, địa điểm, mô tả và chế độ Công khai hoặc Riêng tư. |
| Sửa sự kiện | 1 | Chủ sửa sự kiện và thấy dữ liệu mới sau khi tải lại. |
| Xóa sự kiện | 1 | Chủ xác nhận xóa. Sự kiện biến mất khỏi danh sách web và TCP. |
| Gửi lời mời kết bạn | 1 | Người gửi thấy trạng thái đã gửi, người nhận thấy lời mời đến. |
| Chấp nhận hoặc từ chối lời mời kết bạn | 1 | Chấp nhận tạo quan hệ hai chiều. Từ chối gỡ lời mời và hai tài khoản vẫn chưa là bạn. |
| Hủy kết bạn | 1 | Cả hai tài khoản mất kết nối trong danh sách bạn bè. |
| Hiển thị danh sách bạn bè | 1 | Danh sách đúng tên người đã kết bạn. |
| Gửi lời mời tham gia sự kiện | 1 | Chủ sự kiện mời bạn, người được mời thấy đúng cuộc hẹn trong Hộp thư. |
| Chấp nhận lời mời tham gia | 1 | Người nhận xuất hiện trong danh sách tham dự. Lời mời đã xử lý rời Hộp thư. |
| Yêu cầu tham gia sự kiện công khai | 1 | Thành viên thấy Chờ duyệt và chủ sự kiện nhận yêu cầu. |
| Chấp nhận yêu cầu tham gia | 1 | Chủ duyệt, người gửi thấy Đã tham gia và số người tham dự tăng một. |
| Ghi log hoạt động | 1 | Nhật ký có hành động, người thực hiện và thời gian. Có thể đối chiếu bản ghi với ID sự kiện qua TCP. |
| **Tổng theo rubric** | **20** | **17 hạng mục có mã triển khai.** |

## Chuẩn bị hai client

Nếu bản demo đã bật, mở [Evently ở cổng 3001](http://127.0.0.1:3001/#events) và dùng TCP `4001`. Để thử lại từ trạng thái ban đầu, chạy một bản riêng từ thư mục repo:

```bash
cmake -S server-c -B server-c/build
cmake --build server-c/build
demo_dir=$(mktemp -d "$PWD/server-c/build/acceptance.XXXXXX")
printf 'SQLite demo: %s/evently.sqlite3\n' "$demo_dir"
./server-c/build/evently-server --http-port 3011 --tcp-port 4011 --db "$demo_dir/evently.sqlite3"
```

Giữ server chạy. Trong terminal thứ hai, dùng đường dẫn server đã in ở dòng `SQLite demo`:

```bash
python3 scripts/seed-c-demo.py --db "/đường/dẫn/acceptance.ABC123/evently.sqlite3"
```

Với bản riêng, dùng [web cổng 3011](http://127.0.0.1:3011/#events) và thay `4001` bằng `4011` trong các lệnh TCP bên dưới. Script thêm bộ mẫu một lần cho mỗi file. Mở cửa sổ thường và cửa sổ ẩn danh để giữ hai phiên web riêng.

| Tài khoản | Dùng để thử |
|---|---|
| `linh@demo.evently.test` | Chủ sự kiện, quản lý lời mời kết bạn và yêu cầu tham gia |
| `an@demo.evently.test` | Bạn của Linh và chủ sự kiện riêng tư |
| `mai@demo.evently.test` | Bạn của Linh, có lời mời vào **Bữa tối riêng của Linh** |
| `tram@demo.evently.test` | Tài khoản ngoài nhóm, phù hợp để thử kết bạn và gửi yêu cầu tham gia |

Mật khẩu chung của tài khoản demo là `EventlyDemo2026!`.

## Kịch bản thao tác trên web

### 1. Tài khoản và phiên

1. Mở trang chủ và chọn **Đăng nhập → Đăng ký tài khoản**. Dùng email thử mới, chẳng hạn `kiemthu-01@demo.evently.test`. Kết quả đúng là vào được khu vực thành viên.
2. Mở **Hồ sơ → Sửa hồ sơ**. Đổi tên và giới thiệu, lưu rồi tải lại. Kiểm tra cả hai giá trị mới.
3. Đăng xuất, rồi thử đăng ký lại cùng email và đăng nhập sai mật khẩu. Cả hai yêu cầu phải báo lỗi. Đăng nhập đúng và tải lại trang để xác nhận phiên vẫn dùng được.
4. Dùng `login` qua TCP để lấy một token thử. Gọi `me`, rồi `logout` bằng chính token đó và gọi lại `me`. Lần gọi cuối phải trả `ok:false`. Một lần đăng nhập khác sẽ tạo một phiên khác.

### 2. Danh sách và quản lý sự kiện

1. Ở cửa sổ chưa đăng nhập, vào **Sự kiện**. Kiểm tra tab **Sắp tới**, **Đã qua**, tìm bằng tên không dấu và lọc theo loại hoạt động hoặc khu vực. Sự kiện riêng tư của An và Linh không xuất hiện với khách.
2. Đăng nhập Linh. Chọn **Tạo mới**, tạo một sự kiện **Công khai** trong tương lai tên **Kiểm thử công khai**, điền địa điểm và mô tả. Mở chi tiết, đối chiếu thời gian, địa điểm, chế độ hiển thị và mô tả. Cửa sổ khách phải tìm thấy sự kiện sau khi tải lại.
3. Tạo thêm **Kiểm thử riêng tư** với chế độ **Riêng tư**. Linh thấy sự kiện. An và Trâm không thấy trước khi có lời mời. Dùng sự kiện này ở bước 4.
4. Với sự kiện công khai vừa tạo, chọn **Chỉnh sửa** và đổi địa điểm. Kiểm tra tên và ID của sự kiện giữ nguyên, địa điểm mới xuất hiện ở web và TCP. Giữ sự kiện lại cho bước 5. Cuối buổi, mở biểu mẫu **Chỉnh sửa → Xóa sự kiện** và xác nhận xóa.
5. Thử tạo nhưng bỏ trống tên hoặc thời gian. Giao diện phải chặn gửi. Bộ kiểm thử TCP còn gửi yêu cầu tạo sai trực tiếp và kiểm tra danh sách giữ nguyên.

### 3. Bạn bè

1. Với Linh, vào **Kết nối → Bạn bè**. Trên bộ mẫu mới có bốn người. Trong **Lời mời**, chấp nhận Khánh Vy và từ chối Thanh Hà. Vy vào danh sách bạn bè, Hà không vào. Cả hai lời mời rời danh sách chờ.
2. Trong **Khám phá**, tìm Bảo Trâm, bấm **Kết bạn**. Đăng nhập Trâm ở cửa sổ thứ hai và tải lại **Kết nối → Lời mời**. Chấp nhận Linh và kiểm tra cả hai thấy nhau ở **Bạn bè**.
3. Dùng Linh chọn **Hủy kết bạn** với Trâm, xác nhận và kiểm tra danh sách hai phía sau khi tải lại.

### 4. Mời tham gia sự kiện riêng tư

1. Linh mở **Kiểm thử riêng tư → Mời bạn bè**, gửi lời mời cho Mai. Sự kiện phải xuất hiện cho Mai sau khi tải lại. An vẫn không thấy sự kiện.
2. Đăng nhập Mai, vào **Lời mời → Sự kiện** (`/#inbox`) và bấm **Tham gia** ở đúng lời mời. Kiểm tra nhãn **Đã tham gia** trên danh sách sự kiện. Linh mở lại chi tiết và kiểm tra số người tham dự tăng một.
3. Để thử từ chối, dùng Mai từ chối lời mời có sẵn vào **Bữa tối riêng của Linh**. Sự kiện đó rời Hộp thư và danh sách sự kiện riêng tư của Mai. Dùng một sự kiện khác để lặp lại luồng mời trực tiếp.

### 5. Gửi yêu cầu, xét duyệt và đọc nhật ký

1. Trâm mở **Kiểm thử công khai** rồi bấm **Gửi yêu cầu tham gia**. Xác nhận sự kiện báo **Chờ duyệt** và số người tham dự giữ nguyên.
2. Linh tải lại **Lời mời → Xin tham gia** (`/#inbox`). Bấm **Duyệt yêu cầu** cho Trâm. Trâm tải lại danh sách sự kiện và kiểm tra nhãn **Đã tham gia**. Mở chi tiết để thấy số người tham dự tăng một.
   Để kiểm tra số request, mở **Network → Fetch/XHR** ở cửa sổ của Linh, xóa danh sách request rồi bấm **Duyệt yêu cầu**. Có một `POST /api` với `action: "join-respond"`. Trong **Response**, kiểm tra `data.eventId` và `data.attendees`. Yêu cầu vừa duyệt biến mất khỏi Hộp thư.
   Nếu tab **Xin tham gia** trống, kiểm tra bạn đang dùng tài khoản chủ của sự kiện công khai còn sắp diễn ra. Khi xóa sự kiện, các yêu cầu gắn với sự kiện đó cũng bị xóa. Hãy tạo một sự kiện công khai mới và gửi lại yêu cầu từ tài khoản thứ hai.
3. Thử từ chối một yêu cầu đã seed, ví dụ yêu cầu của Hoàng Nam cho **Picnic và đọc thơ**. Đăng nhập `nam@demo.evently.test` và kiểm tra có thể gửi lại. Đăng nhập Linh để xác nhận yêu cầu mới xuất hiện.
4. Mở **Nhật ký** (`/#activity`) bằng Linh và lọc theo **Sự kiện**, **Bạn bè** hoặc **Đăng nhập**. Tìm các thao tác vừa làm. Mỗi tài khoản thấy nhật ký của chính mình. Qua TCP, gọi `activity` với token của Linh để xem trường `action`, `at` và `detail`; bản ghi `event.create` có `detail.eventId`.

## Kiểm tra giao tiếp server và client

Muốn xem các lượt gọi web tự hiện trong terminal, dùng [chế độ theo dõi realtime](../README.md#theo-dõi-web-trực-tiếp-trong-client-tcp). Sau khi bật trên server, chạy `./server-c/build/evently-tcp 4001 --watch` rồi thao tác trên web. Terminal hiển thị action và mã phản hồi theo từng cặp.

Muốn xem lại các lượt đã xảy ra, bật [nhật ký giao tiếp trong SQLite](../README.md#lưu-nhật-ký-giao-tiếp-http-và-tcp) bằng `--log-exchanges`. Khi thử nhiều dòng trên cùng một client TCP, đối chiếu `connection_id` và `request_number`. Với HTTP, kiểm tra thêm mã phản hồi và trạng thái ghi socket. Nhật ký nghiệp vụ của từng tài khoản vẫn nằm ở trang **Nhật ký**.

### Kiểm tra cổng và tiến trình nhận

Chạy từ thư mục repo khi server C đã bật. Các ví dụ dưới đây dùng web `3001` và TCP `4001`. Nếu dùng bản riêng, thay bằng `3011` và `4011`.

```bash
lsof -nP -iTCP:3001 -iTCP:4001 -sTCP:LISTEN
nc -vz -w 2 127.0.0.1 3001
nc -vz -w 2 127.0.0.1 4001
curl --silent --show-error --max-time 5 --output /dev/null \
  --write-out 'HTTP %{http_code}\n' http://127.0.0.1:3001/
```

Kết quả đúng là cùng một PID `evently-server` lắng nghe hai cổng, cả hai lần `nc` kết nối được và web trả `HTTP 200`. Các cổng mặc định bind vào `127.0.0.1`, nên hãy mở web và client TCP trên máy chạy server. Trong lúc client C đang mở và chờ nhập ở terminal thứ hai, chạy `lsof -nP -iTCP:4001 -sTCP:ESTABLISHED` để thấy cặp địa chỉ/cổng của hai đầu kết nối. Gửi một dòng `echo` để kiểm tra thêm phản hồi ứng dụng.

### Quan sát HTTP và TCP

- Web dùng cùng địa chỉ của server C. Mở DevTools → **Network**, bật **Preserve log**, lọc `/api` rồi thực hiện một thao tác. Xem **Payload** để biết `action` và trường đã gửi, **Response** để xem `ok`, `data` hoặc `error`, và **Status** để đối chiếu mã HTTP. Chẳng hạn, `me` với token đã đăng xuất phải trả `401`. Khi chụp minh chứng, che mật khẩu và token.
- TCP dùng `./server-c/build/evently-tcp 4001`. Dán từng JSON trên một dòng, nhấn Enter và ghép phản hồi với yêu cầu bằng `id`. Server trả `ok:true` kèm `data` hoặc `ok:false` kèm `error`.

Nếu Network trống, mở đúng tab `http://127.0.0.1:3001/#events`, kiểm tra nút ghi đang bật, chọn **Fetch/XHR** rồi tải lại trang khi DevTools đang mở. Ở chế độ khách, tìm dòng **api** với phương thức `POST`. **Payload** phải có `action: "public-events"`; **Response** chứa danh sách sự kiện. Khi đã đăng nhập, tải lại sẽ gọi `me` và các API của thành viên. Sau khi thấy request, bấm vào dòng đó để xem dữ liệu dù request đã hoàn tất.

Gõ tìm kiếm, chuyển **Sắp tới/Đã qua** hoặc áp dụng bộ lọc chỉ cập nhật danh sách đã tải trong trình duyệt. Để quan sát một lần ghi lên server, thử lưu hồ sơ hoặc gửi yêu cầu tham gia. **Preserve log** giữ các request đã ghi qua lần tải trang. Dữ liệu gửi từ `evently-tcp` xuất hiện ở terminal; để xem ở mức gói tin, dùng phần [Xem dữ liệu trên đường truyền](#xem-dữ-liệu-trên-đường-truyền).

```json
{"id":"echo-1","action":"echo","payload":{"text":"Xin chào Evently"}}
{"id":"public-1","action":"public-events"}
{"id":"login-1","action":"login","payload":{"email":"tram@demo.evently.test","password":"EventlyDemo2026!"}}
{"id":"profile-1","action":"me","token":"THAY_BANG_DATA_TOKEN"}
```

`echo-1` phải trả `{"id":"echo-1","ok":true,"data":{"text":"Xin chào Evently"}}`. Sao chép `data.token` từ `login-1` trước khi gửi `profile-1`.

### Đối chiếu cùng một phản hồi giữa HTTP và TCP

Dùng `curl`, `jq` và client C đã build. Trong lúc so sánh, để dữ liệu sự kiện ở trạng thái ổn định. Đoạn dưới chỉ đọc dữ liệu công khai, kiểm tra `ok` ở cả hai phía và kiểm tra TCP trả đúng `id`. Sau đó nó sắp xếp theo ID sự kiện và so toàn bộ trường của từng sự kiện.

```bash
(
  set -euo pipefail
  evidence=$(mktemp -d "${TMPDIR:-/tmp}/evently-network.XXXXXX")
  curl --fail --silent --show-error --max-time 5 http://127.0.0.1:3001/api \
    -H 'Content-Type: application/json' \
    -d '{"action":"public-events","payload":{}}' |
    jq -eS 'select(.ok == true) | .data | sort_by(.id)' > "$evidence/http.json"

  printf '%s\n' '{"id":"net-list-1","action":"public-events","payload":{}}' |
    ./server-c/build/evently-tcp 4001 |
    jq -eS 'select(.ok == true and .id == "net-list-1") | .data | sort_by(.id)' > "$evidence/tcp.json"

  diff -u "$evidence/http.json" "$evidence/tcp.json"
  printf 'HTTP và TCP khớp nhau. Bằng chứng: %s\n' "$evidence"
  jq 'length' "$evidence/http.json"
)
```

Nếu `diff` không in gì, hai danh sách khớp. Số ở cuối là số sự kiện đã đối chiếu. Nếu bằng 0, nạp dữ liệu demo hoặc tạo sự kiện công khai rồi chạy lại để kiểm tra có dữ liệu thực. `id:"net-list-1"` ghép yêu cầu và phản hồi TCP; `id` của từng sự kiện trong `data` ghép cùng bản ghi giữa web và TCP.

### Xem dữ liệu trên đường truyền

Nếu cần minh chứng ở mức gói tin, dùng bản thử riêng ở phần chuẩn bị, dành TCP `4011` cho lần thử này. Chỉ gửi `echo` chứa chuỗi giả trong lúc bắt gói để bản ghi không chứa thông tin đăng nhập. Trên macOS dùng `lo0`; trên Linux thay bằng `lo`.

Terminal 1 bắt gói loopback:

```bash
sudo tcpdump -i lo0 -nn -s 0 -A 'tcp port 4011 and host 127.0.0.1'
```

Terminal 2 gửi một yêu cầu mới qua client C:

```bash
printf '%s\n' '{"id":"net-wire-1","action":"echo","payload":{"text":"demo-wire"}}' |
  ./server-c/build/evently-tcp 4011
```

Dừng bắt gói bằng **Ctrl+C**. Tìm `net-wire-1` ở cả chiều từ cổng tạm của client đến `4011` và chiều phản hồi từ `4011` về client. Phản hồi phải chứa `ok:true` và chuỗi `demo-wire`. Có thể thấy bắt tay TCP `SYN → SYN-ACK → ACK`, dữ liệu và đóng kết nối. Để mở bản ghi trong Wireshark, thay `-A` bằng `-w /tmp/evently-wire.pcap` trước khi bắt, rồi mở file và chọn **Follow TCP Stream**. Ranh giới bản tin JSON Lines được xác định bởi LF trong luồng byte.

| Hiện tượng | Kiểm tra tiếp |
|---|---|
| Không kết nối được | Xem đúng PID, cổng và địa chỉ loopback với `lsof` rồi thử `nc` lại. |
| Kết nối được nhưng TCP chưa trả lời | Kiểm tra cổng `4001`, dấu LF cuối dòng và thử `echo` không dùng token. |
| Có phản hồi `ok:false` hoặc HTTP 401 | Kiểm tra `action`, `payload` và phiên đăng nhập. Kết nối mạng đã chuyển được yêu cầu. |
| Hai bên đều trả `ok:true` nhưng dữ liệu khác | Kiểm tra hai cổng có cùng PID, tải lại web sau thay đổi và dùng ID sự kiện để đối chiếu đúng bản ghi. |

### Chứng minh dữ liệu đi hai chiều

1. **Web gửi, TCP đọc.** Linh tạo và đổi địa điểm sự kiện công khai mới trên web. Qua TCP gọi `public-events`, tìm đúng tên và đối chiếu `id`, `location`. Dùng một sự kiện mới để khách chưa có yêu cầu đang chờ.
2. **TCP gửi, web đọc.** Qua TCP đăng nhập Trâm, dùng token đó gửi yêu cầu với ID vừa lấy. Phản hồi phải mang `id:"join-1"` và `ok:true`. Linh tải lại **Lời mời → Xin tham gia** và tìm yêu cầu mới.
3. **Web phản hồi, TCP đọc lại.** Linh bấm **Duyệt yêu cầu**. Trên terminal, gọi `events` bằng token của Trâm, tìm cùng ID và kiểm tra `request:"accepted"`, `joined:true` và số người tăng một. Thử gửi lại yêu cầu sau khi đã tham gia và kiểm tra `ok:false`.

```json
{"id":"join-1","action":"join-request","payload":{"eventId":"THAY_BANG_ID_SU_KIEN"},"token":"THAY_BANG_TOKEN_TRAM"}
{"id":"read-1","action":"events","token":"THAY_BANG_TOKEN_TRAM"}
```

Có thể kiểm tra chiều đăng xuất tương tự. Dùng token TCP gọi `logout`, rồi gửi nó qua HTTP. Với bản thử riêng, thay `3001` bằng `3011`.

```bash
curl -i http://127.0.0.1:3001/api \
  -H 'Content-Type: application/json' \
  -H 'Authorization: Bearer THAY_BANG_TOKEN_VUA_DANG_XUAT' \
  -d '{"action":"me","payload":{}}'
```

### Kiểm tra truyền dòng trực tiếp

Client C chờ từng phản hồi trước khi gửi dòng kế tiếp. Để chủ động chia một dòng và gộp nhiều dòng trong cùng một lần ghi, chạy đoạn Python dưới đây. Dùng `TCP_PORT=4011 python3 …` nếu thử bản riêng.

```bash
python3 - <<'PY'
import json
import os
import select
import socket

port = int(os.environ.get("TCP_PORT", "4001"))

def line(identifier, text):
    return json.dumps(
        {"id": identifier, "action": "echo", "payload": {"text": text}},
        ensure_ascii=False,
    ).encode("utf-8") + b"\n"

with socket.create_connection(("127.0.0.1", port), timeout=3) as client:
    first = line("split", "Hà Nội")
    cut = first.index("à".encode("utf-8")) + 1
    client.sendall(first[:cut])
    assert not select.select([client], [], [], 0.25)[0], "Server trả lời trước khi đủ dòng"
    client.sendall(first[cut:] + line("batch-1", "Một") + line("batch-2", "Hai"))

    with client.makefile("rb") as replies:
        for identifier, expected in [("split", "Hà Nội"), ("batch-1", "Một"), ("batch-2", "Hai")]:
            raw = replies.readline()
            assert raw.endswith(b"\n"), raw
            response = json.loads(raw)
            assert response == {"id": identifier, "ok": True, "data": {"text": expected}}, response
            print(raw.decode("utf-8").rstrip())
PY
```

Để kiểm tra hai client cùng lúc, mở hai terminal chạy `evently-tcp 4001`, gửi `echo` với ID khác nhau và đối chiếu mỗi terminal nhận đúng ID của mình. Có thể dùng `lsof -nP -iTCP:4001 -sTCP:LISTEN` để thấy tiến trình server đang lắng nghe. Mã socket nằm trong [main.c](../server-c/src/main.c) và [workers.c](../server-c/src/workers.c).

## Kiểm thử tự động và giới hạn xác nhận

```bash
ctest --test-dir server-c/build --output-on-failure
npm test
```

- `jsonl-envelope` kiểm tra cấu trúc phản hồi, ID, lỗi JSON và UTF-8. `services` gọi trực tiếp bộ xử lý nghiệp vụ để kiểm tra đầu vào, giới hạn phản hồi và rollback khi SQLite từ chối thao tác. `tcp-stream` chạy server với cổng ngẫu nhiên và SQLite tạm để kiểm tra truyền dòng, client đọc chậm, ngắt kết nối, yêu cầu đồng thời, hết hạn phiên, HTTP và lượt ghi/đọc xuyên HTTP–TCP. [Unit nghiệp vụ](../server-c/tests/services_test.c), [kiểm thử TCP và HTTP](../server-c/tests/tcp_test.py)
- `npm test` kiểm tra bản Node và logic giao diện. Nó bổ sung bằng chứng hồi quy, còn bản C cần chạy bộ CTest riêng.
- Độ đầy đủ ở bảng rubric là đối chiếu chức năng. Bài client đọc chậm và mã xử lý vị trí gửi hỗ trợ mục socket, còn việc ép hệ điều hành trả đúng một lần ghi thiếu hoặc `EAGAIN` vẫn là ca kiểm thử riêng. Google OAuth và nhập dữ liệu Node cũ nằm ngoài rubric trong ảnh.

### Đo coverage mã C

Dùng Clang, `llvm-profdata`, `llvm-cov` và Python 3. Script in coverage theo file, lưu báo cáo JSON trong thư mục build và trả mã lỗi nếu **line coverage ≤ 90%**.

```bash
sh scripts/coverage-c.sh
```

Toàn bộ CTest đạt **90,78% line coverage** (2.314/2.549 dòng) và **71,72% branch coverage** trên macOS arm64. Phạm vi gồm server C và client TCP viết trong repo, kể cả chế độ theo dõi và lưu nhật ký giao tiếp. Mã test và các thư viện bên ngoài nằm ngoài mẫu đo.

Hai nhóm unit test đạt **92,47% line coverage** (1.290/1.395 dòng) trên các module nghiệp vụ, SQLite và JSON mà chúng liên kết. Chạy `sh scripts/coverage-c.sh --unit-only` để kiểm tra riêng. Các module socket, HTTP và client TCP nằm trong phép đo toàn bộ CTest.

### Kiểm tra tải

```bash
cmake -S server-c -B server-c/build-release -DCMAKE_BUILD_TYPE=Release
cmake --build server-c/build-release
python3 server-c/tests/load_test.py --server server-c/build-release/evently-server \
  --clients 10 50 100 --duration 10
```

Script tự bật một server C với cổng loopback ngẫu nhiên, thêm dữ liệu vào SQLite tạm và dừng server sau phép đo. Mỗi client giữ một kết nối TCP và gửi tuần tự. Mặc định, khoảng 90% yêu cầu là TCP `echo` và 10% là HTTP `public-events` trên 13 sự kiện công khai. Script kiểm tra ID, nội dung phản hồi, lỗi và timeout. Kết quả JSON ghi số yêu cầu hợp lệ, yêu cầu/giây và p50/p95/p99 theo từng giao thức. Mọi lỗi phản hồi làm bài test thất bại.

Kết quả lần chạy trên macOS 26.1, Apple M1 Pro 8 nhân, RAM 16 GB, client và server cùng máy:

| Client đồng thời | Giây mỗi lượt | Yêu cầu hợp lệ | Lỗi | Yêu cầu/giây | p95 | p99 |
|---:|---:|---:|---:|---:|---:|---:|
| 10 | 10 | 214.709 | 0 | 21.467 | 0,89 ms | 1,19 ms |
| 50 | 10 | 228.298 | 0 | 22.825 | 4,40 ms | 5,42 ms |
| 100 | 10 | 237.737 | 0 | 23.762 | 8,78 ms | 10,30 ms |
| 100 | 60 | 1.375.425 | 0 | 22.923 | 9,00 ms | 11,41 ms |

Dùng `--http-every 0` cho tải TCP thuần, `--http-every 1` cho tải HTTP đọc danh sách, hoặc `--max-p95-ms` nếu buổi nghiệm thu có ngưỡng độ trễ. Kết quả trên đo tải đọc cục bộ, còn đăng nhập scrypt, ghi SQLite đồng thời và truyền video cần workload riêng. [Mã bài tải](../server-c/tests/load_test.py)
