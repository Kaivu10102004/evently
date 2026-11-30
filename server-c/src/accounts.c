#include "accounts.h"

#include <json-c/json.h>
#include <openssl/crypto.h>
#include <openssl/evp.h>
#include <openssl/rand.h>
#include <openssl/sha.h>
#include <stdio.h>
#include <stdbool.h>
#include <string.h>
#include <time.h>

enum {
    NAME_LIMIT = 80,
    BIO_LIMIT = 200,
    EMAIL_LIMIT = 254,
    PASSWORD_LIMIT = 1024,
    TOKEN_BYTES = 32,
    SALT_BYTES = 16,
    HASH_BYTES = 64,
    SESSION_SECONDS = 30 * 24 * 60 * 60
};

static const char storage_error[] = "Không thể lưu dữ liệu tài khoản.";
static const char need_session[] = "Vui lòng đăng nhập để tiếp tục.";
static const char bad_credentials[] = "Email hoặc mật khẩu chưa chính xác.";

static struct action_result failure(const char *message)
{
    int status = message == need_session || message == bad_credentials ? 401
        : message == storage_error ? 500 : 400;
    return (struct action_result){.error = message, .status = status};
}

static struct action_result success(struct json_object *data)
{
    return data ? (struct action_result){.data = data} : failure(storage_error);
}

static bool email_field(char output[EMAIL_LIMIT + 1], struct json_object *payload)
{
    const char *email = string_field(payload, "email");
    if (!email)
        return false;
    while (byte_space(*email))
        ++email;
    size_t length = strlen(email);
    while (length && byte_space(email[length - 1]))
        --length;
    if (!length || length > EMAIL_LIMIT)
        return false;
    for (size_t i = 0; i < length; ++i) {
        char value = email[i];
        output[i] = value >= 'A' && value <= 'Z' ? (char)(value + 'a' - 'A') : value;
    }
    output[length] = '\0';
    return true;
}

static bool random_hex(char *output, int length)
{
    unsigned char bytes[TOKEN_BYTES];
    if (RAND_bytes(bytes, length) != 1)
        return false;
    hexadecimal(output, bytes, (size_t)length);
    OPENSSL_cleanse(bytes, sizeof(bytes));
    return true;
}

static bool password_hash(char output[HASH_BYTES * 2 + 1], const char *password, const char *salt)
{
    unsigned char key[HASH_BYTES];
    /* The Node server gives scrypt the literal hexadecimal salt string. */
    int status = EVP_PBE_scrypt(password, strlen(password), (const unsigned char *)salt,
                               strlen(salt), 16384, 8, 1, 32 * 1024 * 1024, key, sizeof(key));
    if (status == 1)
        hexadecimal(output, key, sizeof(key));
    OPENSSL_cleanse(key, sizeof(key));
    return status == 1;
}

static sqlite3_int64 now_ms(void)
{
    return (sqlite3_int64)time(NULL) * 1000;
}

static struct json_object *user_object(const char *id, const char *name, const char *email,
                                      const char *bio)
{
    struct json_object *user = json_object_new_object();
    if (user && add_field(user, "id", json_object_new_string(id))
        && add_field(user, "name", json_object_new_string(name))
        && add_field(user, "email", json_object_new_string(email))
        && (!bio || add_field(user, "bio", json_object_new_string(bio))))
        return user;
    json_object_put(user);
    return NULL;
}

/* Call within the transaction that also writes the corresponding activity. */
static struct json_object *create_session(sqlite3 *db, const char *id, const char *name,
                                         const char *email, const char *action)
{
    char token[TOKEN_BYTES * 2 + 1];
    unsigned char digest[SHA256_DIGEST_LENGTH];
    if (!random_hex(token, TOKEN_BYTES) || !SHA256((const unsigned char *)token, strlen(token), digest))
        return NULL;

    sqlite3_stmt *query = NULL;
    bool saved = sqlite3_prepare_v2(db,
        "INSERT INTO sessions(token_digest, user_id, expires_at) VALUES(?1, ?2, ?3)",
        -1, &query, NULL) == SQLITE_OK
        && sqlite3_bind_blob(query, 1, digest, sizeof(digest), SQLITE_TRANSIENT) == SQLITE_OK
        && bind_text(query, 2, id)
        && sqlite3_bind_int64(query, 3, now_ms() + (sqlite3_int64)SESSION_SECONDS * 1000) == SQLITE_OK
        && sqlite3_step(query) == SQLITE_DONE;
    sqlite3_finalize(query);
    struct json_object *result = NULL;
    if (saved && audit(db, id, action)) {
        result = json_object_new_object();
        if (result && (!add_field(result, "token", json_object_new_string(token))
                       || !add_field(result, "user", user_object(id, name, email, NULL)))) {
            json_object_put(result);
            result = NULL;
        }
    }
    OPENSSL_cleanse(token, sizeof(token));
    return result;
}

static struct action_result register_user(sqlite3 *db, struct json_object *payload)
{
    char name[NAME_LIMIT * 3 + 1];
    char email[EMAIL_LIMIT + 1];
    const char *password = string_field(payload, "password");
    if (!normalized(name, string_field(payload, "name"), NAME_LIMIT) || !*name
        || !email_field(email, payload) || !password)
        return failure("Vui lòng nhập tên và email hợp lệ cùng mật khẩu.");
    size_t length = strlen(password);
    if (length > PASSWORD_LIMIT || utf16_length(password, length) < 8)
        return failure("Mật khẩu cần ít nhất 8 ký tự và tối đa 1024 byte.");

    char id[37], salt[SALT_BYTES * 2 + 1];
    char hash[HASH_BYTES * 2 + 1];
    if (!uuid(id) || !random_hex(salt, SALT_BYTES) || !password_hash(hash, password, salt))
        return failure(storage_error);
    if (!execute_sql(db, "BEGIN IMMEDIATE")) {
        OPENSSL_cleanse(hash, sizeof(hash));
        return failure(storage_error);
    }

    sqlite3_stmt *query = NULL;
    bool inserted = sqlite3_prepare_v2(db,
        "INSERT INTO users(id, name, email, salt, password_hash) VALUES(?1, ?2, ?3, ?4, ?5)",
        -1, &query, NULL) == SQLITE_OK
        && bind_text(query, 1, id) && bind_text(query, 2, name) && bind_text(query, 3, email)
        && bind_text(query, 4, salt) && bind_text(query, 5, hash) && sqlite3_step(query) == SQLITE_DONE;
    int error = sqlite3_extended_errcode(db);
    sqlite3_finalize(query);
    OPENSSL_cleanse(hash, sizeof(hash));
    struct json_object *data = inserted ? create_session(db, id, name, email, "account.register") : NULL;
    if (data && execute_sql(db, "COMMIT"))
        return success(data);
    json_object_put(data);
    execute_sql(db, "ROLLBACK");
    return failure(error == SQLITE_CONSTRAINT_UNIQUE ? "Email này đã được sử dụng." : storage_error);
}

static struct action_result login(sqlite3 *db, struct json_object *payload)
{
    char email[EMAIL_LIMIT + 1];
    const char *password = string_field(payload, "password");
    if (!email_field(email, payload) || !password || strlen(password) > PASSWORD_LIMIT)
        return failure(bad_credentials);

    sqlite3_stmt *query = NULL;
    if (sqlite3_prepare_v2(db, "SELECT id, name, salt, password_hash FROM users WHERE email=?1",
                           -1, &query, NULL) != SQLITE_OK || !bind_text(query, 1, email)) {
        sqlite3_finalize(query);
        return failure(storage_error);
    }
    int found = sqlite3_step(query);
    if (found != SQLITE_ROW) {
        sqlite3_finalize(query);
        return failure(found == SQLITE_DONE ? bad_credentials : storage_error);
    }
    char id[37], name[NAME_LIMIT * 3 + 1], salt[SALT_BYTES * 2 + 1], expected[HASH_BYTES * 2 + 1];
    bool valid = strlen(column_text(query, 0)) < sizeof(id)
        && strlen(column_text(query, 1)) < sizeof(name)
        && strlen(column_text(query, 2)) == sizeof(salt) - 1
        && strlen(column_text(query, 3)) == sizeof(expected) - 1;
    if (valid) {
        strcpy(id, column_text(query, 0));
        strcpy(name, column_text(query, 1));
        strcpy(salt, column_text(query, 2));
        strcpy(expected, column_text(query, 3));
    }
    sqlite3_finalize(query);

    char hash[HASH_BYTES * 2 + 1];
    bool matches = valid && password_hash(hash, password, salt)
        && CRYPTO_memcmp(hash, expected, HASH_BYTES * 2) == 0;
    OPENSSL_cleanse(hash, sizeof(hash));
    OPENSSL_cleanse(expected, sizeof(expected));
    if (!matches)
        return failure(bad_credentials);
    if (!execute_sql(db, "BEGIN IMMEDIATE"))
        return failure(storage_error);

    struct json_object *data = create_session(db, id, name, email, "auth.login");
    if (data && execute_sql(db, "COMMIT"))
        return success(data);
    json_object_put(data);
    execute_sql(db, "ROLLBACK");
    return failure(storage_error);
}

static struct action_result logout(sqlite3 *db, const char *id, const unsigned char *digest)
{
    if (!execute_sql(db, "BEGIN IMMEDIATE"))
        return failure(storage_error);
    sqlite3_stmt *query = NULL;
    bool deleted = sqlite3_prepare_v2(db, "DELETE FROM sessions WHERE token_digest=?1",
                                      -1, &query, NULL) == SQLITE_OK
        && sqlite3_bind_blob(query, 1, digest, SHA256_DIGEST_LENGTH, SQLITE_TRANSIENT) == SQLITE_OK
        && sqlite3_step(query) == SQLITE_DONE;
    sqlite3_finalize(query);

    struct json_object *data = NULL;
    if (deleted && sqlite3_changes(db) && audit(db, id, "auth.logout"))
        data = ok_object();
    if (data && execute_sql(db, "COMMIT"))
        return success(data);
    json_object_put(data);
    execute_sql(db, "ROLLBACK");
    return failure(storage_error);
}

static struct action_result update_profile(sqlite3 *db, struct json_object *user,
                                            struct json_object *payload)
{
    char name[NAME_LIMIT * 3 + 1], bio[BIO_LIMIT * 3 + 1];
    if (!normalized(name, string_field(payload, "name"), NAME_LIMIT) || !*name)
        return failure("Tên cần từ 1 đến 80 ký tự.");
    const char *intro = string_field(payload, "bio");
    if (!normalized(bio, intro ? intro : "", BIO_LIMIT))
        return failure("Giới thiệu tối đa 200 ký tự.");

    const char *id = json_object_get_string(json_object_object_get(user, "id"));
    const char *email = json_object_get_string(json_object_object_get(user, "email"));
    struct json_object *updated = user_object(id, name, email, bio);
    if (!updated)
        return failure(storage_error);

    sqlite3_stmt *query = NULL;
    bool saved = sqlite3_prepare_v2(db, "UPDATE users SET name=?1, bio=?2 WHERE id=?3",
                                    -1, &query, NULL) == SQLITE_OK
        && bind_text(query, 1, name) && bind_text(query, 2, bio)
        && bind_text(query, 3, id) && sqlite3_step(query) == SQLITE_DONE;
    sqlite3_finalize(query);
    if (saved)
        return success(updated);
    json_object_put(updated);
    return failure(storage_error);
}

struct action_result accounts_execute(sqlite3 *db, const char *action,
                                       struct json_object *payload, const char *token, char actor[37])
{
    bool registering = strcmp(action, "register") == 0;
    if (registering || strcmp(action, "login") == 0) {
        struct action_result result = registering ? register_user(db, payload) : login(db, payload);
        if (actor && result.data) {
            struct json_object *user = json_object_object_get(result.data, "user");
            const char *id = string_field(user, "id");
            if (id)
                snprintf(actor, 37, "%s", id);
        }
        return result;
    }

    if (strcmp(action, "me") != 0 && strcmp(action, "profile-update") != 0
        && strcmp(action, "logout") != 0)
        return (struct action_result){.error = "Thao tác không được hỗ trợ.", .status = 404};
    if (!token || strlen(token) != TOKEN_BYTES * 2)
        return failure(need_session);

    unsigned char digest[SHA256_DIGEST_LENGTH];
    if (!SHA256((const unsigned char *)token, strlen(token), digest))
        return failure(storage_error);
    sqlite3_stmt *query = NULL;
    if (sqlite3_prepare_v2(db,
        "SELECT u.id,u.name,u.email,u.bio,EXISTS(SELECT 1 FROM admin_accounts a WHERE a.user_id=u.id)"
        " FROM sessions s JOIN users u ON u.id=s.user_id"
        " WHERE s.token_digest=?1 AND s.expires_at>?2", -1, &query, NULL) != SQLITE_OK
        || sqlite3_bind_blob(query, 1, digest, sizeof(digest), SQLITE_TRANSIENT) != SQLITE_OK
        || sqlite3_bind_int64(query, 2, now_ms()) != SQLITE_OK) {
        sqlite3_finalize(query);
        return failure(storage_error);
    }
    int status = sqlite3_step(query);
    struct json_object *user = status == SQLITE_ROW
        ? user_object(column_text(query, 0), column_text(query, 1),
                      column_text(query, 2), column_text(query, 3)) : NULL;
    if (user && sqlite3_column_int(query, 4)
        && !add_field(user, "isAdmin", json_object_new_boolean(true))) {
        json_object_put(user);
        user = NULL;
    }
    sqlite3_finalize(query);
    if (!user)
        return failure(status == SQLITE_DONE ? need_session : storage_error);
    const char *id = json_object_get_string(json_object_object_get(user, "id"));
    if (actor)
        snprintf(actor, 37, "%s", id);
    if (strcmp(action, "me") == 0)
        return success(user);

    struct action_result result = strcmp(action, "logout") == 0
        ? logout(db, id, digest) : update_profile(db, user, payload);
    json_object_put(user);
    return result;
}
