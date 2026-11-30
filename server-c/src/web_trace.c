#include "web_trace.h"

#include <inttypes.h>
#include <json-c/json.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>

enum { TRACE_CAPACITY = 128, TRACE_LINE_SIZE = 256 };

static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static uint64_t latest;
static char entries[TRACE_CAPACITY][TRACE_LINE_SIZE];

/* Only emit action names owned by the application. The request can contain arbitrary text. */
static const char *safe_action(struct json_object *request)
{
    static const char *const actions[] = {
        "echo", "register", "login", "me", "logout", "profile-update",
        "public-events", "events", "event-create", "event-update", "event-delete",
        "users", "friends", "friend-requests", "friend-request", "friend-respond", "friend-remove",
        "invite", "invitation-respond", "inbox", "join-request", "join-requests", "join-respond", "activity"
    };
    struct json_object *action = NULL;
    if (!json_object_object_get_ex(request, "action", &action)
        || !json_object_is_type(action, json_type_string))
        return "unknown";
    const char *text = json_object_get_string(action);
    size_t length = (size_t)json_object_get_string_len(action);
    for (size_t i = 0; i < sizeof(actions) / sizeof(*actions); ++i)
        if (strlen(actions[i]) == length && memcmp(actions[i], text, length) == 0)
            return actions[i];
    return "unknown";
}

uint64_t web_trace_cursor(void)
{
    pthread_mutex_lock(&lock);
    uint64_t cursor = latest;
    pthread_mutex_unlock(&lock);
    return cursor;
}

void web_trace_record(const char *body, size_t length, int status, bool sent)
{
    struct json_tokener *parser = json_tokener_new();
    if (!parser)
        return;
    json_tokener_set_flags(parser, JSON_TOKENER_STRICT | JSON_TOKENER_VALIDATE_UTF8);
    struct json_object *request = json_tokener_parse_ex(parser, body, (int)length);
    const char *action = json_tokener_get_error(parser) == json_tokener_success
        ? safe_action(request) : "unknown";
    json_tokener_free(parser);
    json_object_put(request);

    pthread_mutex_lock(&lock);
    uint64_t id = ++latest;
    snprintf(entries[id % TRACE_CAPACITY], TRACE_LINE_SIZE,
             "{\"type\":\"web-exchange\",\"id\":%" PRIu64
             ",\"request\":{\"method\":\"POST\",\"path\":\"/api\",\"action\":\"%s\"}"
             ",\"response\":{\"status\":%d,\"ok\":%s,\"sent\":%s}}",
             id, action, status, status < 400 ? "true" : "false", sent ? "true" : "false");
    pthread_mutex_unlock(&lock);
}

struct json_object *web_trace_next(uint64_t *cursor)
{
    char entry[TRACE_LINE_SIZE];
    pthread_mutex_lock(&lock);
    bool pending = *cursor < latest;
    if (pending) {
        if (latest - *cursor > TRACE_CAPACITY)
            *cursor = latest - TRACE_CAPACITY;
        ++*cursor;
        memcpy(entry, entries[*cursor % TRACE_CAPACITY], sizeof(entry));
    }
    pthread_mutex_unlock(&lock);
    return pending ? json_tokener_parse(entry) : NULL;
}
