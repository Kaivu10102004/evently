#include "../src/database.h"
#include "../src/jsonl.h"
#include "../src/support.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

#define CHECK(value) do { if (!(value)) { fprintf(stderr, "%d: %s\n", __LINE__, #value); exit(EXIT_FAILURE); } } while (0)

static struct json_object *call(sqlite3 *db, const char *body, const char *token, int expected)
{
    int status = 0;
    struct response_metadata metadata;
    struct json_object *response = api_respond(db, body, strlen(body), token, &status, &metadata);
    CHECK(metadata.action);
    if (!response || status != expected) {
        fprintf(stderr, "Expected status %d, got %d for %s\n", expected, status, body);
        exit(EXIT_FAILURE);
    }
    CHECK(json_object_get_boolean(json_object_object_get(response, "ok")) == (expected == 200));
    return response;
}

static void expect(sqlite3 *db, const char *body, const char *token, int status)
{
    json_object_put(call(db, body, token, status));
}

static sqlite3_int64 scalar(sqlite3 *db, const char *sql)
{
    sqlite3_stmt *query = NULL;
    CHECK(sqlite3_prepare_v2(db, sql, -1, &query, NULL) == SQLITE_OK);
    CHECK(sqlite3_step(query) == SQLITE_ROW);
    sqlite3_int64 value = sqlite3_column_int64(query, 0);
    sqlite3_finalize(query);
    return value;
}

static struct json_object *related(sqlite3 *db, const char *action, const char *token,
                                   const char *key, const char *id, bool accept)
{
    char body[320];
    int length = snprintf(body, sizeof(body),
        "{\"action\":\"%s\",\"payload\":{\"%s\":\"%s\",\"accept\":%s}}",
        action, key, id, accept ? "true" : "false");
    CHECK(length > 0 && (size_t)length < sizeof(body));
    return call(db, body, token, 200);
}

static struct json_object *first_result(struct json_object *response)
{
    struct json_object *array = json_object_object_get(response, "data");
    CHECK(json_object_is_type(array, json_type_array) && json_object_array_length(array) == 1);
    return json_object_array_get_idx(array, 0);
}

static void verify_member_flows(sqlite3 *db, const char *owner_token)
{
    const char *guest_register = "{\"action\":\"register\",\"payload\":{\"name\":\"Mai\","
                                 "\"email\":\"mai@example.test\",\"password\":\"password-123\"}}";
    struct json_object *account = call(db, guest_register, NULL, 200);
    struct json_object *account_data = json_object_object_get(account, "data");
    const char *guest_token = string_field(account_data, "token");
    const char *guest_id = string_field(json_object_object_get(account_data, "user"), "id");
    CHECK(guest_token && guest_id);
    expect(db, "{\"action\":\"login\",\"payload\":{\"email\":\"mai@example.test\",\"password\":\"wrong\"}}", NULL, 401);
    expect(db, "{\"action\":\"profile-update\",\"payload\":{\"name\":\"Mai Nguyễn\",\"bio\":\"Kiểm thử\"}}", guest_token, 200);

    json_object_put(related(db, "friend-request", owner_token, "userId", guest_id, false));
    struct json_object *friends = call(db, "{\"action\":\"friend-requests\"}", guest_token, 200);
    json_object_put(related(db, "friend-respond", guest_token, "requestId",
                            string_field(first_result(friends), "id"), true));
    json_object_put(friends);
    friends = call(db, "{\"action\":\"friends\"}", owner_token, 200);
    CHECK(strcmp(string_field(first_result(friends), "id"), guest_id) == 0);
    json_object_put(friends);

    struct json_object *created = call(db, "{\"action\":\"event-create\",\"payload\":{"
        "\"title\":\"Hẹn cà phê\",\"location\":\"Hà Nội\",\"startsAt\":\"2099-03-01T08:00:00Z\","
        "\"category\":\"social\",\"area\":\"Tây Hồ\"}}", owner_token, 200);
    const char *event_id = string_field(json_object_object_get(created, "data"), "id");
    char body[320];
    CHECK(event_id);
    int length = snprintf(body, sizeof(body), "{\"action\":\"event-update\",\"payload\":{\"id\":\"%s\","
        "\"title\":\"Hẹn cà phê\",\"location\":\"Tây Hồ\",\"startsAt\":\"2099-03-01T08:00:00Z\"}}", event_id);
    CHECK(length > 0 && (size_t)length < sizeof(body));
    expect(db, body, owner_token, 200);
    json_object_put(related(db, "join-request", guest_token, "eventId", event_id, false));
    struct json_object *requests = call(db, "{\"action\":\"join-requests\"}", owner_token, 200);
    json_object_put(related(db, "join-respond", owner_token, "requestId",
                            string_field(first_result(requests), "id"), true));
    json_object_put(requests);
    struct json_object *events = call(db, "{\"action\":\"events\"}", guest_token, 200);
    CHECK(json_object_get_boolean(json_object_object_get(first_result(events), "joined")));
    CHECK(strcmp(string_field(first_result(events), "request"), "accepted") == 0);
    json_object_put(events);
    json_object_put(related(db, "event-delete", owner_token, "id", event_id, false));
    json_object_put(created);

    created = call(db, "{\"action\":\"event-create\",\"payload\":{\"title\":\"Gặp riêng\","
        "\"location\":\"Hà Nội\",\"startsAt\":\"2099-03-01T08:00:00Z\",\"visibility\":\"private\"}}", owner_token, 200);
    event_id = string_field(json_object_object_get(created, "data"), "id");
    CHECK(event_id);
    length = snprintf(body, sizeof(body), "{\"action\":\"invite\",\"payload\":{\"eventId\":\"%s\",\"userId\":\"%s\"}}",
        event_id, guest_id);
    CHECK(length > 0 && (size_t)length < sizeof(body));
    expect(db, body, owner_token, 200);
    struct json_object *inbox = call(db, "{\"action\":\"inbox\"}", guest_token, 200);
    struct json_object *invites = json_object_object_get(json_object_object_get(inbox, "data"), "invitations");
    CHECK(json_object_array_length(invites) == 1);
    json_object_put(related(db, "invitation-respond", guest_token, "invitationId",
                            string_field(json_object_array_get_idx(invites, 0), "id"), true));
    json_object_put(inbox);
    events = call(db, "{\"action\":\"events\"}", guest_token, 200);
    CHECK(strcmp(string_field(first_result(events), "invitation"), "accepted") == 0);
    json_object_put(events);
    json_object_put(related(db, "event-delete", owner_token, "id", event_id, false));
    json_object_put(created);
    json_object_put(related(db, "friend-remove", owner_token, "userId", guest_id, false));
    expect(db, "{\"action\":\"activity\"}", guest_token, 200);
    expect(db, "{\"action\":\"login\",\"payload\":{\"email\":\"mai@example.test\",\"password\":\"password-123\"}}", NULL, 200);
    expect(db, "{\"action\":\"logout\"}", guest_token, 200);
    json_object_put(account);
}

static void verify_admin_flows(sqlite3 *db, const char *admin_token)
{
    expect(db, "{\"action\":\"admin-summary\"}", NULL, 401);
    expect(db, "{\"action\":\"admin-summary\"}", admin_token, 403);
    CHECK(execute_sql(db, "INSERT INTO admin_accounts(user_id) SELECT id FROM users WHERE email='linh@example.test'"));
    expect(db, "{\"action\":\"admin-summary\"}", admin_token, 200);
    expect(db, "{\"action\":\"admin-reset-test\"}", admin_token, 404);

    struct json_object *target = call(db, "{\"action\":\"register\",\"payload\":{"
        "\"name\":\"Before reset\",\"email\":\"test@gmail.com\",\"password\":\"fixture-pass\"}}", NULL, 200);
    const char *token = string_field(json_object_object_get(target, "data"), "token");
    CHECK(token);
    expect(db, "{\"action\":\"admin-reset-test\"}", token, 403);
    expect(db, "{\"action\":\"profile-update\",\"payload\":{\"name\":\"Before reset\",\"bio\":\"Test bio\"}}", token, 200);
    expect(db, "{\"action\":\"event-create\",\"payload\":{"
               "\"title\":\"Keep on rollback\",\"location\":\"Hà Nội\",\"startsAt\":\"2099-01-01T08:00:00Z\"}}",
           token, 200);

    CHECK(execute_sql(db, "BEGIN"));
    expect(db, "{\"action\":\"admin-reset-test\"}", admin_token, 500);
    CHECK(execute_sql(db, "ROLLBACK"));
    CHECK(execute_sql(db, "CREATE TRIGGER deny_admin_audit BEFORE INSERT ON activity_logs"
                          " WHEN new.action='admin.reset-test' BEGIN SELECT RAISE(ABORT,'test'); END"));
    expect(db, "{\"action\":\"admin-reset-test\"}", admin_token, 500);
    CHECK(scalar(db, "SELECT count(*) FROM users WHERE email='test@gmail.com' AND bio='Test bio'") == 1);
    CHECK(scalar(db, "SELECT count(*) FROM events WHERE title='Keep on rollback'") == 1);
    expect(db, "{\"action\":\"me\"}", token, 200);
    CHECK(execute_sql(db, "DROP TRIGGER deny_admin_audit"));

    struct json_object *reset = call(db, "{\"action\":\"admin-reset-test\"}", admin_token, 200);
    struct json_object *data = json_object_object_get(reset, "data");
    struct json_object *account = json_object_object_get(data, "testAccount");
    CHECK(strcmp(string_field(account, "name"), "Minh An Kiểm Thử") == 0);
    CHECK(strcmp(string_field(account, "bio"), "") == 0);
    CHECK(json_object_get_int(json_object_object_get(data, "revokedSessions")) == 1);
    expect(db, "{\"action\":\"me\"}", token, 401);
    json_object_put(reset);
    json_object_put(target);
}

int main(void)
{
    char filename[] = "/tmp/evently-services.XXXXXX";
    int fd = mkstemp(filename);
    CHECK(fd >= 0);
    close(fd);
    CHECK(database_initialize(filename) == 0);
    sqlite3 *db = database_open(filename);
    CHECK(db);
    CHECK(utf16_length("a🙂", strlen("a🙂")) == 3);
    char trimmed[10];
    CHECK(!normalized(trimmed, NULL, 3));
    CHECK(normalized(trimmed, " a🙂 ", 3) && strcmp(trimmed, "a🙂") == 0);
    CHECK(!normalized(trimmed, "a🙂", 2));

    expect(db, "{\"action\":\"register\"}", NULL, 400);
    expect(db, "{\"action\":\"login\"}", NULL, 401);
    expect(db, "{\"action\":\"login\",\"payload\":{\"email\":\"unknown@example.test\","
               "\"password\":\"password-123\"}}", NULL, 401);
    const char *registration = "{\"action\":\"register\",\"payload\":{\"name\":\"Thảo Linh\","
                               "\"email\":\"  LINH@example.test  \",\"password\":\"password-123\"}}";
    const char *login = "{\"action\":\"login\",\"payload\":{\"email\":\"linh@example.test\","
                        "\"password\":\"password-123\"}}";
    CHECK(execute_sql(db, "CREATE TRIGGER deny_audit BEFORE INSERT ON activity_logs "
                          "BEGIN SELECT RAISE(ABORT,'test'); END"));
    expect(db, registration, NULL, 500);
    CHECK(scalar(db, "SELECT count(*) FROM users") == 0);
    CHECK(scalar(db, "SELECT count(*) FROM sessions") == 0);
    CHECK(execute_sql(db, "DROP TRIGGER deny_audit"));

    struct json_object *user = call(db, registration, NULL, 200);
    struct json_object *data = json_object_object_get(user, "data");
    const char *token = string_field(data, "token");
    CHECK(token && strlen(token) == 64);
    CHECK(strcmp(string_field(json_object_object_get(data, "user"), "email"), "linh@example.test") == 0);
    CHECK(execute_sql(db, "CREATE TRIGGER deny_audit BEFORE INSERT ON activity_logs "
                          "BEGIN SELECT RAISE(ABORT,'test'); END"));
    expect(db, login, NULL, 500);
    expect(db, "{\"action\":\"logout\"}", token, 500);
    expect(db, "{\"action\":\"me\"}", token, 200);
    const char *event = "{\"action\":\"event-create\",\"payload\":{\"title\":\"Demo\","
                        "\"location\":\"Hà Nội\",\"startsAt\":\"2032-02-29T08:00:00Z\"}}";
    expect(db, event, token, 400);
    CHECK(scalar(db, "SELECT count(*) FROM events") == 0);
    CHECK(scalar(db, "SELECT count(*) FROM sessions") == 1);
    CHECK(execute_sql(db, "DROP TRIGGER deny_audit"));
    CHECK(execute_sql(db, "CREATE TRIGGER deny_profile BEFORE UPDATE ON users "
                          "BEGIN SELECT RAISE(ABORT,'test'); END"));
    expect(db, "{\"action\":\"profile-update\",\"payload\":{\"name\":\"Mai\"}}", token, 500);
    CHECK(execute_sql(db, "DROP TRIGGER deny_profile"));

    expect(db, "{\"action\":\"event-create\",\"payload\":{\"title\":\"a\",\"location\":\"b\",\"startsAt\":\"2032/01/01T08:00:00Z\"}}", token, 400);
    expect(db, "{\"action\":\"event-create\",\"payload\":{\"title\":\"a\",\"location\":\"b\",\"startsAt\":\"2032-00-01T08:00:00Z\"}}", token, 400);
    expect(db, "{\"action\":\"event-create\",\"payload\":{\"title\":\"a\",\"location\":\"b\",\"startsAt\":\"2025\"}}", token, 400);
    expect(db, "{\"action\":\"event-delete\"}", token, 400);
    expect(db, "{\"action\":\"join-request\"}", token, 400);
    expect(db, "{\"action\":\"join-respond\",\"payload\":{\"requestId\":\"x\",\"accept\":\"yes\"}}", token, 400);
    expect(db, "{\"action\":\"friend-request\"}", token, 400);
    expect(db, "{\"action\":\"friend-remove\"}", token, 400);
    expect(db, "{\"action\":\"friend-respond\",\"payload\":{\"requestId\":\"x\",\"accept\":\"yes\"}}", token, 400);
    expect(db, "{\"action\":\"invite\"}", token, 400);
    expect(db, "{\"action\":\"invitation-respond\"}", token, 400);

    CHECK(execute_sql(db, "BEGIN"));
    expect(db, login, NULL, 500);
    expect(db, "{\"action\":\"logout\"}", token, 500);
    expect(db, event, token, 400);
    expect(db, "{\"action\":\"inbox\"}", token, 400);
    expect(db, "{\"action\":\"join-request\",\"payload\":{\"eventId\":\"x\"}}", token, 400);
    expect(db, "{\"action\":\"join-respond\",\"payload\":{\"requestId\":\"x\",\"accept\":true}}", token, 400);
    expect(db, "{\"action\":\"friend-request\",\"payload\":{\"userId\":\"x\"}}", token, 400);
    expect(db, "{\"action\":\"friend-remove\",\"payload\":{\"userId\":\"x\"}}", token, 400);
    expect(db, "{\"action\":\"friend-respond\",\"payload\":{\"requestId\":\"x\",\"accept\":true}}", token, 400);
    expect(db, "{\"action\":\"invite\",\"payload\":{\"eventId\":\"x\",\"userId\":\"y\"}}", token, 400);
    expect(db, "{\"action\":\"invitation-respond\",\"payload\":{\"invitationId\":\"x\",\"accept\":true}}", token, 400);
    CHECK(execute_sql(db, "ROLLBACK"));
    verify_member_flows(db, token);
    verify_admin_flows(db, token);

    CHECK(execute_sql(db,
        "WITH RECURSIVE counter(n) AS (VALUES(1) UNION ALL SELECT n+1 FROM counter WHERE n<32)"
        " INSERT INTO events(id,owner,title,description,location,starts_at,visibility,category,area,cover)"
        " SELECT 'large-'||n,(SELECT id FROM users WHERE email='linh@example.test'),'title',hex(zeroblob(4096)),"
        " 'location','2099-01-01T08:00:00Z','public','other','','/assets/events/books.svg' FROM counter"));
    expect(db, "{\"action\":\"public-events\"}", NULL, 400);
    CHECK(execute_sql(db,
        "WITH RECURSIVE counter(n) AS (VALUES(1) UNION ALL SELECT n+1 FROM counter WHERE n<32)"
        " INSERT INTO users(id,name,email,salt,password_hash)"
        " SELECT 'peer-'||n,hex(zeroblob(4096)),'peer-'||n||'@example.test','','' FROM counter"));
    expect(db, "{\"action\":\"users\"}", token, 400);
    CHECK(execute_sql(db,
        "INSERT INTO join_requests(id,event_id,user_id,status)"
        " SELECT 'req-'||id,'large-1',id,'pending' FROM users WHERE id LIKE 'peer-%'"));
    expect(db, "{\"action\":\"join-requests\"}", token, 400);
    CHECK(execute_sql(db, "ALTER TABLE users RENAME TO archived_users"));
    expect(db, login, NULL, 500);
    expect(db, "{\"action\":\"me\"}", token, 500);
    json_object_put(user);
    CHECK(sqlite3_close(db) == SQLITE_OK);
    CHECK(unlink(filename) == 0);
    return EXIT_SUCCESS;
}
