#ifndef EVENTLY_EVENTS_H
#define EVENTLY_EVENTS_H

#include "support.h"

bool is_event_action(const char *action);
struct json_object *events_read(sqlite3 *db, const char *id, const char *owner);
struct action_result events_execute(sqlite3 *db, const char *action, struct json_object *payload,
                                    const char *user_id);

#endif
