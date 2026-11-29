#include "events.h"
#include "jsonl.h"

#include <string.h>

#define EVENT_COLUMNS "e.id,e.title,e.description,e.location,e.starts_at,e.visibility," \
                      "e.category,e.area,e.cover,e.owner,e.created_at,u.name," \
                      "(SELECT count(*) FROM event_attendees a WHERE a.event_id=e.id)"
#define EVENT_TABLE " FROM events e JOIN users u ON u.id=e.owner "

enum { TITLE_LIMIT = 160, LOCATION_LIMIT = 500, DESCRIPTION_LIMIT = 4000, AREA_LIMIT = 80 };

struct event_input {
    char title[TITLE_LIMIT * 3 + 1];
    char location[LOCATION_LIMIT * 3 + 1];
    char description[DESCRIPTION_LIMIT * 3 + 1];
    char area[AREA_LIMIT * 3 + 1];
    const char *starts_at;
    const char *visibility;
    const char *category;
    bool has_area;
};

static const char event_error[] = "Không thể xử lý dữ liệu sự kiện.";
static const char event_missing[] = "Không tìm thấy sự kiện của bạn.";

static struct action_result result(struct json_object *data, const char *error)
{
    return (struct action_result){.data = data, .error = data ? NULL : error};
}

static bool canonical_date(const char *date)
{
    if (!date)
        return false;
    size_t length = strlen(date);
    if ((length != 20 && length != 24) || date[length - 1] != 'Z')
        return false;
    const char *shape = length == 20 ? "0000-00-00T00:00:00Z" : "0000-00-00T00:00:00.000Z";
    for (size_t i = 0; i < length; ++i) {
        if (shape[i] == '0' ? date[i] < '0' || date[i] > '9' : date[i] != shape[i])
            return false;
    }
    int year = (date[0] - '0') * 1000 + (date[1] - '0') * 100
        + (date[2] - '0') * 10 + date[3] - '0';
    int month = (date[5] - '0') * 10 + date[6] - '0';
    int day = (date[8] - '0') * 10 + date[9] - '0';
    static const int days[] = {31, 28, 31, 30, 31, 30, 31, 31, 30, 31, 30, 31};
    if (!year || month < 1 || month > 12 || day < 1)
        return false;
    int leap_day = month == 2 && year % 4 == 0 && (year % 100 != 0 || year % 400 == 0);
    return day <= days[month - 1] + leap_day && memcmp(date + 11, "24", 2) < 0
        && date[14] <= '5' && date[17] <= '5';
}

static const char *category_value(const char *input)
{
    static const char *const categories[] = {"social", "creative", "music", "outdoors", "work", "books"};
    if (!input)
        return NULL;
    for (size_t i = 0; i < sizeof(categories) / sizeof(*categories); ++i) {
        if (strcmp(input, categories[i]) == 0)
            return categories[i];
    }
    return "other";
}

static bool event_fields(struct event_input *fields, struct json_object *payload)
{
    const char *description = string_field(payload, "description");
    const char *area = string_field(payload, "area");
    const char *visibility = string_field(payload, "visibility");
    fields->starts_at = string_field(payload, "startsAt");
    fields->visibility = visibility && strcmp(visibility, "private") == 0 ? "private" : "public";
    fields->category = category_value(string_field(payload, "category"));
    fields->has_area = area != NULL;
    return normalized(fields->title, string_field(payload, "title"), TITLE_LIMIT)
        && *fields->title && normalized(fields->location, string_field(payload, "location"),
                                          LOCATION_LIMIT)
        && *fields->location && canonical_date(fields->starts_at)
        && normalized(fields->description, description ? description : "", DESCRIPTION_LIMIT)
        && normalized(fields->area, area ? area : "", AREA_LIMIT);
}

static bool bind_event(sqlite3_stmt *query, const struct event_input *fields,
                       const char *id, const char *owner)
{
    return bind_text(query, 1, id) && bind_text(query, 2, owner)
        && bind_text(query, 3, fields->title) && bind_text(query, 4, fields->description)
        && bind_text(query, 5, fields->location) && bind_text(query, 6, fields->starts_at)
        && bind_text(query, 7, fields->visibility)
        && bind_text(query, 8, fields->category)
        && bind_text(query, 9, fields->has_area ? fields->area : NULL);
}

static struct json_object *attendees(sqlite3 *db, const char *event_id, const char *viewer,
                                     bool *joined)
{
    sqlite3_stmt *query = NULL;
    struct json_object *people = json_object_new_array();
    bool ready = people && sqlite3_prepare_v2(db,
        "SELECT user_id FROM event_attendees WHERE event_id=?1 ORDER BY rowid",
        -1, &query, NULL) == SQLITE_OK && bind_text(query, 1, event_id);
    int status = SQLITE_ERROR;
    *joined = false;
    while (ready && (status = sqlite3_step(query)) == SQLITE_ROW) {
        const char *user_id = column_text(query, 0);
        struct json_object *entry = json_object_new_string(user_id);
        if (!entry || json_object_array_add(people, entry) != 0) {
            json_object_put(entry);
            ready = false;
        } else if (strcmp(user_id, viewer) == 0) {
            *joined = true;
        }
    }
    sqlite3_finalize(query);
    if (ready && status == SQLITE_DONE)
        return people;
    json_object_put(people);
    return NULL;
}

static bool add_participation_status(sqlite3 *db, struct json_object *event,
                                     const char *id, const char *user)
{
    sqlite3_stmt *query = NULL;
    bool ok = sqlite3_prepare_v2(db,
        "SELECT (SELECT status FROM join_requests WHERE event_id=?1 AND user_id=?2"
        " ORDER BY rowid DESC LIMIT 1),(SELECT status FROM invitations WHERE event_id=?1 AND user_id=?2)",
        -1, &query, NULL) == SQLITE_OK && bind_text(query, 1, id) && bind_text(query, 2, user)
        && sqlite3_step(query) == SQLITE_ROW;
    if (ok && sqlite3_column_type(query, 0) != SQLITE_NULL)
        ok = add_field(event, "request", json_object_new_string(column_text(query, 0)));
    if (ok && sqlite3_column_type(query, 1) != SQLITE_NULL)
        ok = add_field(event, "invitation", json_object_new_string(column_text(query, 1)));
    sqlite3_finalize(query);
    return ok;
}

static struct json_object *event_row(sqlite3 *db, sqlite3_stmt *row, const char *viewer)
{
    static const char *const keys[] = {
        "id", "title", "description", "location", "startsAt", "visibility", "category", "area"
    };
    struct json_object *event = json_object_new_object();
    if (!event)
        return NULL;
    for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); ++i) {
        if (!add_field(event, keys[i], json_object_new_string(column_text(row, (int)i))))
            goto fail;
    }
    const char *cover = column_text(row, 8);
    if ((*cover && !add_field(event, "cover", json_object_new_string(cover)))
        || !add_field(event, "ownerName", json_object_new_string(column_text(row, 11)))
        || !add_field(event, "attendeeCount", json_object_new_int64(sqlite3_column_int64(row, 12))))
        goto fail;
    if (viewer) {
        bool joined;
        struct json_object *people = attendees(db, column_text(row, 0), viewer, &joined);
        if (!add_field(event, "attendees", people)
            || !add_field(event, "joined", json_object_new_boolean(joined))
            || !add_field(event, "owner", json_object_new_string(column_text(row, 9)))
            || !add_field(event, "createdAt", json_object_new_string(column_text(row, 10)))
            || !add_participation_status(db, event, column_text(row, 0), viewer))
            goto fail;
    }
    return event;
fail:
    json_object_put(event);
    return NULL;
}

static struct action_result list_events(sqlite3 *db, const char *viewer)
{
    static const char public_sql[] = "SELECT " EVENT_COLUMNS EVENT_TABLE
        "WHERE e.visibility='public' ORDER BY e.rowid DESC";
    static const char member_sql[] = "SELECT " EVENT_COLUMNS EVENT_TABLE
        "WHERE e.visibility='public' OR e.owner=?1 OR EXISTS("
        " SELECT 1 FROM event_attendees a WHERE a.event_id=e.id AND a.user_id=?1)"
        " OR EXISTS(SELECT 1 FROM invitations i WHERE i.event_id=e.id AND i.user_id=?1"
        " AND i.status IN ('pending','accepted'))"
        " ORDER BY e.rowid DESC";
    sqlite3_stmt *query = NULL;
    struct json_object *data = json_object_new_array();
    bool ready = data && sqlite3_prepare_v2(db, viewer ? member_sql : public_sql,
                                           -1, &query, NULL) == SQLITE_OK
        && (!viewer || bind_text(query, 1, viewer));
    int status = SQLITE_ERROR;
    /* Leave room for the enclosing response and a JSON Lines request ID. */
    size_t bytes = EVENTLY_LINE_LIMIT + 64;
    const char *error = event_error;
    while (ready && (status = sqlite3_step(query)) == SQLITE_ROW) {
        struct json_object *event = event_row(db, query, viewer);
        size_t length = 0;
        const char *serialized = event
            ? json_object_to_json_string_length(event, JSON_C_TO_STRING_NOSLASHESCAPE, &length)
            : NULL;
        bytes += length + 1;
        if (bytes >= EVENTLY_OUTPUT_LIMIT)
            error = "Danh sách sự kiện vượt quá giới hạn phản hồi.";
        if (!serialized || bytes >= EVENTLY_OUTPUT_LIMIT || json_object_array_add(data, event) != 0) {
            json_object_put(event);
            ready = false;
        }
    }
    sqlite3_finalize(query);
    if (ready && status == SQLITE_DONE)
        return result(data, event_error);
    json_object_put(data);
    return result(NULL, error);
}

struct json_object *events_read(sqlite3 *db, const char *id, const char *owner)
{
    sqlite3_stmt *query = NULL;
    struct json_object *data = NULL;
    if (sqlite3_prepare_v2(db, "SELECT " EVENT_COLUMNS EVENT_TABLE "WHERE e.id=?1 AND e.owner=?2",
                           -1, &query, NULL) == SQLITE_OK
        && bind_text(query, 1, id) && bind_text(query, 2, owner)
        && sqlite3_step(query) == SQLITE_ROW)
        data = event_row(db, query, owner);
    sqlite3_finalize(query);
    return data;
}

static bool include_owner(sqlite3 *db, const char *id, const char *owner)
{
    sqlite3_stmt *query = NULL;
    bool saved = sqlite3_prepare_v2(db, "INSERT INTO event_attendees(event_id,user_id) VALUES(?1,?2)",
                                      -1, &query, NULL) == SQLITE_OK
        && bind_text(query, 1, id) && bind_text(query, 2, owner) && sqlite3_step(query) == SQLITE_DONE;
    sqlite3_finalize(query);
    return saved;
}

static struct action_result mutate_event(sqlite3 *db, const char *action, const char *owner,
                                         struct json_object *payload)
{
    static const char insert[] = "INSERT INTO events(id,owner,title,description,location,starts_at,"
        "visibility,category,area) VALUES(?1,?2,?3,?4,?5,?6,?7,coalesce(?8,'other'),coalesce(?9,''))";
    static const char update[] = "UPDATE events SET title=?3,description=?4,location=?5,starts_at=?6,"
        "visibility=?7,category=coalesce(?8,category),area=coalesce(?9,area) WHERE id=?1 AND owner=?2";
    static const char remove[] = "DELETE FROM events WHERE id=?1 AND owner=?2";
    struct event_input fields;
    bool creating = strcmp(action, "event-create") == 0;
    bool removing = strcmp(action, "event-delete") == 0;
    if (!removing && !event_fields(&fields, payload))
        return result(NULL, "Vui lòng nhập tên, địa điểm và thời gian UTC hợp lệ.");
    char generated[37];
    if (creating && !uuid(generated))
        return result(NULL, event_error);
    const char *id = creating ? generated : string_field(payload, "id");
    if (!id || !*id)
        return result(NULL, event_missing);
    if (!execute_sql(db, "BEGIN IMMEDIATE"))
        return result(NULL, event_error);

    sqlite3_stmt *query = NULL;
    bool saved = sqlite3_prepare_v2(db, creating ? insert : removing ? remove : update,
                                   -1, &query, NULL) == SQLITE_OK
        && (removing ? bind_text(query, 1, id) && bind_text(query, 2, owner)
                     : bind_event(query, &fields, id, owner))
        && sqlite3_step(query) == SQLITE_DONE;
    int changes = saved ? sqlite3_changes(db) : 0;
    sqlite3_finalize(query);

    const char *audit_action = creating ? "event.create" : removing ? "event.delete" : "event.update";
    if (changes && (!creating || include_owner(db, id, owner))
        && audit_detail(db, owner, audit_action, "eventId", id)) {
        struct json_object *data = removing ? ok_object() : events_read(db, id, owner);
        if (data && execute_sql(db, "COMMIT"))
            return result(data, event_error);
        json_object_put(data);
    }
    execute_sql(db, "ROLLBACK");
    return result(NULL, saved && !changes ? event_missing : event_error);
}

bool is_event_action(const char *action)
{
    return strcmp(action, "events") == 0 || strcmp(action, "public-events") == 0
        || strcmp(action, "event-create") == 0 || strcmp(action, "event-update") == 0
        || strcmp(action, "event-delete") == 0;
}

struct action_result events_execute(sqlite3 *db, const char *action, struct json_object *payload,
                                    const char *user_id)
{
    if (strcmp(action, "events") == 0 || strcmp(action, "public-events") == 0)
        return list_events(db, user_id);
    return mutate_event(db, action, user_id, payload);
}
