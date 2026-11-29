#ifndef EVENTLY_SUPPORT_H
#define EVENTLY_SUPPORT_H

#include <json-c/json.h>
#include <stdbool.h>
#include <sqlite3.h>

struct action_result {
    struct json_object *data;
    const char *error;
    int status;
};

bool execute_sql(sqlite3 *db, const char *statement);
bool bind_text(sqlite3_stmt *query, int index, const char *value);
const char *column_text(sqlite3_stmt *query, int index);
bool byte_space(char value);
const char *string_field(struct json_object *payload, const char *key);
size_t utf16_length(const char *value, size_t length);
bool normalized(char *output, const char *value, size_t limit);
void hexadecimal(char *output, const unsigned char *bytes, size_t length);
bool uuid(char output[37]);
bool add_field(struct json_object *object, const char *key, struct json_object *value);
struct json_object *ok_object(void);
bool audit(sqlite3 *db, const char *user_id, const char *action);
bool audit_detail(sqlite3 *db, const char *user_id, const char *action,
                  const char *key, const char *value);

#endif
