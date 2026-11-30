#ifndef EVENTLY_HTTP_H
#define EVENTLY_HTTP_H

#include <stdbool.h>

struct http_server;

struct http_server *http_start(const char *database, const char *public_dir, unsigned short *port,
                               bool trace_web, bool log_exchanges);
void http_stop(struct http_server *server);

#endif
