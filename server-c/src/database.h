#ifndef EVENTLY_DATABASE_H
#define EVENTLY_DATABASE_H

#include <sqlite3.h>

int database_initialize(const char *path);
sqlite3 *database_open(const char *path);

#endif
