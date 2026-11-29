#include <arpa/inet.h>
#include <netinet/in.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <unistd.h>

int main(int argc, char **argv)
{
    char *end = NULL;
    long port = argc == 2 ? strtol(argv[1], &end, 10) : 4001;
    if (argc > 2 || (argc == 2 && (end == argv[1] || *end)) || port < 1 || port > 65535) {
        fprintf(stderr, "Usage: %s [tcp-port]\n", argv[0]);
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
