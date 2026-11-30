#include "workers.h"

#include "database.h"
#include "exchanges.h"
#include "jsonl.h"

#include <errno.h>
#include <fcntl.h>
#include <json-c/json.h>
#include <pthread.h>
#include <stdlib.h>
#include <string.h>
#include <unistd.h>

enum { WORKER_COUNT = 4, JOB_LIMIT = 128 };

struct job {
    struct job *next;
    struct completion completion;
    size_t length;
    struct exchange_peer peer;
    char line[];
};

struct queue {
    struct job *first;
    struct job *last;
};

struct worker {
    struct workers *group;
    sqlite3 *db;
    pthread_t thread;
};

struct workers {
    pthread_mutex_t lock;
    pthread_cond_t ready;
    struct queue pending;
    struct queue done;
    struct worker threads[WORKER_COUNT];
    int notify[2];
    int active;
    int outstanding;
    bool stopping;
};

static void append(struct queue *queue, struct job *job)
{
    job->next = NULL;
    if (queue->last)
        queue->last->next = job;
    else
        queue->first = job;
    queue->last = job;
}

static struct job *take(struct queue *queue)
{
    struct job *job = queue->first;
    if (job) {
        queue->first = job->next;
        if (!queue->first)
            queue->last = NULL;
    }
    return job;
}

static void release(struct job *job)
{
    json_object_put(job->completion.response);
    free(job);
}

static void *run(void *context)
{
    struct worker *worker = context;
    struct workers *group = worker->group;
    pthread_mutex_lock(&group->lock);
    while (!group->stopping) {
        struct job *job = take(&group->pending);
        if (!job) {
            pthread_cond_wait(&group->ready, &group->lock);
            continue;
        }
        pthread_mutex_unlock(&group->lock);
        bool logging = job->peer.request_number != 0;
        int64_t started = logging ? exchange_time_ms() : 0;
        struct response_metadata metadata;
        job->completion.response = jsonl_respond(worker->db, job->line, job->length,
                                                 logging ? &metadata : NULL);
        if (logging) {
            bool ok = json_object_get_boolean(json_object_object_get(job->completion.response, "ok"));
            exchange_record(worker->db, &job->peer, &metadata, ok, 0, false, started);
        }
        pthread_mutex_lock(&group->lock);
        append(&group->done, job);
        ssize_t written;
        do {
            written = write(group->notify[1], "!", 1);
        } while (written < 0 && errno == EINTR);
        /* A full nonblocking pipe is already readable by the socket loop. */
    }
    pthread_mutex_unlock(&group->lock);
    return NULL;
}

static bool setup_pipe(int descriptors[2])
{
    if (pipe(descriptors) < 0)
        return false;
    for (size_t i = 0; i < 2; ++i) {
        int flags = fcntl(descriptors[i], F_GETFL);
        if (flags < 0 || fcntl(descriptors[i], F_SETFL, flags | O_NONBLOCK) < 0) {
            close(descriptors[0]);
            close(descriptors[1]);
            return false;
        }
    }
    return true;
}

struct workers *workers_start(const char *path)
{
    if (database_initialize(path) < 0)
        return NULL;
    struct workers *group = calloc(1, sizeof(*group));
    if (!group)
        return NULL;
    if (pthread_mutex_init(&group->lock, NULL) != 0) {
        free(group);
        return NULL;
    }
    if (pthread_cond_init(&group->ready, NULL) != 0) {
        pthread_mutex_destroy(&group->lock);
        free(group);
        return NULL;
    }
    if (!setup_pipe(group->notify)) {
        pthread_cond_destroy(&group->ready);
        pthread_mutex_destroy(&group->lock);
        free(group);
        return NULL;
    }
    while (group->active < WORKER_COUNT) {
        struct worker *worker = &group->threads[group->active];
        worker->group = group;
        worker->db = database_open(path);
        if (!worker->db || pthread_create(&worker->thread, NULL, run, worker) != 0) {
            sqlite3_close(worker->db);
            workers_stop(group);
            return NULL;
        }
        ++group->active;
    }
    return group;
}

void workers_stop(struct workers *group)
{
    pthread_mutex_lock(&group->lock);
    group->stopping = true;
    pthread_cond_broadcast(&group->ready);
    pthread_mutex_unlock(&group->lock);
    for (int i = 0; i < group->active; ++i) {
        pthread_join(group->threads[i].thread, NULL);
        sqlite3_close(group->threads[i].db);
    }
    struct job *job;
    while ((job = take(&group->done)))
        release(job);
    while ((job = take(&group->pending)))
        release(job);
    close(group->notify[0]);
    close(group->notify[1]);
    pthread_cond_destroy(&group->ready);
    pthread_mutex_destroy(&group->lock);
    free(group);
}

int workers_poll_fd(const struct workers *group)
{
    return group->notify[0];
}

void workers_clear_notifications(const struct workers *group)
{
    char buffer[JOB_LIMIT];
    ssize_t received;
    do {
        received = read(group->notify[0], buffer, sizeof(buffer));
    } while (received > 0 || (received < 0 && errno == EINTR));
}

bool workers_submit(struct workers *group, int slot, uint64_t generation, const char *line,
                    size_t length, const struct exchange_peer *peer)
{
    pthread_mutex_lock(&group->lock);
    bool available = group->outstanding < JOB_LIMIT;
    pthread_mutex_unlock(&group->lock);
    /* Only the socket loop submits jobs and collects completions. */
    if (!available)
        return false;

    struct job *job = malloc(sizeof(*job) + length);
    if (!job)
        return false;
    job->completion = (struct completion){.slot = slot, .generation = generation};
    job->length = length;
    job->peer = *peer;
    memcpy(job->line, line, length);

    pthread_mutex_lock(&group->lock);
    append(&group->pending, job);
    ++group->outstanding;
    pthread_cond_signal(&group->ready);
    pthread_mutex_unlock(&group->lock);
    return true;
}

bool workers_take(struct workers *group, struct completion *completion)
{
    pthread_mutex_lock(&group->lock);
    struct job *job = take(&group->done);
    if (job)
        --group->outstanding;
    pthread_mutex_unlock(&group->lock);
    if (!job)
        return false;

    *completion = job->completion;
    free(job);
    return true;
}
