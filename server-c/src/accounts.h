#ifndef EVENTLY_ACCOUNTS_H
#define EVENTLY_ACCOUNTS_H

#include "support.h"

struct action_result accounts_execute(sqlite3 *db, const char *action,
                                       struct json_object *payload, const char *token, char actor[37]);

#endif
