#include "social.h"

#include "events.h"
#include "jsonl.h"

#include <string.h>

#define USER_JSON(alias) "json_object('id'," alias ".id,'name'," alias ".name,'email'," alias ".email)"
#define FRIEND_PAIR "first_id=min(?1,?2) AND second_id=max(?1,?2)"

static const char storage_error[] = "Không thể xử lý dữ liệu kết nối.";
static const char missing_request[] = "Không tìm thấy lời mời đang chờ.";

static struct action_result outcome(struct json_object *data, const char *error)
{
    return (struct action_result){.data = data, .error = data ? NULL : error};
}

/* Parameters always start with the acting user, then the target, then an optional third value. */
static sqlite3_stmt *prepare(sqlite3 *db, const char *sql, const char *actor,
                             const char *target, const char *extra)
{
    sqlite3_stmt *query = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &query, NULL) == SQLITE_OK
        && bind_text(query, 1, actor) && (!target || bind_text(query, 2, target))
        && (!extra || bind_text(query, 3, extra)))
        return query;
    sqlite3_finalize(query);
    return NULL;
}

static int change(sqlite3 *db, const char *sql, const char *actor,
                  const char *target, const char *extra)
{
    sqlite3_stmt *query = prepare(db, sql, actor, target, extra);
    int affected = query && sqlite3_step(query) == SQLITE_DONE ? sqlite3_changes(db) : -1;
    sqlite3_finalize(query);
    return affected;
}

static struct action_result finish(sqlite3 *db, const char *actor, const char *action,
                                   const char *key, const char *value, const char *error)
{
    if (!error && audit_detail(db, actor, action, key, value)) {
        struct json_object *data = ok_object();
        if (data && execute_sql(db, "COMMIT"))
            return outcome(data, NULL);
        json_object_put(data);
    }
    execute_sql(db, "ROLLBACK");
    return outcome(NULL, error ? error : storage_error);
}

static struct action_result list_rows(sqlite3 *db, const char *sql, const char *actor,
                                      bool include_event)
{
    sqlite3_stmt *query = prepare(db, sql, actor, NULL, NULL);
    struct json_object *data = json_object_new_array();
    int status = SQLITE_ERROR;
    size_t bytes = EVENTLY_LINE_LIMIT + 64;
    const char *error = storage_error;
    while (query && data && (status = sqlite3_step(query)) == SQLITE_ROW) {
        struct json_object *row = json_tokener_parse(column_text(query, 0));
        if (row && include_event
            && !add_field(row, "event", events_read(db, column_text(query, 1), column_text(query, 2)))) {
            json_object_put(row);
            row = NULL;
        }
        size_t length = 0;
        const char *encoded = row
            ? json_object_to_json_string_length(row, JSON_C_TO_STRING_NOSLASHESCAPE, &length)
            : NULL;
        bytes += length + 1;
        if (bytes >= EVENTLY_OUTPUT_LIMIT)
            error = "Danh sách vượt quá giới hạn phản hồi.";
        if (!encoded || bytes >= EVENTLY_OUTPUT_LIMIT || json_object_array_add(data, row) != 0) {
            json_object_put(row);
            status = SQLITE_ERROR;
            break;
        }
    }
    sqlite3_finalize(query);
    if (status == SQLITE_DONE)
        return outcome(data, storage_error);
    json_object_put(data);
    return outcome(NULL, error);
}

static struct action_result inbox(sqlite3 *db, const char *actor)
{
    const char sql[] = "SELECT json_object('id',i.id,'eventId',i.event_id,'userId',i.user_id,"
        "'status',i.status,'at',i.at,'from'," USER_JSON("u") "),i.event_id,i.from_id"
        " FROM invitations i JOIN users u ON u.id=i.from_id"
        " WHERE i.user_id=?1 AND i.status='pending' ORDER BY i.rowid";
    if (!execute_sql(db, "BEGIN"))
        return outcome(NULL, storage_error);
    struct action_result invitations = list_rows(db, sql, actor, true);
    sqlite3_stmt *query = prepare(db, "SELECT count(*) FROM friend_requests WHERE to_id=?1",
                                   actor, NULL, NULL);
    struct json_object *data = NULL;
    if (invitations.data && query && sqlite3_step(query) == SQLITE_ROW) {
        data = json_object_new_object();
        if (data && (!add_field(data, "invitations", json_object_get(invitations.data))
            || !add_field(data, "friendRequests", json_object_new_int64(sqlite3_column_int64(query, 0))))) {
            json_object_put(data);
            data = NULL;
        }
    }
    sqlite3_finalize(query);
    json_object_put(invitations.data);
    if (data && execute_sql(db, "COMMIT"))
        return outcome(data, NULL);
    json_object_put(data);
    execute_sql(db, "ROLLBACK");
    return outcome(NULL, invitations.error ? invitations.error : storage_error);
}

static struct action_result request_friend(sqlite3 *db, const char *actor, const char *target)
{
    const char sql[] = "INSERT INTO friend_requests(id,from_id,to_id) SELECT ?3,?1,u.id"
        " FROM users u WHERE u.id=?2 AND u.id<>?1"
        " AND NOT EXISTS(SELECT 1 FROM friendships WHERE " FRIEND_PAIR ")"
        " AND NOT EXISTS(SELECT 1 FROM friend_requests"
        " WHERE min(from_id,to_id)=min(?1,?2) AND max(from_id,to_id)=max(?1,?2))";
    if (!target || !*target)
        return outcome(NULL, "Không tìm thấy người dùng.");
    char id[37];
    if (!uuid(id) || !execute_sql(db, "BEGIN IMMEDIATE"))
        return outcome(NULL, storage_error);
    int changed = change(db, sql, actor, target, id);
    const char *error = changed < 0 ? storage_error : changed == 0
        ? "Không thể gửi lời mời kết bạn cho người này." : NULL;
    return finish(db, actor, "friend.request", "to", target, error);
}

static bool decision(struct json_object *payload, bool *accept)
{
    struct json_object *value = NULL;
    if (!payload || !json_object_object_get_ex(payload, "accept", &value)
        || !json_object_is_type(value, json_type_boolean))
        return false;
    *accept = json_object_get_boolean(value);
    return true;
}

static struct action_result respond_friend(sqlite3 *db, const char *actor, struct json_object *payload)
{
    const char *id = string_field(payload, "requestId");
    bool accept;
    if (!id || !decision(payload, &accept))
        return outcome(NULL, "Vui lòng chọn chấp nhận hoặc từ chối.");
    if (!execute_sql(db, "BEGIN IMMEDIATE"))
        return outcome(NULL, storage_error);

    sqlite3_stmt *query = prepare(db,
        "DELETE FROM friend_requests WHERE to_id=?1 AND id=?2 RETURNING from_id", actor, id, NULL);
    int status = query ? sqlite3_step(query) : SQLITE_ERROR;
    const char *error = status == SQLITE_DONE ? missing_request : storage_error;
    if (status == SQLITE_ROW) {
        const char *sender = column_text(query, 0);
        if (!accept || change(db,
                "INSERT INTO friendships(first_id,second_id) VALUES(min(?1,?2),max(?1,?2))"
                " ON CONFLICT(first_id,second_id) DO NOTHING", actor, sender, NULL) >= 0) {
            const char *action = accept ? "friend.accept" : "friend.reject";
            bool logged = audit_detail(db, actor, action, "from", sender);
            if (logged && sqlite3_step(query) == SQLITE_DONE)
                error = NULL;
        }
    }
    sqlite3_finalize(query);
    struct json_object *data = error ? NULL : ok_object();
    if (data && execute_sql(db, "COMMIT"))
        return outcome(data, NULL);
    json_object_put(data);
    execute_sql(db, "ROLLBACK");
    return outcome(NULL, error ? error : storage_error);
}

static struct action_result remove_friend(sqlite3 *db, const char *actor, const char *target)
{
    if (!target)
        return outcome(NULL, "Không tìm thấy bạn bè.");
    if (!execute_sql(db, "BEGIN IMMEDIATE"))
        return outcome(NULL, storage_error);
    int changed = change(db, "DELETE FROM friendships WHERE " FRIEND_PAIR, actor, target, NULL);
    const char *error = changed < 0 ? storage_error : changed == 0 ? "Không tìm thấy bạn bè." : NULL;
    return finish(db, actor, "friend.remove", "userId", target, error);
}

static struct action_result invite(sqlite3 *db, const char *actor, struct json_object *payload)
{
    const char *event = string_field(payload, "eventId");
    const char *user = string_field(payload, "userId");
    if (!event || !user)
        return outcome(NULL, "Vui lòng chọn sự kiện và người được mời.");
    char id[37];
    if (!uuid(id) || !execute_sql(db, "BEGIN IMMEDIATE"))
        return outcome(NULL, storage_error);
    sqlite3_stmt *query = prepare(db,
        "INSERT INTO invitations(id,event_id,from_id,user_id,status)"
        " SELECT ?4,e.id,?1,?2,'pending' FROM events e WHERE e.id=?3 AND e.owner=?1"
        " AND EXISTS(SELECT 1 FROM friendships WHERE " FRIEND_PAIR ")"
        " AND NOT EXISTS(SELECT 1 FROM event_attendees WHERE event_id=e.id AND user_id=?2)"
        " AND NOT EXISTS(SELECT 1 FROM invitations WHERE event_id=e.id AND user_id=?2)",
        actor, user, event);
    int changed = query && bind_text(query, 4, id) && sqlite3_step(query) == SQLITE_DONE
        ? sqlite3_changes(db) : -1;
    sqlite3_finalize(query);
    const char *error = changed < 0 ? storage_error : changed == 0
        ? "Không thể mời người này vào sự kiện." : NULL;
    return finish(db, actor, "event.invite", "eventId", event, error);
}

static struct action_result respond_invitation(sqlite3 *db, const char *actor,
                                               struct json_object *payload)
{
    const char *id = string_field(payload, "invitationId");
    bool accept;
    if (!id || !decision(payload, &accept))
        return outcome(NULL, "Vui lòng chọn chấp nhận hoặc từ chối.");
    if (!execute_sql(db, "BEGIN IMMEDIATE"))
        return outcome(NULL, storage_error);
    int changed = change(db,
        "UPDATE invitations SET status=?3 WHERE user_id=?1 AND id=?2 AND status='pending'",
        actor, id, accept ? "accepted" : "declined");
    const char *error = changed < 0 ? storage_error : changed == 0 ? missing_request : NULL;
    if (!error && accept && change(db,
        "INSERT INTO event_attendees(event_id,user_id) SELECT event_id,?1 FROM invitations WHERE id=?2"
        " ON CONFLICT(event_id,user_id) DO NOTHING", actor, id, NULL) < 0)
        error = storage_error;
    return finish(db, actor, "event.invitation.respond", "invitationId", id, error);
}

static const char *const read_actions[] = {"users", "friends", "friend-requests", "activity"};
static const char *const read_queries[] = {
    "SELECT json_set(" USER_JSON("u") ",'$.friendship',CASE"
    " WHEN EXISTS(SELECT 1 FROM friendships WHERE first_id=min(?1,u.id) AND second_id=max(?1,u.id)) THEN 'friends'"
    " WHEN EXISTS(SELECT 1 FROM friend_requests WHERE from_id=?1 AND to_id=u.id) THEN 'sent'"
    " WHEN EXISTS(SELECT 1 FROM friend_requests WHERE to_id=?1 AND from_id=u.id) THEN 'received'"
    " ELSE 'none' END) FROM users u WHERE u.id<>?1 ORDER BY u.rowid",
    "SELECT " USER_JSON("u") " FROM friendships f JOIN users u"
    " ON u.id=CASE WHEN f.first_id=?1 THEN f.second_id ELSE f.first_id END"
    " WHERE f.first_id=?1 OR f.second_id=?1 ORDER BY f.rowid",
    "SELECT json_object('id',r.id,'from',r.from_id,'to',r.to_id,'at',r.at,'user'," USER_JSON("u") ")"
    " FROM friend_requests r JOIN users u ON u.id=r.from_id WHERE r.to_id=?1 ORDER BY r.rowid",
    "SELECT json_object('id',l.id,'actor',l.actor,'action',l.action,'detail',json(l.detail),"
    "'at',l.at,'actorName',u.name) FROM activity_logs l JOIN users u ON u.id=l.actor"
    " WHERE l.actor=?1 ORDER BY l.rowid DESC LIMIT 100"
};

bool is_social_action(const char *action)
{
    static const char *const other[] = {
        "friend-request", "friend-respond", "friend-remove", "invite", "invitation-respond", "inbox"
    };
    for (size_t i = 0; i < sizeof(read_actions) / sizeof(*read_actions); ++i)
        if (!strcmp(read_actions[i], action))
            return true;
    for (size_t i = 0; i < sizeof(other) / sizeof(*other); ++i)
        if (!strcmp(other[i], action))
            return true;
    return false;
}

struct action_result social_execute(sqlite3 *db, const char *action, struct json_object *payload,
                                    const char *user)
{
    for (size_t i = 0; i < sizeof(read_actions) / sizeof(*read_actions); ++i)
        if (!strcmp(read_actions[i], action))
            return list_rows(db, read_queries[i], user, false);
    if (!strcmp(action, "friend-request"))
        return request_friend(db, user, string_field(payload, "userId"));
    if (!strcmp(action, "friend-respond"))
        return respond_friend(db, user, payload);
    if (!strcmp(action, "friend-remove"))
        return remove_friend(db, user, string_field(payload, "userId"));
    if (!strcmp(action, "invite"))
        return invite(db, user, payload);
    if (!strcmp(action, "invitation-respond"))
        return respond_invitation(db, user, payload);
    return inbox(db, user);
}
