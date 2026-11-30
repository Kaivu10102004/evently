#ifndef EVENTLY_JSONL_H
#define EVENTLY_JSONL_H

#include <stddef.h>
#include <sqlite3.h>

enum { EVENTLY_LINE_LIMIT = 64 * 1024, EVENTLY_OUTPUT_LIMIT = 256 * 1024 };

struct json_object;
struct response_metadata {
    const char *action;
    char actor[37];
    int items;
};

/* Responses are owned by the caller. The supplied line excludes LF. */
struct json_object *jsonl_respond(sqlite3 *db, const char *line, size_t length,
                                 struct response_metadata *metadata);
struct json_object *jsonl_error(const char *message);
struct json_object *api_respond(sqlite3 *db, const char *body, size_t length,
                               const char *bearer, int *status, struct response_metadata *metadata);

#endif
