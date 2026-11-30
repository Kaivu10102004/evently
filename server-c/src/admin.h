#ifndef EVENTLY_ADMIN_H
#define EVENTLY_ADMIN_H

#include "support.h"

bool is_admin_action(const char *action);
struct action_result admin_execute(sqlite3 *db, const char *action, const char *actor);

#endif
