#ifndef EVENTLY_WORKERS_H
#define EVENTLY_WORKERS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct json_object;
struct workers;
struct exchange_peer;

struct completion {
    int slot;
    uint64_t generation;
    struct json_object *response;
};

struct workers *workers_start(const char *path);
void workers_stop(struct workers *workers);
int workers_poll_fd(const struct workers *workers);
void workers_clear_notifications(const struct workers *workers);
bool workers_submit(struct workers *workers, int slot, uint64_t generation,
                    const char *line, size_t length, const struct exchange_peer *peer);
bool workers_take(struct workers *workers, struct completion *completion);

#endif
