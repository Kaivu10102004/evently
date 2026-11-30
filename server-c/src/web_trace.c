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

uint64_t web_trace_cursor(void)
{
    pthread_mutex_lock(&lock);
    uint64_t cursor = latest;
    pthread_mutex_unlock(&lock);
    return cursor;
}

void web_trace_record(const char *action, int status, bool sent)
{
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
