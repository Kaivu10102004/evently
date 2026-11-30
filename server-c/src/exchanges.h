#ifndef EVENTLY_EXCHANGES_H
#define EVENTLY_EXCHANGES_H

#include <netinet/in.h>
#include <stdbool.h>
#include <stdint.h>
#include <sqlite3.h>

struct response_metadata;

struct exchange_peer {
    char address[INET_ADDRSTRLEN];
    unsigned short port;
    char connection_id[37];
    unsigned int request_number;
};

void exchange_peer_init(struct exchange_peer *peer, const struct sockaddr_in *address);
int64_t exchange_time_ms(void);
void exchange_record(sqlite3 *db, const struct exchange_peer *peer,
                     const struct response_metadata *meta, bool ok, int http_status,
                     bool sent, int64_t started_ms);

#endif
