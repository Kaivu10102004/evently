#include "admin.h"

#include <string.h>

static const char admin_error[] = "Không thể xử lý dữ liệu quản trị.";

static struct action_result failure(const char *message, int status)
{
    return (struct action_result){.error = message, .status = status};
}

static struct json_object *summary(sqlite3 *db)
{
    static const char sql[] =
        "SELECT (SELECT count(*) FROM users),"
        " (SELECT count(*) FROM sessions WHERE expires_at>unixepoch('now')*1000),"
        " (SELECT count(*) FROM events WHERE visibility='public'),"
        " (SELECT count(*) FROM events WHERE visibility='private'),"
        " (SELECT count(*) FROM join_requests r JOIN events e ON e.id=r.event_id"
        "  WHERE r.status='pending' AND e.visibility='public' AND julianday(e.starts_at)>julianday('now')),"
        " (SELECT count(*) FROM friend_requests),"
        " (SELECT count(*) FROM invitations WHERE status='pending'),"
        " (SELECT count(*) FROM activity_logs),(SELECT count(*) FROM client_exchanges),"
        " t.name,t.bio,t.email,"
        " (SELECT count(*) FROM sessions s WHERE s.user_id=t.id AND s.expires_at>unixepoch('now')*1000)"
        " FROM (SELECT 1) LEFT JOIN users t ON t.email='test@gmail.com'"
        " AND NOT EXISTS(SELECT 1 FROM admin_accounts a WHERE a.user_id=t.id)";
    static const char *const keys[] = {
        "users", "activeSessions", "publicEvents", "privateEvents", "pendingJoinRequests",
        "pendingFriendRequests", "pendingInvitations", "activities", "exchanges"
    };
    sqlite3_stmt *query = NULL;
    struct json_object *data = NULL;
    if (sqlite3_prepare_v2(db, sql, -1, &query, NULL) != SQLITE_OK
        || sqlite3_step(query) != SQLITE_ROW)
        goto done;
    data = json_object_new_object();
    if (!data)
        goto done;
    for (size_t i = 0; i < sizeof(keys) / sizeof(*keys); ++i) {
        if (!add_field(data, keys[i], json_object_new_int64(sqlite3_column_int64(query, (int)i))))
            goto fail;
    }
    if (sqlite3_column_type(query, 9) != SQLITE_NULL) {
        struct json_object *account = json_object_new_object();
        if (!account)
            goto fail;
        if (!add_field(account, "name", json_object_new_string(column_text(query, 9)))
            || !add_field(account, "bio", json_object_new_string(column_text(query, 10)))
            || !add_field(account, "email", json_object_new_string(column_text(query, 11)))
            || !add_field(account, "activeSessions", json_object_new_int64(sqlite3_column_int64(query, 12)))) {
            json_object_put(account);
            goto fail;
        }
        if (!add_field(data, "testAccount", account))
            goto fail;
    }
    goto done;

fail:
    json_object_put(data);
    data = NULL;
done:
    sqlite3_finalize(query);
    return data;
}

static bool apply_fixture(sqlite3 *db, const char *sql, const char *test_id)
{
    sqlite3_stmt *query = NULL;
    bool applied = sqlite3_prepare_v2(db, sql, -1, &query, NULL) == SQLITE_OK
        && bind_text(query, 1, test_id) && sqlite3_step(query) == SQLITE_DONE;
    sqlite3_finalize(query);
    return applied;
}

/* Stable IDs reconnect the restored demo events to prior activity records. */
#define TEST_APPROVAL "'7bdab763-f485-4654-8db4-bc548dffafa9'"
#define TEST_DINNER "'8286a00a-409b-4f5f-ac05-0f157aa26475'"
#define TEST_EDIT "'90714143-1e7e-40ce-97bc-56dd3f876b81'"
#define PEER_FILM "'ef67978b-724c-4792-a75b-c20c4f98647a'"
#define PEER_BOOKS "'ebf3d54a-ad59-4681-b24b-84aedd065489'"
#define PEER_PENDING "'489d08e8-18f8-42d9-ad87-e86a48e27017'"
#define PEER_ACCEPTED "'482e7db4-785d-4f7d-a691-df6c8cd0c279'"
#define PEER_DECLINED "'5c35c60c-9234-4f95-b84a-bcf915de8b8b'"

static bool restore_test_data(sqlite3 *db, const char *test_id)
{
    static const char *const statements[] = {
        "DELETE FROM events WHERE owner=?1",
        "DELETE FROM event_attendees WHERE user_id=?1",
        "DELETE FROM join_requests WHERE user_id=?1",
        "DELETE FROM invitations WHERE user_id=?1 OR from_id=?1",
        "DELETE FROM friendships WHERE first_id=?1 OR second_id=?1",
        "DELETE FROM friend_requests WHERE from_id=?1 OR to_id=?1",
        "WITH fixture(id,email,title,visibility,delay) AS (VALUES"
        " (" TEST_APPROVAL ",'test@gmail.com','Rubric · Duyệt yêu cầu tham gia','public','+4 days'),"
        " (" TEST_DINNER ",'test@gmail.com','Rubric · Bữa tối riêng','private','+5 days'),"
        " (" TEST_EDIT ",'test@gmail.com','Rubric · Sự kiện để sửa hoặc xóa','public','+7 days'),"
        " (" PEER_FILM ",'an@demo.evently.test','Rubric · Đêm phim riêng','private','+3 days'),"
        " (" PEER_BOOKS ",'mai@demo.evently.test','Rubric · Đọc sách cùng Mai','public','+4 days'),"
        " (" PEER_PENDING ",'linh@demo.evently.test','Rubric · Gặp gỡ đang chờ duyệt','public','+5 days'),"
        " (" PEER_ACCEPTED ",'an@demo.evently.test','Rubric · Dạo hồ đã tham gia','public','+6 days'),"
        " (" PEER_DECLINED ",'mai@demo.evently.test','Rubric · Thử gửi lại yêu cầu','public','+7 days'))"
        " INSERT INTO events(id,owner,title,description,location,starts_at,visibility,category,area)"
        " SELECT f.id,u.id,f.title,'Sự kiện demo để thử nghiệm các thao tác của Evently.',"
        " 'Hà Nội, Việt Nam',strftime('%Y-%m-%dT%H:%M:%fZ','now',f.delay),f.visibility,'social','Tây Hồ'"
        " FROM fixture f JOIN users u ON u.email=f.email"
        " WHERE f.email<>'test@gmail.com' OR u.id=?1"
        " ON CONFLICT(id) DO UPDATE SET starts_at=excluded.starts_at"
        " WHERE events.owner=excluded.owner AND julianday(events.starts_at)<=julianday('now')",
        "INSERT INTO friendships(first_id,second_id)"
        " SELECT min(?1,id),max(?1,id) FROM users"
        " WHERE email IN ('linh@demo.evently.test','an@demo.evently.test','mai@demo.evently.test')",
        "INSERT INTO friend_requests(id,from_id,to_id)"
        " SELECT lower(hex(randomblob(16))), CASE WHEN email='tung@demo.evently.test' THEN ?1 ELSE id END,"
        " CASE WHEN email='tung@demo.evently.test' THEN id ELSE ?1 END FROM users"
        " WHERE email IN ('vy@demo.evently.test','ha@demo.evently.test','tung@demo.evently.test')",
        "INSERT INTO invitations(id,event_id,from_id,user_id,status)"
        " SELECT lower(hex(randomblob(16))),e.id,e.owner,?1,'pending' FROM events e"
        " JOIN users u ON u.id=e.owner WHERE e.id=" PEER_FILM " AND u.email='an@demo.evently.test'",
        "WITH fixture(event_id,email,status) AS (VALUES"
        " (" PEER_PENDING ",'linh@demo.evently.test','pending'),"
        " (" PEER_ACCEPTED ",'an@demo.evently.test','accepted'),"
        " (" PEER_DECLINED ",'mai@demo.evently.test','declined'))"
        " INSERT INTO join_requests(id,event_id,user_id,status)"
        " SELECT lower(hex(randomblob(16))),e.id,?1,f.status FROM fixture f"
        " JOIN events e ON e.id=f.event_id JOIN users u ON u.id=e.owner AND u.email=f.email",
        "INSERT INTO join_requests(id,event_id,user_id,status)"
        " SELECT lower(hex(randomblob(16))),e.id,u.id,'pending' FROM events e CROSS JOIN users u"
        " WHERE e.id=" TEST_APPROVAL " AND e.owner=?1"
        " AND u.email IN ('vy@demo.evently.test','ha@demo.evently.test')",
        "INSERT OR IGNORE INTO event_attendees(event_id,user_id)"
        " SELECT e.id,e.owner FROM events e JOIN users u ON u.id=e.owner WHERE e.owner=?1"
        " OR (e.id IN (" PEER_FILM "," PEER_ACCEPTED ") AND u.email='an@demo.evently.test')"
        " OR (e.id IN (" PEER_BOOKS "," PEER_DECLINED ") AND u.email='mai@demo.evently.test')"
        " OR (e.id=" PEER_PENDING " AND u.email='linh@demo.evently.test')",
        ("INSERT INTO event_attendees(event_id,user_id)"
         " SELECT event_id,?1 FROM join_requests WHERE user_id=?1 AND status='accepted'"),
    };
    for (size_t i = 0; i < sizeof(statements) / sizeof(*statements); ++i) {
        if (!apply_fixture(db, statements[i], test_id))
            return false;
    }
    return true;
}

static struct action_result reset_test(sqlite3 *db, const char *actor)
{
    if (!execute_sql(db, "BEGIN IMMEDIATE"))
        return failure(admin_error, 500);

    sqlite3_stmt *query = NULL;
    int status = SQLITE_ERROR;
    char *test_id = NULL;
    if (sqlite3_prepare_v2(db, "UPDATE users SET name='Minh An Kiểm Thử',bio=''"
                           " WHERE email='test@gmail.com' AND NOT EXISTS("
                           " SELECT 1 FROM admin_accounts a WHERE a.user_id=users.id)"
                           " RETURNING id", -1, &query, NULL) == SQLITE_OK) {
        status = sqlite3_step(query);
        if (status == SQLITE_ROW)
            test_id = sqlite3_mprintf("%s", column_text(query, 0));
    }
    sqlite3_finalize(query);

    query = NULL;
    struct json_object *data = NULL;
    if (test_id && sqlite3_prepare_v2(db, "DELETE FROM sessions WHERE user_id=?1",
                                     -1, &query, NULL) == SQLITE_OK
        && bind_text(query, 1, test_id) && sqlite3_step(query) == SQLITE_DONE) {
        int revoked = sqlite3_changes(db);
        if (restore_test_data(db, test_id)
            && audit_detail(db, actor, "admin.reset-test", "userId", test_id)) {
            data = summary(db);
            if (data && !add_field(data, "revokedSessions", json_object_new_int(revoked))) {
                json_object_put(data);
                data = NULL;
            }
        }
    }
    sqlite3_finalize(query);
    sqlite3_free(test_id);
    if (data && execute_sql(db, "COMMIT"))
        return (struct action_result){.data = data};

    json_object_put(data);
    execute_sql(db, "ROLLBACK");
    if (status == SQLITE_DONE)
        return failure("Không tìm thấy tài khoản thử.", 404);
    return failure(admin_error, 500);
}

bool is_admin_action(const char *action)
{
    return strcmp(action, "admin-summary") == 0 || strcmp(action, "admin-reset-test") == 0;
}

struct action_result admin_execute(sqlite3 *db, const char *action, const char *actor)
{
    if (strcmp(action, "admin-reset-test") == 0)
        return reset_test(db, actor);
    struct json_object *data = summary(db);
    return data ? (struct action_result){.data = data} : failure(admin_error, 500);
}
