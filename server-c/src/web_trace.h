#ifndef EVENTLY_WEB_TRACE_H
#define EVENTLY_WEB_TRACE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct json_object;

#define WEB_WATCH_REQUEST "{\"action\":\"watch-web\"}"
#define WEB_WATCH_READY "{\"type\":\"watch-ready\"}"

uint64_t web_trace_cursor(void);
void web_trace_record(const char *body, size_t length, int status, bool sent);
struct json_object *web_trace_next(uint64_t *cursor);

#endif
