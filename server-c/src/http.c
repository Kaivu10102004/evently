#ifdef __APPLE__
#define _DARWIN_C_SOURCE
#endif

#include "http.h"

#include "database.h"
#include "exchanges.h"
#include "jsonl.h"
#include "web_trace.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <inttypes.h>
#include <json-c/json.h>
#include <llhttp.h>
#include <poll.h>
#include <pthread.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum { HTTP_WORKERS = 8, HEADER_LIMIT = 16 * 1024, IO_CHUNK = 8192, IO_TIMEOUT = 10 };

struct http_worker {
    struct http_server *server;
    sqlite3 *db;
    pthread_t thread;
};

struct http_server {
    int listener;
    int root;
    atomic_bool stopping;
    bool trace_web;
    bool log_exchanges;
    size_t running;
    struct http_worker workers[HTTP_WORKERS];
};

struct transfer {
    const struct http_server *server;
    int fd;
    time_t deadline;
};

struct request {
    char url[4096];
    char field[128];
    char value[8192];
    char authorization[160];
    char range[160];
    char body[EVENTLY_LINE_LIMIT];
    size_t url_size;
    size_t field_size;
    size_t value_size;
    size_t body_size;
    bool auth_seen;
    bool range_seen;
    bool headers_complete;
    bool complete;
    int error;
};

static bool nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

static time_t seconds(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec;
}

static bool wait_ready(const struct transfer *io, short events)
{
    struct pollfd descriptor = {.fd = io->fd, .events = events};
    while (!atomic_load(&io->server->stopping) && seconds() < io->deadline) {
        int status = poll(&descriptor, 1, 250);
        if (status > 0)
            return (descriptor.revents & (events | POLLHUP)) != 0;
        if (status < 0 && errno != EINTR)
            return false;
    }
    return false;
}

static bool write_all(const struct transfer *io, const char *data, size_t size)
{
    while (size && wait_ready(io, POLLOUT)) {
        ssize_t sent = send(io->fd, data, size > IO_CHUNK ? IO_CHUNK : size, 0);
        if (sent > 0) {
            data += sent;
            size -= (size_t)sent;
        } else if (sent == 0 || (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)) {
            return false;
        }
    }
    return size == 0;
}

static const char *reason(int status)
{
    switch (status) {
    case 200: return "OK";
    case 204: return "No Content";
    case 206: return "Partial Content";
    case 400: return "Bad Request";
    case 401: return "Unauthorized";
    case 403: return "Forbidden";
    case 404: return "Not Found";
    case 405: return "Method Not Allowed";
    case 408: return "Request Timeout";
    case 413: return "Content Too Large";
    case 416: return "Range Not Satisfiable";
    case 417: return "Expectation Failed";
    case 431: return "Request Header Fields Too Large";
    default: return "Internal Server Error";
    }
}

static bool write_headers(const struct transfer *io, int status, const char *type,
                          uintmax_t length, const char *extra)
{
    char header[1024];
    char length_header[64] = "";
    if (status != 204)
        snprintf(length_header, sizeof(length_header), "Content-Length: %" PRIuMAX "\r\n", length);
    int count = snprintf(header, sizeof(header),
        "HTTP/1.1 %d %s\r\nConnection: close\r\n%s"
        "Content-Type: %s\r\nCache-Control: no-cache\r\nX-Content-Type-Options: nosniff\r\n%s\r\n",
        status, reason(status), length_header, type, extra ? extra : "");
    return count > 0 && (size_t)count < sizeof(header) && write_all(io, header, (size_t)count);
}

struct json_write {
    int status;
    bool sent;
};

static struct json_write write_json(const struct transfer *io, int status, struct json_object *response,
                       const char *extra, bool head)
{
    static const char fallback[] = "{\"ok\":false,\"error\":\"Lỗi máy chủ.\"}";
    size_t length = 0;
    const char *text = response
        ? json_object_to_json_string_length(response, JSON_C_TO_STRING_NOSLASHESCAPE, &length)
        : NULL;
    if (!text || length >= EVENTLY_OUTPUT_LIMIT) {
        text = fallback;
        length = sizeof(fallback) - 1;
        status = 500;
    }
    bool sent = write_headers(io, status, "application/json; charset=utf-8", length, extra)
        && (head || write_all(io, text, length));
    json_object_put(response);
    return (struct json_write){.status = status, .sent = sent};
}

static void error_json(const struct transfer *io, int status, const char *message,
                       const char *extra, bool head)
{
    struct json_object *response = jsonl_error(message);
    if (response)
        json_object_object_del(response, "id");
    write_json(io, status, response, extra, head);
}

static int append(struct request *request, char *output, size_t *used, size_t limit,
                  const char *input, size_t length, int error)
{
    if (length > limit - *used) {
        request->error = error;
        return HPE_USER;
    }
    memcpy(output + *used, input, length);
    *used += length;
    return 0;
}

static int on_url(llhttp_t *parser, const char *input, size_t length)
{
    struct request *r = parser->data;
    return append(r, r->url, &r->url_size, sizeof(r->url) - 1, input, length, 431);
}

static int on_field(llhttp_t *parser, const char *input, size_t length)
{
    struct request *r = parser->data;
    return append(r, r->field, &r->field_size, sizeof(r->field) - 1, input, length, 431);
}

static int on_value(llhttp_t *parser, const char *input, size_t length)
{
    struct request *r = parser->data;
    return append(r, r->value, &r->value_size, sizeof(r->value) - 1, input, length, 431);
}

static int on_value_complete(llhttp_t *parser)
{
    struct request *r = parser->data;
    r->field[r->field_size] = '\0';
    while (r->value_size && (r->value[r->value_size - 1] == ' ' || r->value[r->value_size - 1] == '\t'))
        --r->value_size;
    r->value[r->value_size] = '\0';
    if (!strcasecmp(r->field, "expect") && !r->headers_complete) {
        r->error = 417;
        return HPE_USER;
    }
    char *destination = NULL;
    size_t capacity = 0;
    bool *seen = NULL;
    if (!strcasecmp(r->field, "authorization")) {
        destination = r->authorization;
        capacity = sizeof(r->authorization);
        seen = &r->auth_seen;
    } else if (!strcasecmp(r->field, "range")) {
        destination = r->range;
        capacity = sizeof(r->range);
        seen = &r->range_seen;
    }
    if (seen) {
        if (*seen || r->headers_complete || r->value_size >= capacity) {
            r->error = r->value_size >= capacity ? 431 : 400;
            return HPE_USER;
        }
        *seen = true;
        memcpy(destination, r->value, r->value_size + 1);
    }
    r->field_size = r->value_size = 0;
    return 0;
}

static int on_headers_complete(llhttp_t *parser)
{
    struct request *r = parser->data;
    if (parser->content_length > sizeof(r->body)) {
        r->error = 413;
        return -1;
    }
    r->headers_complete = true;
    return HPE_PAUSED;
}

static int on_body(llhttp_t *parser, const char *input, size_t length)
{
    struct request *r = parser->data;
    return append(r, r->body, &r->body_size, sizeof(r->body), input, length, 413);
}

static int on_complete(llhttp_t *parser)
{
    struct request *r = parser->data;
    r->complete = true;
    return HPE_PAUSED;
}

static bool read_request(const struct transfer *io, struct request *r, llhttp_method_t *method)
{
    const llhttp_settings_t callbacks = {
        .on_url = on_url, .on_header_field = on_field, .on_header_value = on_value,
        .on_header_value_complete = on_value_complete, .on_headers_complete = on_headers_complete,
        .on_body = on_body, .on_message_complete = on_complete
    };
    llhttp_t parser;
    llhttp_init(&parser, HTTP_REQUEST, &callbacks);
    parser.data = r;
    size_t header_bytes = 0;
    size_t received = 0;
    char buffer[IO_CHUNK];

    while (wait_ready(io, POLLIN)) {
        ssize_t size = recv(io->fd, buffer, sizeof(buffer), 0);
        if (size < 0 && (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR))
            continue;
        if (size <= 0) {
            r->error = received ? 400 : 0;
            return false;
        }
        received += (size_t)size;
        const char *start = buffer;
        bool in_headers = !r->headers_complete;
        llhttp_errno_t status = llhttp_execute(&parser, start, (size_t)size);
        if (in_headers) {
            if (status == HPE_PAUSED && r->headers_complete) {
                start = llhttp_get_error_pos(&parser);
                header_bytes += (size_t)(start - buffer);
            } else {
                header_bytes += (size_t)size;
            }
            if (header_bytes > HEADER_LIMIT) {
                r->error = 431;
                return false;
            }
            if (status == HPE_PAUSED && r->headers_complete) {
                llhttp_resume(&parser);
                status = llhttp_execute(&parser, start, (size_t)(buffer + size - start));
            }
        }
        if (status == HPE_PAUSED && r->complete) {
            *method = llhttp_get_method(&parser);
            return true;
        }
        if (status != HPE_OK || received > HEADER_LIMIT + 2 * EVENTLY_LINE_LIMIT) {
            if (!r->error)
                r->error = status == HPE_OK ? 413 : 400;
            return false;
        }
    }
    r->error = received ? 408 : 0;
    return false;
}

static int hex_value(unsigned char ch)
{
    if (ch >= '0' && ch <= '9')
        return ch - '0';
    if (ch >= 'a' && ch <= 'f')
        return ch - 'a' + 10;
    if (ch >= 'A' && ch <= 'F')
        return ch - 'A' + 10;
    return -1;
}

static bool decode_path(char *path)
{
    char *out = path;
    for (const char *in = path; *in && *in != '?'; ++in) {
        int ch = (unsigned char)*in;
        if (ch == '%') {
            if (!in[1] || !in[2])
                return false;
            int high = hex_value((unsigned char)in[1]);
            int low = hex_value((unsigned char)in[2]);
            if (high < 0 || low < 0)
                return false;
            ch = 16 * high + low;
            in += 2;
        }
        if (ch < 32 || ch == 127 || ch == '\\')
            return false;
        *out++ = (char)ch;
    }
    *out = '\0';
    return path[0] == '/';
}

static const char *mime(const char *path)
{
    static const struct { const char *extension; const char *type; } types[] = {
        {".html", "text/html; charset=utf-8"}, {".css", "text/css; charset=utf-8"},
        {".js", "text/javascript; charset=utf-8"}, {".svg", "image/svg+xml"},
        {".jpg", "image/jpeg"}, {".png", "image/png"}, {".webp", "image/webp"},
        {".mp4", "video/mp4"}, {".ttf", "font/ttf"}, {".woff2", "font/woff2"},
        {".txt", "text/plain; charset=utf-8"}
    };
    const char *suffix = strrchr(path, '.');
    for (size_t i = 0; suffix && i < sizeof(types) / sizeof(*types); ++i)
        if (!strcasecmp(suffix, types[i].extension))
            return types[i].type;
    return "application/octet-stream";
}

static int open_static(int root, char *path)
{
    if (!*path)
        return openat(root, "index.html", O_RDONLY | O_NOFOLLOW | O_NONBLOCK);
    int directory = dup(root);
    if (directory < 0)
        return -1;
    char *part = path;
    for (;;) {
        char *separator = strchr(part, '/');
        if (separator)
            *separator = '\0';
        if (!*part || !strcmp(part, ".") || !strcmp(part, "..")) {
            close(directory);
            return -1;
        }
        int flags = O_RDONLY | O_NOFOLLOW | O_NONBLOCK | (separator ? O_DIRECTORY : 0);
        int next = openat(directory, part, flags);
        close(directory);
        if (!separator || next < 0)
            return next;
        directory = next;
        part = separator + 1;
    }
}

static bool range_number(const char *from, const char *to, uintmax_t *value)
{
    if (from == to)
        return false;
    *value = 0;
    while (from < to) {
        unsigned char ch = (unsigned char)*from++;
        if (ch < '0' || ch > '9' || *value > (UINTMAX_MAX - (ch - '0')) / 10)
            return false;
        *value = *value * 10 + ch - '0';
    }
    return true;
}

static bool byte_range(const char *value, uintmax_t total, uintmax_t *start, uintmax_t *end)
{
    if (strncmp(value, "bytes=", 6) || !total)
        return false;
    const char *first = value + 6;
    const char *dash = strchr(first, '-');
    const char *last = first + strlen(first);
    if (!dash)
        return false;
    if (dash == first) {
        uintmax_t suffix;
        if (!range_number(dash + 1, last, &suffix) || suffix == 0)
            return false;
        *start = suffix >= total ? 0 : total - suffix;
        return true;
    }
    if (!range_number(first, dash, start) || *start >= total)
        return false;
    if (dash + 1 == last)
        return true;
    if (!range_number(dash + 1, last, end) || *end < *start)
        return false;
    if (*end >= total)
        *end = total - 1;
    return true;
}

static void serve_static(const struct transfer *io, struct request *r, bool head)
{
    const char *type = r->url[1] ? mime(r->url) : "text/html; charset=utf-8";
    int file = open_static(io->server->root, r->url + 1);
    struct stat info;
    if (file < 0 || fstat(file, &info) < 0 || !S_ISREG(info.st_mode) || info.st_size < 0) {
        if (file >= 0)
            close(file);
        error_json(io, 404, "Không tìm thấy tài nguyên.", NULL, head);
        return;
    }
    uintmax_t total = (uintmax_t)info.st_size;
    uintmax_t start = 0;
    uintmax_t end = total ? total - 1 : 0;
    char extra[192] = "Accept-Ranges: bytes\r\n";
    int status = 200;
    if (r->range_seen) {
        if (!byte_range(r->range, total, &start, &end)) {
            snprintf(extra, sizeof(extra), "Accept-Ranges: bytes\r\nContent-Range: bytes */%" PRIuMAX "\r\n", total);
            write_headers(io, 416, type, 0, extra);
            close(file);
            return;
        }
        status = 206;
        snprintf(extra, sizeof(extra),
            "Accept-Ranges: bytes\r\nContent-Range: bytes %" PRIuMAX "-%" PRIuMAX "/%" PRIuMAX "\r\n",
            start, end, total);
    }
    uintmax_t remaining = total ? end - start + 1 : 0;
    if (write_headers(io, status, type, remaining, extra) && !head) {
        char buffer[IO_CHUNK];
        while (remaining) {
            size_t amount = remaining > sizeof(buffer) ? sizeof(buffer) : (size_t)remaining;
            ssize_t size = pread(file, buffer, amount, (off_t)start);
            if (size < 0 && errno == EINTR)
                continue;
            if (size <= 0 || !write_all(io, buffer, (size_t)size))
                break;
            start += (size_t)size;
            remaining -= (size_t)size;
        }
    }
    close(file);
}

static void serve_client(const struct http_worker *worker, int fd, const struct sockaddr_in *address)
{
    struct transfer io = {.server = worker->server, .fd = fd, .deadline = seconds() + IO_TIMEOUT};
    struct request r = {0};
    llhttp_method_t method;
    bool valid = read_request(&io, &r, &method);
    io.deadline = seconds() + IO_TIMEOUT;
    if (!valid) {
        if (r.error)
            error_json(&io, r.error, "Yêu cầu HTTP không hợp lệ hoặc vượt quá giới hạn.", NULL, false);
        return;
    }

    bool head = method == HTTP_HEAD;
    if (!decode_path(r.url)) {
        error_json(&io, 400, "Đường dẫn không hợp lệ.", NULL, head);
    } else if (method == HTTP_OPTIONS) {
        write_headers(&io, 204, "text/plain", 0, "Allow: GET, HEAD, POST, OPTIONS\r\n");
    } else if (!strcmp(r.url, "/api")) {
        if (method != HTTP_POST) {
            error_json(&io, 405, "API yêu cầu POST.", "Allow: POST, OPTIONS\r\n", head);
            return;
        }
        const char *bearer = NULL;
        if (r.auth_seen)
            bearer = !strncasecmp(r.authorization, "Bearer ", 7) ? r.authorization + 7 : "";
        int status;
        bool logging = worker->server->log_exchanges;
        bool watching = worker->server->trace_web;
        int64_t started = logging ? exchange_time_ms() : 0;
        struct response_metadata metadata;
        struct json_object *response = api_respond(worker->db, r.body, r.body_size, bearer, &status,
                                                   logging || watching ? &metadata : NULL);
        io.deadline = seconds() + IO_TIMEOUT;
        struct json_write result = write_json(&io, status, response, NULL, false);
        if (watching)
            web_trace_record(metadata.action, result.status, result.sent);
        if (logging) {
            struct exchange_peer peer;
            exchange_peer_init(&peer, address);
            peer.request_number = 1;
            exchange_record(worker->db, &peer, &metadata, result.status < 400,
                            result.status, result.sent, started);
        }
    } else if (method == HTTP_GET || head) {
        serve_static(&io, &r, head);
    } else {
        error_json(&io, 405, "Phương thức không được hỗ trợ.", "Allow: GET, HEAD, OPTIONS\r\n", false);
    }
}

static void *run(void *context)
{
    struct http_worker *worker = context;
    struct http_server *server = worker->server;
    while (!atomic_load(&server->stopping)) {
        struct transfer listen_io = {.server = server, .fd = server->listener, .deadline = seconds() + 1};
        if (!wait_ready(&listen_io, POLLIN))
            continue;
        struct sockaddr_in address = {0};
        socklen_t size = sizeof(address);
        int fd = accept(server->listener, (struct sockaddr *)&address, &size);
        if (fd >= 0) {
            if (nonblocking(fd))
                serve_client(worker, fd, &address);
            close(fd);
        }
    }
    return NULL;
}

struct http_server *http_start(const char *database, const char *public_dir, unsigned short *port,
                               bool trace_web, bool log_exchanges)
{
    struct http_server *server = calloc(1, sizeof(*server));
    if (!server)
        return NULL;
    atomic_init(&server->stopping, false);
    server->trace_web = trace_web;
    server->log_exchanges = log_exchanges;
    server->root = open(public_dir, O_RDONLY | O_DIRECTORY);
    server->listener = socket(AF_INET, SOCK_STREAM, 0);
    struct sockaddr_in address = {
        .sin_family = AF_INET, .sin_port = htons(*port),
        .sin_addr = {.s_addr = inet_addr("127.0.0.1")}
    };
    socklen_t size = sizeof(address);
    int reuse = 1;
    if (server->root < 0 || server->listener < 0 || !nonblocking(server->listener)
        || setsockopt(server->listener, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) < 0
        || bind(server->listener, (struct sockaddr *)&address, size) < 0
        || listen(server->listener, 64) < 0
        || getsockname(server->listener, (struct sockaddr *)&address, &size) < 0) {
        http_stop(server);
        return NULL;
    }
    *port = ntohs(address.sin_port);
    for (size_t i = 0; i < HTTP_WORKERS; ++i) {
        struct http_worker *worker = &server->workers[i];
        worker->server = server;
        worker->db = database_open(database);
        if (!worker->db || pthread_create(&worker->thread, NULL, run, worker) != 0) {
            sqlite3_close(worker->db);
            http_stop(server);
            return NULL;
        }
        ++server->running;
    }
    return server;
}

void http_stop(struct http_server *server)
{
    if (!server)
        return;
    atomic_store(&server->stopping, true);
    for (size_t i = 0; i < server->running; ++i) {
        pthread_join(server->workers[i].thread, NULL);
        sqlite3_close(server->workers[i].db);
    }
    if (server->listener >= 0)
        close(server->listener);
    if (server->root >= 0)
        close(server->root);
    free(server);
}
