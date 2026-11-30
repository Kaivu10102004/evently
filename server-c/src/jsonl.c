#include "jsonl.h"
#include "accounts.h"
#include "admin.h"
#include "events.h"
#include "requests.h"
#include "social.h"

#include <json-c/json.h>
#include <math.h>
#include <stdbool.h>
#include <string.h>

#ifndef JSON_TOKENER_VALIDATE_UTF8
#error "Evently requires json-c 0.16 or newer"
#endif

static struct json_object *envelope(struct json_object *id, const char *error,
                                   struct json_object *data)
{
    struct json_object *response = json_object_new_object();
    if (!response)
        return NULL;

    struct json_object *ok = json_object_new_boolean(!error);
    struct json_object *message = error ? json_object_new_string(error) : NULL;
    if (!ok || (error && !message))
        goto fail;

    if (json_object_object_add(response, "id", id) != 0)
        goto fail;
    json_object_get(id);
    if (json_object_object_add(response, "ok", ok) != 0)
        goto fail;
    ok = NULL;

    if (error) {
        if (json_object_object_add(response, "error", message) != 0)
            goto fail;
    } else {
        if (json_object_object_add(response, "data", data) != 0)
            goto fail;
        json_object_get(data);
    }
    return response;

fail:
    json_object_put(ok);
    json_object_put(message);
    json_object_put(response);
    return NULL;
}

struct json_object *jsonl_error(const char *message)
{
    return envelope(NULL, message, NULL);
}

/* json-c accepts non-finite numbers even in strict mode. */
static bool has_finite_numbers(struct json_object *value)
{
    switch (json_object_get_type(value)) {
    case json_type_double:
        return isfinite(json_object_get_double(value));
    case json_type_array:
        for (size_t i = 0; i < json_object_array_length(value); ++i) {
            if (!has_finite_numbers(json_object_array_get_idx(value, i)))
                return false;
        }
        break;
    case json_type_object: {
        struct json_object_iter entry;
        json_object_object_foreachC(value, entry) {
            if (!has_finite_numbers(entry.val))
                return false;
        }
        break;
    }
    default:
        break;
    }
    return true;
}

/* Never copy arbitrary client strings into a log. */
static const char *safe_action(struct json_object *action)
{
    static const char *const actions[] = {
        "echo", "register", "login", "me", "logout", "profile-update",
        "public-events", "events", "event-create", "event-update", "event-delete",
        "users", "friends", "friend-requests", "friend-request", "friend-respond", "friend-remove",
        "invite", "invitation-respond", "inbox", "join-request", "join-requests", "join-respond", "activity",
        "admin-summary", "admin-reset-test"
    };
    if (json_object_is_type(action, json_type_string)) {
        const char *text = json_object_get_string(action);
        size_t length = (size_t)json_object_get_string_len(action);
        for (size_t i = 0; i < sizeof(actions) / sizeof(*actions); ++i)
            if (strlen(actions[i]) == length && memcmp(actions[i], text, length) == 0)
                return actions[i];
    }
    return "unknown";
}

static struct action_result dispatch(sqlite3 *db, const char *action,
                                     struct json_object *payload, const char *token, char actor[37])
{
    bool join_action = is_join_action(action);
    bool social_action = is_social_action(action);
    bool admin_action = is_admin_action(action);
    if (!join_action && !social_action && !admin_action && !is_event_action(action))
        return accounts_execute(db, action, payload, token, actor);
    if (strcmp(action, "public-events") == 0)
        return events_execute(db, action, payload, NULL);

    struct action_result viewer = accounts_execute(db, "me", NULL, token, actor);
    if (viewer.error)
        return viewer;
    const char *id = string_field(viewer.data, "id");
    struct action_result response;
    if (admin_action) {
        response = json_object_get_boolean(json_object_object_get(viewer.data, "isAdmin"))
            ? admin_execute(db, action, id)
            : (struct action_result){.status = 403, .error = "Bạn không có quyền quản trị."};
    } else if (social_action)
        response = social_execute(db, action, payload, id);
    else if (join_action)
        response = requests_execute(db, action, payload, id);
    else
        response = events_execute(db, action, payload, id);
    json_object_put(viewer.data);
    return response;
}

static struct json_object *respond(sqlite3 *db, const char *line, size_t length,
                                  const char *bearer, int *status, struct response_metadata *metadata)
{
    *status = 400;
    if (metadata)
        *metadata = (struct response_metadata){.action = "unknown", .items = -1};
    if (length > EVENTLY_LINE_LIMIT)
        return jsonl_error("Dòng JSON vượt quá 64 KiB.");
    if (memchr(line, '\0', length))
        return jsonl_error("JSON không hợp lệ.");

    struct json_tokener *parser = json_tokener_new();
    if (!parser) {
        *status = 500;
        return NULL;
    }
    json_tokener_set_flags(parser, JSON_TOKENER_STRICT | JSON_TOKENER_VALIDATE_UTF8);
    struct json_object *request = json_tokener_parse_ex(parser, line, (int)length);
    bool parsed = json_tokener_get_error(parser) == json_tokener_success;
    json_tokener_free(parser);

    struct json_object *id = NULL;
    struct json_object *action = NULL;
    struct json_object *payload = NULL;
    struct json_object *response;

    if (!parsed || !json_object_is_type(request, json_type_object) || !has_finite_numbers(request)) {
        response = jsonl_error("Yêu cầu phải là một đối tượng JSON hợp lệ.");
    } else {
        json_object_object_get_ex(request, "id", &id);
        json_object_object_get_ex(request, "action", &action);
        json_object_object_get_ex(request, "payload", &payload);
        if (metadata)
            metadata->action = safe_action(action);
        if (id && !json_object_is_type(id, json_type_string)
               && !json_object_is_type(id, json_type_int)
               && !json_object_is_type(id, json_type_double)) {
            response = jsonl_error("ID phải là chuỗi, số hoặc null.");
        } else if (!json_object_is_type(action, json_type_string)
                   || json_object_get_string_len(action) == 0) {
            response = envelope(id, "Yêu cầu cần có action.", NULL);
        } else if (payload && !json_object_is_type(payload, json_type_object)) {
            response = envelope(id, "Payload phải là một đối tượng JSON.", NULL);
        } else if (json_object_get_string_len(action) == 4
                   && memcmp(json_object_get_string(action), "echo", 4) == 0) {
            struct json_object *empty = payload ? NULL : json_object_new_object();
            response = payload || empty ? envelope(id, NULL, payload ? payload : empty) : NULL;
            json_object_put(empty);
            *status = 200;
        } else {
            const char *name = json_object_get_string(action);
            struct json_object *value = NULL;
            json_object_object_get_ex(request, "token", &value);
            const char *token = json_object_is_type(value, json_type_string)
                ? json_object_get_string(value) : NULL;
            if (token && strlen(token) != (size_t)json_object_get_string_len(value))
                token = NULL;
            struct action_result result = {.error = "Thao tác không được hỗ trợ."};
            if (db && strlen(name) == (size_t)json_object_get_string_len(action))
                result = dispatch(db, name, payload, bearer ? bearer : token,
                                  metadata ? metadata->actor : NULL);
            *status = result.error ? (result.status ? result.status : 400) : 200;
            if (metadata && json_object_is_type(result.data, json_type_array))
                metadata->items = (int)json_object_array_length(result.data);
            response = envelope(id, result.error, result.data);
            json_object_put(result.data);
        }
    }
    json_object_put(request);
    return response;
}

struct json_object *jsonl_respond(sqlite3 *db, const char *line, size_t length,
                                 struct response_metadata *metadata)
{
    int status;
    return respond(db, line, length, NULL, &status, metadata);
}

struct json_object *api_respond(sqlite3 *db, const char *body, size_t length,
                               const char *bearer, int *status, struct response_metadata *metadata)
{
    struct json_object *response = respond(db, body, length, bearer, status, metadata);
    if (response)
        json_object_object_del(response, "id");
    return response;
}
