#ifndef EVENTLY_SOCIAL_H
#define EVENTLY_SOCIAL_H

#include "support.h"

bool is_social_action(const char *action);
struct action_result social_execute(sqlite3 *db, const char *action, struct json_object *payload,
                                    const char *user);

#endif
