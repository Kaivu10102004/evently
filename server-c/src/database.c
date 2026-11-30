#include "database.h"

#include <stddef.h>

sqlite3 *database_open(const char *path)
{
    sqlite3 *db = NULL;
    if (sqlite3_open_v2(path, &db, SQLITE_OPEN_READWRITE | SQLITE_OPEN_CREATE, NULL) != SQLITE_OK
        || sqlite3_busy_timeout(db, 4000) != SQLITE_OK
        || sqlite3_exec(db, "PRAGMA foreign_keys=ON", NULL, NULL, NULL) != SQLITE_OK) {
        sqlite3_close(db);
        return NULL;
    }
    return db;
}

int database_initialize(const char *path)
{
    sqlite3 *db = database_open(path);
    if (!db)
        return -1;
    int status = sqlite3_exec(db,
        "PRAGMA journal_mode=WAL;"
        "BEGIN;"
        "CREATE TABLE IF NOT EXISTS users ("
        "  id TEXT PRIMARY KEY NOT NULL,"
        "  name TEXT NOT NULL, email TEXT UNIQUE NOT NULL, bio TEXT NOT NULL DEFAULT '',"
        "  salt TEXT NOT NULL, password_hash TEXT NOT NULL,"
        "  created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))"
        ");"
        "CREATE TABLE IF NOT EXISTS sessions ("
        "  token_digest BLOB PRIMARY KEY NOT NULL,"
        "  user_id TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE,"
        "  expires_at INTEGER NOT NULL"
        ");"
        "CREATE INDEX IF NOT EXISTS sessions_expiration ON sessions(expires_at);"
        "CREATE TABLE IF NOT EXISTS activity_logs ("
        "  id TEXT PRIMARY KEY NOT NULL, actor TEXT NOT NULL REFERENCES users(id),"
        "  action TEXT NOT NULL, detail TEXT NOT NULL DEFAULT '{}',"
        "  at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))"
        ");"
        "CREATE TABLE IF NOT EXISTS events ("
        "  id TEXT PRIMARY KEY NOT NULL, owner TEXT NOT NULL REFERENCES users(id),"
        "  title TEXT NOT NULL, description TEXT NOT NULL, location TEXT NOT NULL,"
        "  starts_at TEXT NOT NULL, visibility TEXT NOT NULL CHECK (visibility IN ('public','private')),"
        "  category TEXT NOT NULL, area TEXT NOT NULL, cover TEXT,"
        "  created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))"
        ");"
        "CREATE TABLE IF NOT EXISTS event_attendees ("
        "  event_id TEXT NOT NULL REFERENCES events(id) ON DELETE CASCADE,"
        "  user_id TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE,"
        "  PRIMARY KEY(event_id,user_id)"
        ");"
        "CREATE INDEX IF NOT EXISTS events_visibility ON events(visibility);"
        "CREATE INDEX IF NOT EXISTS events_owner ON events(owner);"
        "CREATE TABLE IF NOT EXISTS join_requests ("
        "  id TEXT PRIMARY KEY NOT NULL,"
        "  event_id TEXT NOT NULL REFERENCES events(id) ON DELETE CASCADE,"
        "  user_id TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE,"
        "  status TEXT NOT NULL CHECK (status IN ('pending','accepted','declined')),"
        "  at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now'))"
        ");"
        "CREATE UNIQUE INDEX IF NOT EXISTS pending_join_requests"
        " ON join_requests(event_id,user_id) WHERE status='pending';"
        "CREATE INDEX IF NOT EXISTS join_requests_event ON join_requests(event_id,user_id);"
        "CREATE TABLE IF NOT EXISTS friendships ("
        "  first_id TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE,"
        "  second_id TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE,"
        "  at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),"
        "  CHECK(first_id<second_id), PRIMARY KEY(first_id,second_id)"
        ");"
        "CREATE INDEX IF NOT EXISTS friendships_second ON friendships(second_id);"
        "CREATE TABLE IF NOT EXISTS friend_requests ("
        "  id TEXT PRIMARY KEY NOT NULL,"
        "  from_id TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE,"
        "  to_id TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE,"
        "  at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),"
        "  CHECK(from_id<>to_id)"
        ");"
        "CREATE UNIQUE INDEX IF NOT EXISTS friend_request_pair"
        " ON friend_requests(min(from_id,to_id),max(from_id,to_id));"
        "CREATE INDEX IF NOT EXISTS friend_requests_to ON friend_requests(to_id);"
        "CREATE TABLE IF NOT EXISTS invitations ("
        "  id TEXT PRIMARY KEY NOT NULL,"
        "  event_id TEXT NOT NULL REFERENCES events(id) ON DELETE CASCADE,"
        "  from_id TEXT NOT NULL REFERENCES users(id),"
        "  user_id TEXT NOT NULL REFERENCES users(id) ON DELETE CASCADE,"
        "  status TEXT NOT NULL CHECK(status IN ('pending','accepted','declined')),"
        "  at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),"
        "  UNIQUE(event_id,user_id)"
        ");"
        "CREATE INDEX IF NOT EXISTS invitations_user ON invitations(user_id,status);"
        "COMMIT;", NULL, NULL, NULL);
    if (status == SQLITE_OK)
        status = sqlite3_exec(db,
            "BEGIN;"
            "CREATE TABLE IF NOT EXISTS admin_accounts ("
            " user_id TEXT PRIMARY KEY NOT NULL REFERENCES users(id) ON DELETE CASCADE"
            ");"
            "CREATE TABLE IF NOT EXISTS client_exchanges ("
            " id INTEGER PRIMARY KEY,"
            " at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%fZ','now')),"
            " protocol TEXT NOT NULL CHECK(protocol IN ('HTTP','TCP')),"
            " client_address TEXT NOT NULL, client_port INTEGER NOT NULL,"
            " connection_id TEXT NOT NULL, request_number INTEGER NOT NULL,"
            " actor_id TEXT REFERENCES users(id) ON DELETE SET NULL,"
            " action TEXT NOT NULL, ok INTEGER NOT NULL CHECK(ok IN (0,1)),"
            " http_status INTEGER, response_items INTEGER,"
            " response_stage TEXT NOT NULL CHECK(response_stage IN ('sent','send_failed','prepared')),"
            " duration_ms INTEGER NOT NULL"
            ");"
            "CREATE INDEX IF NOT EXISTS client_exchanges_connection"
            " ON client_exchanges(connection_id,request_number);"
            "COMMIT;", NULL, NULL, NULL);
    sqlite3_close(db);
    return status == SQLITE_OK ? 0 : -1;
}
