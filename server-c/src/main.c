#include "jsonl.h"
#include "http.h"
#include "exchanges.h"
#include "web_trace.h"
#include "workers.h"

#include <arpa/inet.h>
#include <errno.h>
#include <fcntl.h>
#include <json-c/json.h>
#include <netinet/in.h>
#include <poll.h>
#include <signal.h>
#include <stdbool.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

enum {
    CLIENT_LIMIT = 128,
    INPUT_CAPACITY = EVENTLY_LINE_LIMIT + 2,
    IO_CHUNK = 16 * 1024,
    REQUEST_TIMEOUT = 10,
    IDLE_TIMEOUT = 60,
    NOTIFICATION_SLOT = CLIENT_LIMIT + 1,
    POLL_COUNT = NOTIFICATION_SLOT + 1
};

struct client {
    int fd;
    uint64_t generation;
    char input[INPUT_CAPACITY];
    size_t start;
    size_t end;
    size_t scan;
    struct json_object *response;
    const char *output;
    size_t output_length;
    size_t sent;
    time_t deadline;
    bool eof;
    bool working;
    bool close_after_write;
    bool watching;
    uint64_t trace_cursor;
    struct exchange_peer peer;
};

static volatile sig_atomic_t stopped;
static bool trace_web;
static bool log_exchanges;

static void stop(int signal_number)
{
    (void)signal_number;
    stopped = 1;
}

static time_t monotonic_seconds(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return now.tv_sec;
}

static bool nonblocking(int fd)
{
    int flags = fcntl(fd, F_GETFL);
    return flags >= 0 && fcntl(fd, F_SETFL, flags | O_NONBLOCK) == 0;
}

static void close_client(struct pollfd *descriptor, struct client **slot)
{
    if (!*slot)
        return;
    close((*slot)->fd);
    descriptor->fd = -1;
    json_object_put((*slot)->response);
    free(*slot);
    *slot = NULL;
}

static bool queue_response(struct client *client, struct json_object *response, time_t now)
{
    if (!response)
        return false;
    client->response = response;
    client->output = json_object_to_json_string_length(response, JSON_C_TO_STRING_NOSLASHESCAPE,
                                                        &client->output_length);
    /* Each request produces at most one bounded response. */
    if (!client->output || client->output_length >= EVENTLY_OUTPUT_LIMIT)
        return false;
    client->sent = 0;
    client->deadline = now + REQUEST_TIMEOUT;
    return true;
}

static bool prepare_response(struct workers *workers, int slot, struct client *client, time_t now)
{
    while (client->start < client->end) {
        const char *newline = memchr(client->input + client->scan, '\n',
                                     client->end - client->scan);
        if (!newline) {
            client->scan = client->end;
            size_t length = client->end - client->start;
            bool oversized = length > EVENTLY_LINE_LIMIT
                && (length > EVENTLY_LINE_LIMIT + 1 || client->input[client->end - 1] != '\r');
            if (oversized || client->eof) {
                const char *message = oversized
                    ? "Dòng JSON vượt quá 64 KiB." : "Dòng JSON thiếu ký tự xuống dòng.";
                client->close_after_write = true;
                return queue_response(client, jsonl_error(message), now);
            }
            return true;
        }

        const char *line = client->input + client->start;
        size_t length = (size_t)(newline - line);
        client->start = client->scan = (size_t)(newline - client->input) + 1;
        if (length && line[length - 1] == '\r')
            --length;
        if (length > EVENTLY_LINE_LIMIT) {
            client->close_after_write = true;
            return queue_response(client, jsonl_error("Dòng JSON vượt quá 64 KiB."), now);
        }
        size_t leading = 0;
        while (leading < length && (line[leading] == ' ' || line[leading] == '\t'))
            ++leading;
        if (length - leading == sizeof(WEB_WATCH_REQUEST) - 1
            && memcmp(line + leading, WEB_WATCH_REQUEST, sizeof(WEB_WATCH_REQUEST) - 1) == 0) {
            if (!trace_web) {
                client->close_after_write = true;
                return queue_response(client, jsonl_error("Bật --trace-web trên server để theo dõi."), now);
            }
            client->watching = true;
            client->trace_cursor = web_trace_cursor();
            return queue_response(client, json_tokener_parse(WEB_WATCH_READY), now);
        }
        if (leading < length) {
            if (log_exchanges)
                ++client->peer.request_number;
            if (!workers_submit(workers, slot, client->generation, line, length, &client->peer))
                return queue_response(client, jsonl_error("Máy chủ đang bận, vui lòng thử lại."), now);
            client->working = true;
            client->deadline = now + REQUEST_TIMEOUT;
            return true;
        }
    }

    client->start = client->end = client->scan = 0;
    client->deadline = now + IDLE_TIMEOUT;
    return !client->eof;
}

static bool receive_input(struct workers *workers, int slot, struct client *client, time_t now)
{
    if (client->end == INPUT_CAPACITY && client->start) {
        memmove(client->input, client->input + client->start, client->end - client->start);
        client->end -= client->start;
        client->scan -= client->start;
        client->start = 0;
    }

    size_t available = INPUT_CAPACITY - client->end;
    size_t amount = available < IO_CHUNK ? available : IO_CHUNK;
    ssize_t received = recv(client->fd, client->input + client->end, amount, 0);
    if (received < 0)
        return errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK;
    if (received == 0)
        client->eof = true;
    else {
        if (client->end == client->start)
            client->deadline = now + REQUEST_TIMEOUT;
        client->end += (size_t)received;
    }
    return prepare_response(workers, slot, client, now);
}

static bool send_output(struct workers *workers, int slot, struct client *client, time_t now)
{
    const char *bytes = "\n";
    size_t amount = 1;
    if (client->sent < client->output_length) {
        bytes = client->output + client->sent;
        amount = client->output_length - client->sent;
        if (amount > IO_CHUNK)
            amount = IO_CHUNK;
    }
    ssize_t sent = send(client->fd, bytes, amount, 0);
    if (sent < 0)
        return errno == EINTR || errno == EAGAIN || errno == EWOULDBLOCK;
    if (sent == 0)
        return false;
    client->sent += (size_t)sent;
    if (client->sent <= client->output_length)
        return true;

    json_object_put(client->response);
    client->response = NULL;
    client->deadline = now + REQUEST_TIMEOUT;
    if (client->watching)
        return true;
    return !client->close_after_write && prepare_response(workers, slot, client, now);
}

static bool accept_clients(int listener, struct client *clients[], uint64_t *generation, time_t now)
{
    for (int i = 1; i <= CLIENT_LIMIT; ++i) {
        if (clients[i])
            continue;
        struct sockaddr_in address = {0};
        socklen_t size = sizeof(address);
        int fd = accept(listener, (struct sockaddr *)&address, &size);
        if (fd < 0) {
            if (errno == EINTR || errno == ECONNABORTED)
                continue;
            if (errno == EAGAIN || errno == EWOULDBLOCK)
                return true;
            return false;
        }
        struct client *client = calloc(1, sizeof(*client));
        if (!client || !nonblocking(fd)) {
            free(client);
            close(fd);
            return false;
        }
        client->fd = fd;
        client->generation = ++*generation;
        client->deadline = now + IDLE_TIMEOUT;
        if (log_exchanges)
            exchange_peer_init(&client->peer, &address);
        clients[i] = client;
    }
    return true;
}

static void collect_responses(struct workers *workers, struct pollfd descriptors[],
                              struct client *clients[], time_t now)
{
    workers_clear_notifications(workers);
    struct completion completion;
    while (workers_take(workers, &completion)) {
        struct client *client = clients[completion.slot];
        if (!client || client->generation != completion.generation) {
            json_object_put(completion.response);
            continue;
        }
        client->working = false;
        if (!queue_response(client, completion.response, now))
            close_client(&descriptors[completion.slot], &clients[completion.slot]);
    }
}

static int serve(int listener, struct workers *workers)
{
    struct pollfd descriptors[POLL_COUNT] = {0};
    struct client *clients[CLIENT_LIMIT + 1] = {0};
    descriptors[NOTIFICATION_SLOT] = (struct pollfd){.fd = workers_poll_fd(workers), .events = POLLIN};
    uint64_t generation = 0;
    int result = EXIT_SUCCESS;

    while (!stopped) {
        bool available = false;
        int poll_timeout = 1000;
        for (int i = 1; i <= CLIENT_LIMIT; ++i) {
            struct client *client = clients[i];
            if (client && client->watching) {
                poll_timeout = 100;
                if (!client->response) {
                    struct json_object *next = web_trace_next(&client->trace_cursor);
                    if (next && !queue_response(client, next, monotonic_seconds())) {
                        close_client(&descriptors[i], &clients[i]);
                        client = NULL;
                    }
                }
            }
            if (!client)
                available = true;
            descriptors[i] = (struct pollfd){
                .fd = client && !client->working ? client->fd : -1,
                .events = client && client->response && !client->watching ? POLLOUT
                    : client && client->response ? POLLIN | POLLOUT : POLLIN
            };
        }
        descriptors[0] = (struct pollfd){.fd = available ? listener : -1, .events = POLLIN};
        if (poll(descriptors, POLL_COUNT, poll_timeout) < 0) {
            if (errno == EINTR)
                continue;
            perror("poll");
            result = EXIT_FAILURE;
            break;
        }

        time_t now = monotonic_seconds();
        for (int i = 1; i <= CLIENT_LIMIT; ++i) {
            struct client *client = clients[i];
            if (!client)
                continue;
            short events = descriptors[i].revents;
            bool idle_watch = client->watching && !client->response;
            bool alive = (idle_watch || now < client->deadline) && !(events & (POLLERR | POLLNVAL));
            if (client->watching && (events & (POLLIN | POLLHUP)))
                alive = false;
            else if (alive && client->response && (events & (POLLOUT | POLLHUP)))
                alive = send_output(workers, i, client, now);
            else if (alive && !client->response && (events & (POLLIN | POLLHUP)))
                alive = receive_input(workers, i, client, now);
            if (!alive)
                close_client(&descriptors[i], &clients[i]);
        }

        if (descriptors[NOTIFICATION_SLOT].revents & POLLIN)
            collect_responses(workers, descriptors, clients, now);
        short events = descriptors[0].revents;
        if (events & (POLLERR | POLLHUP | POLLNVAL)) {
            fprintf(stderr, "TCP listener unavailable\n");
            result = EXIT_FAILURE;
            break;
        }
        if ((events & POLLIN) && !accept_clients(listener, clients, &generation, now)) {
            perror("accept");
            result = EXIT_FAILURE;
            break;
        }
    }

    for (int i = 1; i <= CLIENT_LIMIT; ++i)
        close_client(&descriptors[i], &clients[i]);
    return result;
}

int main(int argc, char **argv)
{
    long port = 4001;
    long web_port = 3001;
    const char *path = "evently-dev.sqlite3";
    const char *web_root = "public";
    for (int index = 1; index < argc; ++index) {
        if (strcmp(argv[index], "--trace-web") == 0) {
            trace_web = true;
            continue;
        }
        if (strcmp(argv[index], "--log-exchanges") == 0) {
            log_exchanges = true;
            continue;
        }
        if (index + 1 < argc && strcmp(argv[index], "--db") == 0
            && argv[index + 1][0] && strcmp(argv[index + 1], ":memory:") != 0) {
            path = argv[++index];
            continue;
        }
        if (index + 1 < argc && strcmp(argv[index], "--public-dir") == 0) {
            web_root = argv[++index];
            continue;
        }
        bool tcp_option = strcmp(argv[index], "--tcp-port") == 0;
        bool http_option = strcmp(argv[index], "--http-port") == 0;
        if (index + 1 < argc && (tcp_option || http_option)) {
            char *end = NULL;
            long value = strtol(argv[index + 1], &end, 10);
            if (end != argv[index + 1] && !*end && value >= 0 && value <= 65535) {
                if (tcp_option)
                    port = value;
                else
                    web_port = value;
                ++index;
                continue;
            }
        }
        fprintf(stderr, "Usage: %s [--tcp-port 0-65535] [--http-port 0-65535]"
                        " [--db sqlite-path] [--public-dir directory] [--trace-web] [--log-exchanges]\n", argv[0]);
        return EXIT_FAILURE;
    }

    struct sigaction action = {.sa_handler = stop};
    sigemptyset(&action.sa_mask);
    if (sigaction(SIGINT, &action, NULL) < 0 || sigaction(SIGTERM, &action, NULL) < 0) {
        perror("sigaction");
        return EXIT_FAILURE;
    }
    action.sa_handler = SIG_IGN;
    if (sigaction(SIGPIPE, &action, NULL) < 0) {
        perror("sigaction");
        return EXIT_FAILURE;
    }

    int fd = socket(AF_INET, SOCK_STREAM, 0);
    if (fd < 0) {
        perror("socket");
        return EXIT_FAILURE;
    }
    struct sockaddr_in address = {
        .sin_family = AF_INET, .sin_port = htons((unsigned short)port),
        .sin_addr = {.s_addr = inet_addr("127.0.0.1")}
    };
    socklen_t size = sizeof(address);
    int reuse = 1;
    if (setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse)) < 0
        || !nonblocking(fd) || bind(fd, (struct sockaddr *)&address, size) < 0
        || listen(fd, CLIENT_LIMIT) < 0 || getsockname(fd, (struct sockaddr *)&address, &size) < 0) {
        perror("TCP listener");
        close(fd);
        return EXIT_FAILURE;
    }

    umask(0077);
    struct workers *workers = workers_start(path);
    if (!workers) {
        fprintf(stderr, "Could not initialize Evently SQLite database or workers\n");
        close(fd);
        return EXIT_FAILURE;
    }
    unsigned short http_port = (unsigned short)web_port;
    struct http_server *http = http_start(path, web_root, &http_port, trace_web, log_exchanges);
    if (!http) {
        fprintf(stderr, "Could not start Evently HTTP on port %ld, public directory: %s\n", web_port, web_root);
        close(fd);
        workers_stop(workers);
        return EXIT_FAILURE;
    }
    printf("Evently C TCP: 127.0.0.1:%u\n", (unsigned)ntohs(address.sin_port));
    printf("Evently C web: http://127.0.0.1:%u\n", (unsigned)http_port);
    fflush(stdout);
    int result = serve(fd, workers);
    close(fd);
    http_stop(http);
    workers_stop(workers);
    return result;
}
