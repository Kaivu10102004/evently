# Kế hoạch chuyển Evently sang server C

## Bản sản phẩm đang triển khai

Evently phục vụ hai nhóm người dùng. Người tham dự khám phá sự kiện công khai, đăng nhập để yêu cầu tham gia và theo dõi lời mời. Người tổ chức tạo sự kiện công khai hoặc riêng tư, mời bạn bè và duyệt người tham dự.

Tiêu chí nghiệm thu sản phẩm là hoàn thành cả hai hành trình trên giao diện hiện tại, đồng thời dùng client TCP C để thực hiện được cùng nghiệp vụ trên cùng cơ sở dữ liệu. Khi chuyển sang bản C, người dùng cũ cần đăng nhập được và thấy lại dữ liệu của họ.

| Ưu tiên | Bản giao | Tiến độ |
|---|---|---|
| 1 | Tài khoản và phiên qua TCP | Có binary C, client C, SQLite và đăng ký, đăng nhập, xem/sửa hồ sơ, đăng xuất |
| 2 | Tạo sự kiện, khám phá và kết bạn | Đã có trên TCP C, gồm kiểm tra gửi yêu cầu kết bạn ngược chiều. |
| 3 | Mời, yêu cầu tham gia và duyệt | Đã có trên TCP C, gồm hộp thư, nhật ký và kiểm tra phân quyền với ba tài khoản. |
| 4 | Chạy giao diện web trên server C | Đã có HTTP, static, video Range và thử giao nhận dữ liệu giữa HTTP/TCP |
| 5 | Chuyển dữ liệu và nghiệm thu | Chờ công cụ import đầy đủ, kiểm tra Linux và đo tải |

Bản Node dùng cổng 3000/4000. Bản C dùng cổng phát triển 3001/4001 và SQLite riêng. Xem [lệnh chạy và kiểm tra](../README.md#máy-chủ-c-đang-phát-triển).

## 1. Mục tiêu và phạm vi

- Viết server C11/POSIX chạy trên macOS và Linux; Linux là môi trường nghiệm thu mặc định.
- Server tự dùng socket, nonblocking I/O và `poll()` để thể hiện phần lập trình mạng của đề bài.
- Cung cấp HTTP/static tại cổng 3000 và TCP JSON Lines tại 127.0.0.1:4000.
- Giữ giao diện `public/` và tên action/JSON đang sử dụng. Cả hai giao thức gọi chung dispatcher và services.
- Hoàn thành toàn bộ nghiệp vụ trong bảng chấm điểm, gồm hồ sơ và ảnh bìa đã bổ sung.
- Bản C chạy độc lập với Node. Node chỉ dùng cho công cụ seed cũ và bộ kiểm tra tương thích trong quá trình chuyển đổi.
- Google OAuth không nằm trong bảng yêu cầu và chưa nằm trong đợt chuyển đổi này.

Giả định triển khai là đề bài cho phép dùng thư viện JSON, mật mã, SQLite và HTTP parser. Các quy định môn học vẫn cần được đối chiếu trước khi nộp.

## 2. Kiến trúc đề xuất

```mermaid
flowchart TD
  Web[Browser / public] --> HTTP[HTTP listener :3000]
  CLI[TCP client / công cụ demo] --> TCP[TCP listener :4000]
  HTTP --> Loop[poll loop / connection buffers]
  TCP --> Loop
  Loop --> Parse[HTTP parser hoặc JSON Lines framing]
  Parse --> Queue[Hàng đợi công việc có giới hạn]
  Queue --> Pool[Worker pool cố định]
  Pool --> Dispatch[Dispatcher / validation / authentication]
  Dispatch --> Services[Account / event / friendship / invitation / activity]
  Services --> DB[(SQLite)]
  Pool --> Done[Completion queue + wakeup pipe]
  Done --> Loop
  Loop --> Output[Output queue / partial send]
```

Quyền sở hữu:

- Chỉ I/O thread accept/read/write/close socket và quản lý connection.
- Với TCP hiện tại, worker nhận bản sao của dòng hoàn chỉnh, parse JSON, chạy service và trả response. HTTP sẽ cần parser riêng để tách header và body.
- Completion mang connection ID + generation; bỏ kết quả nếu client đã ngắt hoặc descriptor được tái sử dụng.
- Một công việc đang chạy cho mỗi connection; giữ thứ tự các JSON Lines nhận chung một lần. Các connection khác xử lý song song.
- Mỗi worker có SQLite connection riêng. Transaction ghi ngắn; dùng WAL, busy timeout và giới hạn chờ. Không giả định SQLite cho nhiều writer cùng ghi đồng thời.
- Hash mật khẩu, truy vấn DB và đọc file đĩa không được chặn vòng poll. Static files đọc từng khối qua worker; queue output có giới hạn.

Lựa chọn này ưu tiên dễ giải thích, đo tải và chạy được trên cả máy Mac hiện tại lẫn Linux. Không đặt mục tiêu số client cực lớn khi chưa có kết quả benchmark.

## 3. Công nghệ và tổ chức mã

| Thành phần | Lựa chọn dự kiến | Lý do |
|---|---|---|
| Ngôn ngữ/build | C11, CMake, Clang/GCC | Build và kiểm tra chéo hai nền tảng |
| Socket | POSIX sockets + poll + pthreads | Tự cài đặt vòng I/O và concurrency |
| JSON | json-c 0.16+ | Thư viện đã có sẵn trong môi trường phát triển, có kiểm tra UTF-8 |
| HTTP parser | llhttp, dùng mã C của release cố định | Parse request bị chia nhỏ, xử lý HTTP framing |
| Dữ liệu | SQLite | Transaction, ràng buộc quan hệ và import dữ liệu cũ |
| Mật mã | OpenSSL | CSPRNG, scrypt và so sánh hằng thời gian |
| Kiểm tra | CTest, Node integration runner, Python load client | Kiểm tra C, tương thích web và tải socket |

CMake liên kết thư viện đã cài trên máy. Ghim bản dùng cho nghiệm thu khi bổ sung CI.

```text
server-c/                         # cấu trúc mục tiêu khi đủ các services
  CMakeLists.txt
  include/evently/
  src/
    main.c                 # config, startup, shutdown
    net/{loop,connection,buffer,workers}.c
    transport/{http,jsonl,static}.c
    core/{dispatch,validation,response}.c
    services/{accounts,sessions,events,friends,invitations,activity}.c
    storage/{database,migrations,import_json}.c
    security/{password,random}.c
  migrations/001_initial.sql
  tests/{unit,integration,load}/
  tools/tcp_client.c
```

Bản hiện tại chạy TCP trong vòng `poll()` với worker pool sẵn có. HTTP dùng llhttp và một nhóm worker riêng để phục vụ API và stream file. Cả hai dùng chung dispatcher và SQLite. CMake tạo hai binary `evently-server` và `evently-tcp`.

## 4. Hợp đồng API cần giữ

HTTP dùng `POST /api` với body `{action,payload}` và session từ `Authorization: Bearer <token>`. Có thể nhận `token` trong body HTTP để tương thích với bản Node. Client TCP gửi `token` cùng `id`, `action` và `payload`.

- Thành công: `{ok:true,data:...}`.
- Thất bại: `{ok:false,error:"..."}` kèm HTTP status phù hợp.
- TCP: request `{id,action,payload,token}\n`, response thêm cùng `id` và kết thúc bằng `\n`.
- Nếu parse lỗi trước khi đọc được ID, trả `id:null`. Nếu ID hợp lệ nhưng nghiệp vụ lỗi, giữ ID đó để client ghép response.
- HTTP/TCP gọi cùng dispatcher, không viết hai bản logic nghiệp vụ.

| Nhóm | Các action phải hỗ trợ |
|---|---|
| Tài khoản | register, login, logout, me, profile-update |
| Kết nối | users, friends, friend-requests, friend-request, friend-respond, friend-remove |
| Sự kiện | public-events, events, event-create, event-update, event-delete |
| Lời mời | invite, invitation-respond, inbox |
| Yêu cầu tham gia | join-request, join-requests, join-respond |
| Nhật ký | activity |

Response phải giữ các trường frontend cần: ownerName, joined, invitation, request, attendeeCount, category, area, cover, bio và các object user/event lồng trong lời mời.
Không copy nguyên hành vi sai chỉ vì đang tồn tại trong server Node.

HTTP/static:

- GET/HEAD, đúng MIME cho HTML/CSS/JS/SVG/ảnh/font/MP4; `/` trả index.html.
- Range đơn cho video: 200/206/416, Content-Length, Content-Range, Accept-Ranges; HEAD không gửi body.
- Canonicalize URL/path, giới hạn static root; chặn traversal và symlink thoát ra ngoài root.
- Giữ các request OPTIONS cần thiết; same-origin là mặc định, CORS khác origin chỉ theo cấu hình.
- Bản đầu có thể dùng `Connection: close` sau mỗi HTTP response; phải parse framing chính xác và không mất phần body. TCP giữ kết nối lâu dài.

## 5. Xử lý truyền dòng và I/O

Mỗi connection có input buffer, output queue, write offset, parser state, deadline và connection generation.

1. `recv()` chỉ thêm byte vào buffer; không giả định một recv là một request.
2. JSON Lines: giữ dòng chưa đủ, xử lý nhiều dòng gộp; hỗ trợ LF/CRLF; chỉ parse khi đủ dòng UTF-8.
3. HTTP: đưa từng phần byte vào llhttp; tích lũy URL/headers/body theo callback, validate khi đủ message.
4. `send()` có thể chỉ ghi một phần; lưu offset, chỉ đăng ký POLLOUT khi có dữ liệu chờ.
5. Xử lý EINTR, EAGAIN/EWOULDBLOCK, EOF, half-close, reset, POLLERR/POLLHUP và SIGPIPE theo nền tảng.
6. Giới hạn bytes/messages mỗi lượt để một client không chiếm vòng lặp.
7. Backpressure: dừng đọc khi queue đầy; tiếp tục khi queue giảm. Đóng client vượt giới hạn hoặc chờ quá lâu.
8. Shutdown: ngừng accept, drain công việc trong thời hạn, đóng DB/socket và thu hồi buffer.

Giới hạn khởi điểm, có thể điều chỉnh sau đo tải: 64 KiB/JSON message, 16 KiB HTTP headers, 64 KiB API body, 256 KiB queued output/client; timeout nhận request 10 giây và idle 60 giây. Không áp giới hạn queue lên tổng kích thước file video: phải stream theo khối.

## 6. Dữ liệu và nhập dữ liệu hiện tại

Bảng dự kiến:

- users: id, name, email unique, password scheme/params, salt/hash, bio, created_at.
- sessions: token digest, user_id, expires_at_ms.
- friendships: hai user ID chuẩn hóa, unique pair.
- friend_requests: from/to, trạng thái và thời điểm; không cho tự kết bạn, không trùng pending theo cặp vô hướng.
- events: owner, title, description, location, starts_at, visibility, category, area, cover, created_at.
- event_attendees: event_id/user_id unique.
- invitations: event, sender, recipient, status, timestamps.
- join_requests: event, requester, status, timestamps; partial unique index cho pending.
- activity_logs: actor, action, detail JSON, timestamp; không lưu password/token.

Các thay đổi nghiệp vụ và log thành công nằm trong cùng transaction. Ràng buộc FOREIGN KEY, UNIQUE và CHECK được kiểm tra cả khi race; prepared statements cho dữ liệu đầu vào.

Import `data.json`:

- Chạy offline trên bản sao, không ghi đè data.json hoặc DB đã có dữ liệu.
- Validate tham chiếu/ID/field, tạo báo cáo lỗi; import trong một transaction vào DB mới.
- Giữ ID, cover, quan hệ bạn bè, trạng thái lời mời, lịch sử, thời gian và marker demo.
- Đổi danh sách attendees thành bảng quan hệ, giữ các cạnh không trùng.
- Session cũ chỉ nhập nếu còn hạn; đổi token thô sang digest, giữ expires theo milliseconds.
- Mật khẩu Node hiện là `scrypt(password, saltHexText, 64)`: phải dùng chính chuỗi salt hex làm salt bytes, không decode hex salt. Xác nhận tham số bằng fixture tạo từ Node trước khi import; mặc định Node hiện tại dự kiến N=16384, r=8, p=1, keylen=64.
- So sánh hash hằng thời gian; tạo token/UUID bằng CSPRNG.
- Sau import, kiểm tra số dòng, toàn vẹn FK và đăng nhập bằng tài khoản thử có hash cũ. Không công bố mật khẩu/hash/token thật trong output.

## 7. Quy tắc nghiệp vụ cần sửa khi chuyển sang C

- Validate đầy đủ trước khi tạo event; yêu cầu lỗi không được để lại event dở dang.
- Private: chủ sự kiện, người được mời hoặc đã tham gia được xem; không mở toàn bộ event riêng tư chỉ vì là bạn bè. Đây là thay đổi cần ghi rõ trong test/spec.
- Chỉ chủ được sửa/xóa/mời/duyệt join; chỉ người nhận được trả lời lời mời.
- Chỉ mời bạn bè, không mời người đã tham gia, không tạo trùng lời mời đang chờ.
- Pending chỉ được chuyển trạng thái một lần; gửi lại sau khi bị từ chối phải có quy tắc rõ và test.
- Duyệt đồng thời không tạo trùng attendee; yêu cầu private, event đã qua, user không tồn tại phải bị từ chối phù hợp.
- Xóa event dọn attendee/invitation/join request trong một transaction; giữ audit record không tham chiếu FK bắt buộc tới event đã xóa.
- Chuẩn hóa email, validate độ dài và UTF-8; field limits khớp frontend. Lưu thời gian UTC và giữ hiển thị giờ Việt Nam tại client.

### Lỗi nghiệp vụ đã sửa trên bản Node

Các trường hợp dưới đây được tái hiện với tài khoản và sự kiện tạo trong file tạm, sau đó được kiểm thử hồi quy qua HTTP.

| Hành vi đã tái hiện | Điều kiện để đóng mục |
|---|---|
| Bạn bè của chủ sự kiện thấy sự kiện riêng tư trước khi có lời mời. | Kiểm tra tài khoản bạn bè chỉ thấy sự kiện riêng tư khi được mời hoặc đã tham gia. |
| Chủ sự kiện nhập thiếu trường bắt buộc, API trả lỗi nhưng bản ghi dở dang vẫn xuất hiện trong danh sách. | Kiểm tra danh sách và dữ liệu lưu giữ nguyên sau yêu cầu tạo thất bại. |
| Người nhận chấp nhận rồi từ chối cùng một lời mời. Trạng thái chuyển thành `declined` nhưng người đó vẫn nằm trong danh sách tham dự. | Chỉ cho xử lý lời mời ở trạng thái `pending`. |
| Hai người gửi yêu cầu kết bạn ngược chiều rồi cùng chấp nhận, tạo hai bản ghi bạn bè. | Chỉ cho một yêu cầu đang chờ hoặc một quan hệ bạn bè trên mỗi cặp tài khoản. |
| Người tham dự gửi lại sau khi bị từ chối. Chủ sự kiện thấy yêu cầu mới, còn danh sách của người gửi vẫn báo `declined`. | Đọc trạng thái yêu cầu mới nhất và hiển thị `pending` sau khi gửi lại. |

## 8. Các milestone triển khai

| Mốc | Đã xác nhận | Còn thiếu để nghiệm thu |
|---|---|---|
| M0 — Hợp đồng | Có phản hồi TCP và fixture hash scrypt tạo từ Node | Schema request/response theo từng action, kiểm thử đối chiếu HTTP/TCP, quy tắc lời mời riêng tư |
| M1 — Socket | CMake, `poll()`, worker pool, CLI. Đã test chia/gộp dòng, client đọc chậm và ngắt kết nối trên macOS | Kiểm thử ép `send()` ghi thiếu hoặc trả `EAGAIN`, kiểm tra trên Linux |
| M2 — Dữ liệu và tài khoản | SQLite, đăng ký/đăng nhập/hồ sơ/đăng xuất. Đã test trùng email đồng thời, phiên hết hạn, khởi động lại và đăng nhập bằng hash mẫu từ Node | Import đầy đủ từ JSON, giữ dữ liệu và các phiên còn hạn, báo cáo tính toàn vẹn sau import |
| M3 — Sự kiện và bạn bè | CRUD, danh sách công khai/thành viên, sáu action kết bạn, kiểm thử gửi yêu cầu ngược chiều | Nguồn dữ liệu ảnh bìa cho bản C |
| M4 — Tham gia, lời mời và nhật ký | Có yêu cầu tham gia, mời trực tiếp, hộp thư, `activity`, chi tiết nhật ký và kiểm thử TCP với ba tài khoản | Đối chiếu đầy đủ response và hành vi của toàn bộ action qua HTTP |
| M5 — HTTP và web | Server C phục vụ `public/`, `POST /api`, HEAD và Range. Đã thử tạo/sửa sự kiện và duyệt tham gia qua hai giao thức trên cùng SQLite. | Kiểm thử toàn bộ hành trình trong trình duyệt thật |
| M6 — Độ bền và tải | ASan/UBSan qua kiểm thử. Line coverage toàn CTest 90,71%, unit nghiệp vụ/JSON/SQLite 92,54%. Đã chạy tải đọc hỗn hợp với 100 client trong 60 giây khi tắt ghi nhật ký giao tiếp. | Fuzz, tải ghi và truyền video, đo trên Linux, kiểm thử timeout và hoàn tất công việc đang chờ khi shutdown |
| M7 — Chuyển mặc định | Node mặc định, bản C chạy thử riêng. Đã đối chiếu 17 hạng mục trong rubric được cung cấp. | Chạy CI Linux/macOS, thử import và quy trình quay về Node |

Không chuyển mặc định trước M6. Trong phát triển dùng HTTP 3001, TCP 4001 và DB tạm; Node tiếp tục ở 3000/4000. Không để hai server cùng ghi một nguồn dữ liệu.

## 9. Kiểm tra và tiêu chí nghiệm thu

- Unit: buffer ownership, framing, validation, permissions, scrypt compatibility, repository, state transitions.
- Integration: cùng fixture gọi cả HTTP và TCP, kiểm tra cùng dữ liệu/status; chạy lại tests web hiện tại bằng base URL cấu hình được thay vì require trực tiếp server.js.
- Frontend: đăng ký/login/logout; tạo-sửa-xóa event; kết bạn/chấp nhận/từ chối/hủy; mời/nhận/tham gia/duyệt; nhật ký và profile.
- Framing: chia request từng byte, cắt giữa ký tự tiếng Việt, gộp nhiều request, dòng quá dài, JSON hỏng, thiếu LF, output chậm và ngắt giữa response.
- HTTP: header/body bị cắt, Content-Length xung đột Transfer-Encoding, URL mã hóa, traversal, HEAD/Range, malformed request.
- Đồng thời: đăng ký cùng email, request kết bạn ngược chiều, duyệt join hai lần, xóa event khi người khác tham gia.
- Tải: thử 10/50/100/200 TCP client; phân biệt kết nối idle và client đang request; có churn và slow clients. Đo p50/p95/p99, throughput, lỗi, CPU, RSS, số fd, thời gian chờ queue/DB; ghi cấu hình máy và workload.
- Đề xuất bài chạy 100 client hoạt động trong 10 phút. Đây là mục tiêu kiểm tra, chưa phải cam kết hiệu năng; ngưỡng latency chốt sau baseline M1.
- Kiểm tra line coverage >90% cho mã C do dự án viết. Báo cáo hiển thị từng file của server và client TCP, đồng thời có chế độ đo unit test riêng. [Lệnh chạy và kết quả](huong-dan-kiem-thu.md#đo-coverage-mã-c)
- ASan/UBSan không báo lỗi trên kịch bản đã chạy; kiểm tra leak phù hợp Linux/macOS; test không thay data.json thật.
- Rubric trong ảnh có 17 hạng mục với tổng trọng số 20 điểm. [Hướng dẫn kiểm thử](huong-dan-kiem-thu.md) đối chiếu từng mục với kết quả mong đợi và đưa ra kịch bản giao nhận giữa HTTP và TCP.

## 10. Tham khảo kỹ thuật

- llhttp: https://llhttp.org/ — parser incremental và callbacks, dùng chế độ strict.
- SQLite WAL: https://www.sqlite.org/wal.html — đọc/ghi và checkpoint.
- SQLite isolation: https://www.sqlite.org/isolation.html — transaction và giới hạn một writer.
- OpenSSL: cần xác nhận EVP_PBE_scrypt, CSPRNG và constant-time API theo phiên bản ghim ở M0.

Bước triển khai kế tiếp là kiểm thử các hành trình trong trình duyệt thật, sau đó chạy kiểm tra tải và nhập thử dữ liệu trước khi chuyển máy chủ mặc định.
