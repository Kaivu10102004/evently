#include "../src/web_trace.h"

#include <arpa/inet.h>
#include <json-c/json.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

static int watch_web(FILE *requests, FILE *responses)
{
    if (fputs(WEB_WATCH_REQUEST "\n", requests) == EOF || fflush(requests) == EOF) {
        perror("send watch request");
        return EXIT_FAILURE;
    }
    char *line = NULL;
    size_t capacity = 0;
    if (getline(&line, &capacity, responses) < 0 || strcmp(line, WEB_WATCH_READY "\n") != 0) {
        fprintf(stderr, "Server chưa bật chế độ theo dõi. Khởi động server với --trace-web.\n");
        free(line);
        return EXIT_FAILURE;
    }

    puts("Đang xem HTTP /api theo thời gian thực. Nhấn Ctrl+C để thoát.");
    fflush(stdout);
    while (getline(&line, &capacity, responses) >= 0) {
        struct json_object *exchange = json_tokener_parse(line);
        struct json_object *id = NULL, *request = NULL, *response = NULL;
        if (!json_object_object_get_ex(exchange, "id", &id)
            || !json_object_is_type(id, json_type_int)
            || !json_object_object_get_ex(exchange, "request", &request)
            || !json_object_is_type(request, json_type_object)
            || !json_object_object_get_ex(exchange, "response", &response)
            || !json_object_is_type(response, json_type_object)) {
            json_object_put(exchange);
            free(line);
            fprintf(stderr, "Phản hồi theo dõi không hợp lệ.\n");
            return EXIT_FAILURE;
        }
        const char *number = json_object_get_string(id);
        printf("CLIENT → SERVER #%s  %s\n", number,
               json_object_to_json_string_ext(request, JSON_C_TO_STRING_NOSLASHESCAPE));
        printf("SERVER → CLIENT #%s  %s\n\n", number, json_object_to_json_string_ext(response, JSON_C_TO_STRING_PLAIN));
        fflush(stdout);
        json_object_put(exchange);
    }
    free(line);
    return ferror(responses) ? EXIT_FAILURE : EXIT_SUCCESS;
}

int main(int argc, char **argv)
{
    long port = 4001;
    bool watching = false;
    bool port_given = false;
    for (int i = 1; i < argc; ++i) {
        if (!watching && strcmp(argv[i], "--watch") == 0) {
            watching = true;
            continue;
        }
        char *end = NULL;
        long candidate = strtol(argv[i], &end, 10);
        if (!port_given && end != argv[i] && !*end && candidate >= 1 && candidate <= 65535) {
            port = candidate;
            port_given = true;
            continue;
        }
        fprintf(stderr, "Usage: %s [tcp-port] [--watch]\n", argv[0]);
        return EXIT_FAILURE;
    }
    if (signal(SIGPIPE, SIG_IGN) == SIG_ERR) {
        perror("signal");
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
    if (connect(fd, (struct sockaddr *)&address, sizeof(address)) < 0) {
        perror("connect");
        close(fd);
        return EXIT_FAILURE;
    }
    int writer = dup(fd);
    FILE *responses = fdopen(fd, "r");
    FILE *requests = writer < 0 ? NULL : fdopen(writer, "w");
    if (!responses || !requests) {
        perror("open TCP stream");
        if (responses)
            fclose(responses);
        else
            close(fd);
        if (requests)
            fclose(requests);
        else if (writer >= 0)
            close(writer);
        return EXIT_FAILURE;
    }
    if (watching) {
        int result = watch_web(requests, responses);
        fclose(requests);
        fclose(responses);
        return result;
    }

    char *line = NULL;
    size_t capacity = 0;
    ssize_t length;
    int result = EXIT_SUCCESS;
    while ((length = getline(&line, &capacity, stdin)) >= 0) {
        if (strspn(line, " \t\r\n") == (size_t)length)
            continue;

        if (fwrite(line, 1, (size_t)length, requests) != (size_t)length
            || (line[length - 1] != '\n' && fputc('\n', requests) == EOF)
            || fflush(requests) == EOF) {
            perror("send request");
            result = EXIT_FAILURE;
            break;
        }
        length = getline(&line, &capacity, responses);
        if (length < 0 || line[length - 1] != '\n') {
            fprintf(stderr, "TCP connection closed before a complete response\n");
            result = EXIT_FAILURE;
            break;
        }
        if (fwrite(line, 1, (size_t)length, stdout) != (size_t)length || fflush(stdout) == EOF) {
            perror("write response");
            result = EXIT_FAILURE;
            break;
        }
    }
    if (ferror(stdin)) {
        perror("read request");
        result = EXIT_FAILURE;
    }

    free(line);
    fclose(requests);
    fclose(responses);
    return result;
}
