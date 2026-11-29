#include "../src/jsonl.h"

#include <json-c/json.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void check(const char *request, const char *expected)
{
    struct json_object *response = jsonl_respond(NULL, request, strlen(request));
    struct json_object *target = json_tokener_parse(expected);
    if (!response || !target || !json_object_equal(response, target)) {
        fprintf(stderr, "Request: %s\nExpected: %s\nReceived: %s\n", request, expected,
                response ? json_object_to_json_string(response) : "(none)");
        exit(EXIT_FAILURE);
    }
    json_object_put(response);
    json_object_put(target);
}

int main(void)
{
    check("{\"id\":0,\"action\":\"echo\",\"payload\":{\"name\":\"Hà Nội\"}}",
          "{\"id\":0,\"ok\":true,\"data\":{\"name\":\"Hà Nội\"}}");
    check("{\"action\":\"echo\",\"payload\":null} \t",
          "{\"id\":null,\"ok\":true,\"data\":{}}");
    check("{\"id\":\"sent\",\"action\":\"events\"}",
          "{\"id\":\"sent\",\"ok\":false,\"error\":\"Thao tác không được hỗ trợ.\"}");
    check("{\"id\":\"sent\",\"action\":\"echo\\u0000\"}",
          "{\"id\":\"sent\",\"ok\":false,\"error\":\"Thao tác không được hỗ trợ.\"}");
    check("{\"id\":12,\"action\":\"echo\",\"payload\":[]}",
          "{\"id\":12,\"ok\":false,\"error\":\"Payload phải là một đối tượng JSON.\"}");
    check("{\"id\":false,\"action\":\"echo\"}",
          "{\"id\":null,\"ok\":false,\"error\":\"ID phải là chuỗi, số hoặc null.\"}");
    check("{\"id\":1", "{\"id\":null,\"ok\":false,\"error\":\"Yêu cầu phải là một đối tượng JSON hợp lệ.\"}");
    check("{} {}", "{\"id\":null,\"ok\":false,\"error\":\"Yêu cầu phải là một đối tượng JSON hợp lệ.\"}");
    check("{\"action\":\"echo\",\"payload\":{\"value\":NaN}}",
          "{\"id\":null,\"ok\":false,\"error\":\"Yêu cầu phải là một đối tượng JSON hợp lệ.\"}");
    check("{\"bad\":\"\xff\"}", "{\"id\":null,\"ok\":false,\"error\":\"Yêu cầu phải là một đối tượng JSON hợp lệ.\"}");
    return EXIT_SUCCESS;
}
