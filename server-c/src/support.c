#include "support.h"

#include <openssl/rand.h>
#include <stdio.h>
#include <string.h>

bool execute_sql(sqlite3 *db, const char *statement)
{
    return sqlite3_exec(db, statement, NULL, NULL, NULL) == SQLITE_OK;
}

bool bind_text(sqlite3_stmt *query, int index, const char *value)
{
    return sqlite3_bind_text(query, index, value, -1, SQLITE_TRANSIENT) == SQLITE_OK;
}

bool byte_space(char value)
{
    return value == ' ' || value == '\t' || value == '\n' || value == '\r'
        || value == '\v' || value == '\f';
}

const char *string_field(struct json_object *payload, const char *key)
{
    struct json_object *value = NULL;
    if (!payload || !json_object_object_get_ex(payload, key, &value)
        || !json_object_is_type(value, json_type_string))
        return NULL;
    const char *text = json_object_get_string(value);
    return strlen(text) == (size_t)json_object_get_string_len(value) ? text : NULL;
}

/* Match the limits enforced by the web forms. */
size_t utf16_length(const char *value, size_t length)
{
    size_t units = 0;
    for (size_t index = 0; index < length; ++index) {
        unsigned char byte = (unsigned char)value[index];
        if (byte >= 0xf0)
            units += 2;
        else if ((byte & 0xc0) != 0x80)
            ++units;
    }
    return units;
}

bool normalized(char *output, const char *value, size_t limit)
{
    if (!value)
        return false;
    while (byte_space(*value))
        ++value;
    size_t length = strlen(value);
    while (length && byte_space(value[length - 1]))
        --length;
    if (length > limit * 3 || utf16_length(value, length) > limit)
        return false;
    memcpy(output, value, length);
    output[length] = '\0';
    return true;
}

bool uuid(char output[37])
{
    unsigned char bytes[16];
    if (RAND_bytes(bytes, sizeof(bytes)) != 1)
        return false;
    bytes[6] = (bytes[6] & 0x0f) | 0x40;
    bytes[8] = (bytes[8] & 0x3f) | 0x80;
    char hex[33];
    hexadecimal(hex, bytes, sizeof(bytes));
    return snprintf(output, 37, "%.8s-%.4s-%.4s-%.4s-%.12s",
                    hex, hex + 8, hex + 12, hex + 16, hex + 20) == 36;
}

bool add_field(struct json_object *object, const char *key, struct json_object *value)
{
    if (value && json_object_object_add(object, key, value) == 0)
        return true;
    json_object_put(value);
    return false;
}

struct json_object *ok_object(void)
{
    struct json_object *data = json_object_new_object();
    if (data && add_field(data, "ok", json_object_new_boolean(true)))
        return data;
    json_object_put(data);
    return NULL;
}

bool audit(sqlite3 *db, const char *user_id, const char *action)
{
    return audit_detail(db, user_id, action, NULL, NULL);
}

bool audit_detail(sqlite3 *db, const char *user_id, const char *action,
                  const char *key, const char *value)
{
    char id[37];
    sqlite3_stmt *query = NULL;
    bool recorded = uuid(id) && sqlite3_prepare_v2(db,
        "INSERT INTO activity_logs(id,actor,action,detail)"
        " VALUES(?1,?2,?3,CASE WHEN ?4 IS NULL THEN '{}' ELSE json_object(?4,?5) END)",
        -1, &query, NULL) == SQLITE_OK
        && bind_text(query, 1, id) && bind_text(query, 2, user_id)
        && bind_text(query, 3, action) && bind_text(query, 4, key)
        && bind_text(query, 5, value) && sqlite3_step(query) == SQLITE_DONE;
    sqlite3_finalize(query);
    return recorded;
}

const char *column_text(sqlite3_stmt *query, int index)
{
    const unsigned char *value = sqlite3_column_text(query, index);
    return value ? (const char *)value : "";
}

void hexadecimal(char *output, const unsigned char *bytes, size_t length)
{
    static const char digits[] = "0123456789abcdef";
    for (size_t i = 0; i < length; ++i) {
        output[i * 2] = digits[bytes[i] >> 4];
        output[i * 2 + 1] = digits[bytes[i] & 15];
    }
    output[length * 2] = '\0';
}
