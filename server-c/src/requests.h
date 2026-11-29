#ifndef EVENTLY_REQUESTS_H
#define EVENTLY_REQUESTS_H

#include "support.h"

bool is_join_action(const char *action);
struct action_result requests_execute(sqlite3 *db, const char *action, struct json_object *payload,
                                      const char *user);

#endif
