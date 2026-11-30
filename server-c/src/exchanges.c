#include "exchanges.h"

#include "jsonl.h"
#include "support.h"

#include <arpa/inet.h>
#include <stdio.h>
#include <time.h>

void exchange_peer_init(struct exchange_peer *peer, const struct sockaddr_in *address)
{
    *peer = (struct exchange_peer){.port = ntohs(address->sin_port)};
    inet_ntop(AF_INET, &address->sin_addr, peer->address, sizeof(peer->address));
    uuid(peer->connection_id);
}

int64_t exchange_time_ms(void)
{
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (int64_t)now.tv_sec * 1000 + now.tv_nsec / 1000000;
}

void exchange_record(sqlite3 *db, const struct exchange_peer *peer,
                     const struct response_metadata *meta, bool ok, int http_status,
                     bool sent, int64_t started_ms)
{
    static const char sql[] =
        "INSERT INTO client_exchanges(protocol,client_address,client_port,connection_id,"
        " request_number,actor_id,action,ok,http_status,response_stage,duration_ms,response_items)"
        " VALUES(?1,?2,?3,?4,?5,(SELECT id FROM users WHERE id=?6),?7,?8,NULLIF(?9,0),?10,?11,NULLIF(?12,-1))";
    sqlite3_stmt *query = NULL;
    const char *stage = http_status ? (sent ? "sent" : "send_failed") : "prepared";
    bool saved = sqlite3_prepare_v2(db, sql, -1, &query, NULL) == SQLITE_OK
        && bind_text(query, 1, http_status ? "HTTP" : "TCP")
        && bind_text(query, 2, peer->address)
        && sqlite3_bind_int(query, 3, peer->port) == SQLITE_OK
        && bind_text(query, 4, peer->connection_id)
        && sqlite3_bind_int64(query, 5, peer->request_number) == SQLITE_OK
        && bind_text(query, 6, meta->actor)
        && bind_text(query, 7, meta->action)
        && sqlite3_bind_int(query, 8, ok) == SQLITE_OK
        && sqlite3_bind_int(query, 9, http_status) == SQLITE_OK
        && bind_text(query, 10, stage)
        && sqlite3_bind_int64(query, 11, exchange_time_ms() - started_ms) == SQLITE_OK
        && sqlite3_bind_int(query, 12, ok ? meta->items : -1) == SQLITE_OK
        && sqlite3_step(query) == SQLITE_DONE;
    if (!saved)
        fprintf(stderr, "Could not persist Evently client exchange (SQLite code %d)\n",
                sqlite3_errcode(db));
    sqlite3_finalize(query);
}
