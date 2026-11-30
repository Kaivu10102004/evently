#include "requests.h"

#include "events.h"
#include "jsonl.h"

#include <string.h>

static const char request_error[] = "Không thể xử lý yêu cầu tham gia.";
static const char unavailable[] = "Sự kiện công khai không còn nhận yêu cầu tham gia.";
static const char no_pending[] = "Yêu cầu không còn tồn tại.";

static struct action_result result(struct json_object *data, const char *error)
{
    return (struct action_result){.data = data, .error = data ? NULL : error};
}

static struct action_result finish(sqlite3 *db, const char *user, const char *action,
                                   const char *key, const char *value, const char *error,
                                   struct json_object *data)
{
    if (data && audit_detail(db, user, action, key, value) && execute_sql(db, "COMMIT"))
        return result(data, request_error);
    json_object_put(data);
    execute_sql(db, "ROLLBACK");
    return result(NULL, error ? error : request_error);
}

static struct action_result send_request(sqlite3 *db, const char *user, struct json_object *payload)
{
    const char *event_id = string_field(payload, "eventId");
    char request_id[37];
    if (!event_id || !*event_id)
        return result(NULL, unavailable);
    if (!uuid(request_id) || !execute_sql(db, "BEGIN IMMEDIATE"))
        return result(NULL, request_error);

    sqlite3_stmt *query = NULL;
    bool checked = sqlite3_prepare_v2(db,
        "SELECT EXISTS(SELECT 1 FROM event_attendees a WHERE a.event_id=e.id AND a.user_id=?2)"
        " FROM events e WHERE e.id=?1 AND e.visibility='public'"
        " AND julianday(e.starts_at)>julianday('now')", -1, &query, NULL) == SQLITE_OK
        && bind_text(query, 1, event_id) && bind_text(query, 2, user);
    int status = checked ? sqlite3_step(query) : SQLITE_ERROR;
    bool joined = status == SQLITE_ROW && sqlite3_column_int(query, 0);
    sqlite3_finalize(query);
    if (joined || status != SQLITE_ROW) {
        const char *error = joined ? "Bạn đã tham gia sự kiện."
            : status == SQLITE_DONE ? unavailable : request_error;
        return finish(db, user, NULL, NULL, NULL, error, NULL);
    }

    query = NULL;
    bool saved = sqlite3_prepare_v2(db,
        "INSERT INTO join_requests(id, event_id, user_id, status) VALUES(?1,?2,?3,'pending')",
        -1, &query, NULL) == SQLITE_OK && bind_text(query, 1, request_id)
        && bind_text(query, 2, event_id) && bind_text(query, 3, user)
        && sqlite3_step(query) == SQLITE_DONE;
    int code = sqlite3_extended_errcode(db);
    sqlite3_finalize(query);
    const char *error = saved ? NULL : code == SQLITE_CONSTRAINT_UNIQUE
        ? "Yêu cầu đang chờ duyệt." : request_error;
    return finish(db, user, "event.join.request", "eventId", event_id, error,
                  saved ? ok_object() : NULL);
}

static struct json_object *request_row(sqlite3 *db, sqlite3_stmt *row, const char *owner)
{
    static const char *const keys[] = {"id", "eventId", "userId", "status", "at"};
    struct json_object *request = json_object_new_object();
    struct json_object *user = json_object_new_object();
    if (!request || !user)
        goto fail;
    for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); ++i) {
        if (!add_field(request, keys[i], json_object_new_string(column_text(row, (int)i))))
            goto fail;
    }
    if (!add_field(user, "id", json_object_new_string(column_text(row, 2)))
        || !add_field(user, "name", json_object_new_string(column_text(row, 5)))
        || !add_field(user, "email", json_object_new_string(column_text(row, 6)))
        || !add_field(request, "user", json_object_get(user))
        || !add_field(request, "event", events_read(db, column_text(row, 1), owner)))
        goto fail;
    json_object_put(user);
    return request;
fail:
    json_object_put(user);
    json_object_put(request);
    return NULL;
}

static struct action_result list_requests(sqlite3 *db, const char *owner)
{
    struct json_object *data = json_object_new_array();
    sqlite3_stmt *query = NULL;
    bool ready = data && sqlite3_prepare_v2(db,
        "SELECT r.id,r.event_id,r.user_id,r.status,r.at,u.name,u.email FROM join_requests r"
        " JOIN events e ON e.id=r.event_id JOIN users u ON u.id=r.user_id"
        " WHERE e.owner=?1 AND e.visibility='public' AND r.status='pending'"
        " AND julianday(e.starts_at)>julianday('now') ORDER BY r.rowid",
        -1, &query, NULL) == SQLITE_OK && bind_text(query, 1, owner);
    int status = SQLITE_ERROR;
    size_t bytes = EVENTLY_LINE_LIMIT + 64;
    const char *error = request_error;
    while (ready && (status = sqlite3_step(query)) == SQLITE_ROW) {
        struct json_object *request = request_row(db, query, owner);
        size_t length = 0;
        const char *serialized = request
            ? json_object_to_json_string_length(request, JSON_C_TO_STRING_NOSLASHESCAPE, &length)
            : NULL;
        bytes += length + 1;
        if (bytes >= EVENTLY_OUTPUT_LIMIT)
            error = "Danh sách yêu cầu vượt quá giới hạn phản hồi.";
        if (!serialized || bytes >= EVENTLY_OUTPUT_LIMIT || json_object_array_add(data, request) != 0) {
            json_object_put(request);
            ready = false;
        }
    }
    sqlite3_finalize(query);
    if (ready && status == SQLITE_DONE)
        return result(data, request_error);
    json_object_put(data);
    return result(NULL, error);
}

static bool enroll(sqlite3 *db, const char *request_id)
{
    sqlite3_stmt *query = NULL;
    bool saved = sqlite3_prepare_v2(db,
        "INSERT OR IGNORE INTO event_attendees(event_id,user_id)"
        " SELECT event_id,user_id FROM join_requests WHERE id=?1", -1, &query, NULL) == SQLITE_OK
        && bind_text(query, 1, request_id) && sqlite3_step(query) == SQLITE_DONE;
    sqlite3_finalize(query);
    return saved;
}

static struct json_object *response_attendance(sqlite3 *db, const char *request_id)
{
    sqlite3_stmt *query = NULL;
    struct json_object *data = NULL;
    if (sqlite3_prepare_v2(db,
        "SELECT r.event_id,(SELECT json_group_array(a.user_id) FROM event_attendees a"
        " WHERE a.event_id=r.event_id) FROM join_requests r WHERE r.id=?1",
        -1, &query, NULL) == SQLITE_OK && bind_text(query, 1, request_id)
        && sqlite3_step(query) == SQLITE_ROW) {
        data = ok_object();
        if (data && (!add_field(data, "eventId", json_object_new_string(column_text(query, 0)))
            || !add_field(data, "attendees", json_tokener_parse(column_text(query, 1))))) {
            json_object_put(data);
            data = NULL;
        }
    }
    sqlite3_finalize(query);
    return data;
}

static struct action_result respond(sqlite3 *db, const char *owner, struct json_object *payload)
{
    const char *request_id = string_field(payload, "requestId");
    struct json_object *accept = NULL;
    if (!request_id || !json_object_object_get_ex(payload, "accept", &accept)
        || !json_object_is_type(accept, json_type_boolean))
        return result(NULL, "Vui lòng chọn chấp nhận hoặc từ chối.");
    if (!execute_sql(db, "BEGIN IMMEDIATE"))
        return result(NULL, request_error);

    bool accepted = json_object_get_boolean(accept);
    sqlite3_stmt *query = NULL;
    bool saved = sqlite3_prepare_v2(db,
        "UPDATE join_requests SET status=?3 WHERE id=?1 AND status='pending' AND EXISTS ("
        " SELECT 1 FROM events e WHERE e.id=join_requests.event_id AND e.owner=?2"
        " AND e.visibility='public' AND julianday(e.starts_at)>julianday('now'))",
        -1, &query, NULL) == SQLITE_OK
        && bind_text(query, 1, request_id) && bind_text(query, 2, owner)
        && bind_text(query, 3, accepted ? "accepted" : "declined") && sqlite3_step(query) == SQLITE_DONE;
    int changed = saved ? sqlite3_changes(db) : 0;
    sqlite3_finalize(query);
    const char *error = NULL;
    if (!saved || (changed && accepted && !enroll(db, request_id)))
        error = request_error;
    else if (!changed)
        error = no_pending;
    struct json_object *data = error ? NULL : response_attendance(db, request_id);
    return finish(db, owner, "event.join.respond", "requestId", request_id, error, data);
}

bool is_join_action(const char *action)
{
    return strcmp(action, "join-request") == 0 || strcmp(action, "join-requests") == 0
        || strcmp(action, "join-respond") == 0;
}

struct action_result requests_execute(sqlite3 *db, const char *action, struct json_object *payload,
                                      const char *user)
{
    if (strcmp(action, "join-request") == 0)
        return send_request(db, user, payload);
    if (strcmp(action, "join-requests") == 0)
        return list_requests(db, user);
    return respond(db, user, payload);
}
