#include "weivel/wire_driver.h"

#include "allocation.h"
#include "lock.h"
#include "report.h"
#include "sized.h"
#include "thread.h"
#include "wire_bytes.h"
#include "wire_endpoint_internal.h"
#include "wire_engine_internal.h"
#include "wire_stream.h"

#include <string.h>

/**
 * @file
 * The driver: the engine, and the threads a C host needs around it. A frame is written by the thread that made it
 * while the transport takes it without waiting, and by the connection's writer thread once it would wait. A
 * non-blocking call into a C definition the engine serves is made by the thread that read it, once its feed returned
 * (FED), so a round trip costs the transport's wakes and the engine's own work; when such a call is about to wait for
 * something only its connection's reading brings, its thread lets go of that reading first (`waits`), and another of
 * the connection's reading threads takes it up.
 */

#define CALLBACKS_FIRST_SHAPE (offsetof(weivel_standard_wire_driver_callbacks, log) + sizeof(void (*)(void)))
#define OPTIONS_FIRST_SHAPE (offsetof(weivel_standard_wire_driver_options, callbacks) + sizeof(void *))
#define READ_CHUNK ((size_t)64 * 1024)
#define RECORD_AREA ((size_t)64 * 1024)
#define TIMER_TICK 50u
#define FED_RUNS 64u

struct driver_reading;

typedef struct driver_connection {
    struct driver_connection *next;
    struct weivel_standard_wire_driver *driver;
    uint64_t id;
    /** The export an accepted connection serves; 0 for an import. */
    uint64_t export_id;
    /**
     * Guarded by the driver's lock, as `writer` while the threads start: NULL once the reader closed it, after which
     * nothing uses it. Only the reader closes it while the reader runs, so a thread holding the driver's lock may use
     * it without a reference of its own.
     */
    weivel_standard_wire_connection *transport;
    struct driver_reader *readers;
    weivel_standard_thread *writer;
    /** Set by the reader once it joined the writer, before it lets go of the transport. */
    int writer_joined;
    /** Guards the flags below, and `transport` beside the driver's lock. */
    weivel_standard_lock *lock;
    int write_wanted;
    int closing;
    /**
     * The connection's reading: held by one of its reading threads at a time, the others idle, never by a pool thread;
     * ended once a holder's read failed and it ended the connection.
     */
    int reading_held;
    int reading_ended;
    uint32_t idle_readers;
    /** RESUME records the drain handed on, and set when a feed answered PAUSE until a holder saw it end. */
    uint64_t resumes;
    int pause_seen;
    /** The holder's reading while it makes FED runs, so an end hands the reading on rather than wait for them. */
    struct driver_reading *running;
    /** What the holder of the reading reads into. */
    uint8_t *chunk;
} driver_connection;

typedef struct driver_listener {
    struct driver_listener *next;
    struct weivel_standard_wire_driver *driver;
    uint64_t export_id;
    weivel_standard_wire_listener *transport;
    weivel_standard_thread *accepting;
    uint8_t secret[WEIVEL_STANDARD_WIRE_SECRET_LIMIT];
    size_t secret_length;
} driver_listener;

/** What a pool thread does with a job: the engine's `run`, a host's `serve`, or a host's `release` of a lane item. */
typedef enum driver_job_kind { JOB_RUN = 0, JOB_SERVE = 1, JOB_RELEASE = 2 } driver_job_kind;

struct lane_item;

/**
 * One job for the pool. A SERVE's staged inputs are copied out of the drain thread's record area, which the next drain
 * overwrites, and freed with the job once `serve` returned. A RELEASE's job is part of its lane item, which owns it.
 */
typedef struct driver_job {
    struct driver_job *next;
    driver_job_kind kind;
    /** RUN: the run. SERVE: the call. */
    uint64_t id;
    /** SERVE and RELEASE: the token. */
    uint64_t subject;
    /** SERVE: the native arguments. RELEASE: what is released. */
    uint64_t extra;
    /** RELEASE: the connection whose holding ends. */
    uint64_t connection;
    uint32_t capability;
    uint32_t operation;
    uint32_t blocking;
    uint8_t *inputs;
    size_t inputs_length;
    struct lane_item *item;
} driver_job;

/**
 * The reading a thread holds: its connection, the FED runs its last feed handed it, made once that feed returned, and
 * whether a run handed the reading on.
 */
typedef struct driver_reading {
    driver_connection *connection;
    uint64_t fed[FED_RUNS];
    size_t fed_count;
    /** The next FED run to make. */
    size_t next;
    /** Set under the connection's lock, and read by the holder once its runs returned. */
    int handed_on;
} driver_reading;

static WEIVEL_STANDARD_THREAD_LOCAL driver_reading *thread_reading;

/** What the release lane hands on, in the order the engine queued it. */
typedef enum lane_kind {
    LANE_RELEASE = 0,
    LANE_LET_GO = 1,
    LANE_PROVIDER_IDLE = 2,
    LANE_ENDED = 3,
    LANE_CANCELS_RAN = 4
} lane_kind;

/**
 * What the lane lists its unfinished items under, each list in the order they were pushed: releases by what they
 * release, by provider token and by connection, and LET_GOs by the providers and connections of the releases they wait
 * for.
 */
typedef enum lane_key_kind {
    KEY_RELEASED = 0,
    KEY_PROVIDER = 1,
    KEY_CONNECTION = 2,
    KEY_TIED_PROVIDER = 3,
    KEY_TIED_CONNECTION = 4
} lane_key_kind;

struct lane_key;
struct lane_wait;

/**
 * An item's place in one key's list, and the waits of items pushed after it that wait for it and every older place in
 * that list: a place leaving hands its waits to the next older place, so a wait ends once every place pushed before
 * its item left.
 */
typedef struct lane_member {
    struct lane_member *older;
    struct lane_member *newer;
    struct lane_key *key;
    struct lane_item *item;
    struct lane_wait *waits;
    struct lane_wait *waits_last;
} lane_member;

/** One key an item waits for, parked on that key's newest place when the item was pushed. */
typedef struct lane_wait {
    struct lane_wait *next;
    struct lane_item *item;
} lane_wait;

/** One list of unfinished items, kept while it lists one. */
typedef struct lane_key {
    struct lane_key *next;
    lane_key_kind kind;
    uint64_t value;
    lane_member *oldest;
    lane_member *newest;
} lane_key;

#define LANE_RELEASE_PLACES 3u
#define LANE_ITEM_WAITS 2u
#define LANE_BUCKETS 1024u

/**
 * One record on the release lane, from the time it is drained until the host's callback for it returned: in a slot
 * made with the driver or, once every slot is taken, in memory of its own.
 */
typedef struct lane_item {
    /** In the free slots or the ready queue. */
    struct lane_item *next;
    lane_kind kind;
    int allocated;
    /** A RELEASE's places under what it releases, its provider and its connection. */
    lane_member places[LANE_RELEASE_PLACES];
    /** A LET_GO's places under the providers and connections of the releases it waits for, `tie_count` of them. */
    lane_member *ties;
    uint32_t tie_count;
    /** A LET_GO's, PROVIDER_IDLE's or ENDED's waits, `waiting` of them not yet over. */
    lane_wait waits[LANE_ITEM_WAITS];
    uint32_t waiting;
    /** RELEASE: its provider's token; PROVIDER_IDLE: its provider's token, when `has_provider`. */
    int has_provider;
    uint64_t provider;
    /** RELEASE and ENDED: the connection. */
    uint64_t connection;
    /** ENDED: why. */
    uint32_t number;
    /** LET_GO: the token. PROVIDER_IDLE: the provider. ENDED: the connection. */
    uint64_t first;
    /** LET_GO: the reference. */
    uint64_t second;
    /** LET_GO: the generation. */
    uint64_t third;
    char detail[256];
    /** RELEASE: what the pool runs. */
    driver_job job;
} lane_item;

#define LANE_SLOTS 256u

typedef struct driver_worker {
    struct driver_worker *next;
    weivel_standard_thread *thread;
} driver_worker;

struct weivel_standard_wire_driver {
    const weivel_standard_wire_engine_functions *api;
    weivel_standard_wire_engine *engine;
    weivel_standard_wire_driver_callbacks callbacks;
    /** Guards the connections, the listeners and `stopping`. */
    weivel_standard_lock *lock;
    driver_connection *connections;
    /** Connections destroy stopped, their records freed only once nothing of the driver runs. */
    driver_connection *stopped;
    driver_listener *listeners;
    int stopping;
    weivel_standard_thread *drain;
    weivel_standard_lock *drain_lock;
    int woken;
    int drain_stopping;
    weivel_standard_thread *timer;
    /**
     * The pool: an idle worker takes each job at once; past the ceiling `submit` answers 0, but for a release, which
     * waits in `releases` for `release_worker` or the next worker to finish, since a release is never refused (spec
     * 9.3) and must never wait behind calls blocked on something only a release frees.
     */
    weivel_standard_lock *pool_lock;
    driver_job *jobs;
    driver_job *jobs_tail;
    driver_job *releases;
    driver_job *releases_tail;
    driver_worker *workers;
    weivel_standard_thread *release_worker;
    uint32_t worker_count;
    uint32_t idle;
    uint32_t ceiling;
    int pool_stopping;
    /**
     * The release lane: RELEASE, LET_GO, PROVIDER_IDLE and ENDED as the engine queued them, each kept until the host's
     * callback for it returned. An item is ready once every item pushed before it that it waits for left, a RELEASE at
     * once; one thread, which never blocks, takes the ready ones in order and starts each: a RELEASE on the pool, where
     * it may block, any other kind on itself. Its first slots are made with the driver.
     */
    weivel_standard_thread *lane;
    weivel_standard_lock *lane_lock;
    lane_item *lane_slots;
    lane_item *lane_free;
    lane_item *lane_ready;
    lane_item *lane_ready_last;
    lane_key *lane_buckets[LANE_BUCKETS];
    lane_key *lane_free_keys;
    uint32_t lane_free_key_count;
    uint32_t lane_live;
    int lane_stopping;
    /** Places and waits the lane found out of step with its lists, never counted unless the lane is wrong. */
    uint32_t lane_faults;
    /** 1 while a drain pass a wake began is counted in `active`. */
    int drain_counted;
    /**
     * Work in flight or queued anywhere in the driver (a lane item until its callback returned, a drain pass, a pool
     * job), and a count that moves whenever any begins or ends, so destroy can tell the three quiet at once: guarded
     * by `activity_lock`.
     */
    weivel_standard_lock *activity_lock;
    uint64_t active;
    uint64_t activity;
};

static void activity_begin(weivel_standard_wire_driver *driver) {
    weivel_standard_lock_acquire(driver->activity_lock);
    driver->active++;
    driver->activity++;
    weivel_standard_lock_release(driver->activity_lock);
}

static void activity_end(weivel_standard_wire_driver *driver) {
    weivel_standard_lock_acquire(driver->activity_lock);
    driver->active--;
    driver->activity++;
    weivel_standard_lock_wake_waiters(driver->activity_lock);
    weivel_standard_lock_release(driver->activity_lock);
}

/* The pool. */

static driver_job *next_job(weivel_standard_wire_driver *driver) {
    driver_job *job = NULL;
    weivel_standard_lock_acquire(driver->pool_lock);
    while (driver->jobs == NULL && !driver->pool_stopping) {
        weivel_standard_lock_wait(driver->pool_lock);
    }
    if (driver->jobs != NULL) {
        job = driver->jobs;
        driver->jobs = job->next;
        if (driver->jobs == NULL) {
            driver->jobs_tail = NULL;
        }
    }
    weivel_standard_lock_release(driver->pool_lock);
    return job;
}

static void free_job(driver_job *job) {
    if (job != NULL && job->kind != JOB_RELEASE) {
        weivel_standard_memory_release(job->inputs);
        weivel_standard_memory_release(job);
    }
}

static void do_job(weivel_standard_wire_driver *driver, const driver_job *job) {
    const weivel_standard_wire_driver_callbacks *callbacks = &driver->callbacks;
    if (job->kind == JOB_RUN) {
        driver->api->run(driver->engine, job->id, NULL, NULL);
    } else {
        callbacks->serve(callbacks->context, job->id, job->subject, job->capability, job->operation, job->blocking,
                         (void *)(uintptr_t)job->extra, job->inputs, job->inputs_length);
    }
}

static void append_job(driver_job **head, driver_job **tail, driver_job *job) {
    job->next = NULL;
    if (*tail == NULL) {
        *head = job;
    } else {
        (*tail)->next = job;
    }
    *tail = job;
}

/** A worker done with its job takes the first release waiting past the ceiling, keeping its place, or goes idle. */
static void finish_job(weivel_standard_wire_driver *driver) {
    weivel_standard_lock_acquire(driver->pool_lock);
    if (driver->releases != NULL) {
        driver_job *job = driver->releases;
        driver->releases = job->next;
        if (driver->releases == NULL) {
            driver->releases_tail = NULL;
        }
        append_job(&driver->jobs, &driver->jobs_tail, job);
    } else {
        driver->idle++;
    }
    weivel_standard_lock_wake_waiters(driver->pool_lock);
    weivel_standard_lock_release(driver->pool_lock);
}

static void run_host_release(weivel_standard_wire_driver *driver, lane_item *item);

static void work(void *argument) {
    weivel_standard_wire_driver *driver = argument;
    for (;;) {
        driver_job *job = next_job(driver);
        if (job == NULL) {
            return;
        }
        if (job->kind == JOB_RELEASE) {
            run_host_release(driver, job->item);
        } else {
            do_job(driver, job);
            free_job(job);
        }
        finish_job(driver);
        activity_end(driver);
    }
}

/** Runs the releases past the ceiling, and nothing else, so no blocked call ever holds one back. */
static void work_releases(void *argument) {
    weivel_standard_wire_driver *driver = argument;
    for (;;) {
        driver_job *job;
        weivel_standard_lock_acquire(driver->pool_lock);
        while (driver->releases == NULL && !driver->pool_stopping) {
            weivel_standard_lock_wait(driver->pool_lock);
        }
        job = driver->releases;
        if (job != NULL) {
            driver->releases = job->next;
            if (driver->releases == NULL) {
                driver->releases_tail = NULL;
            }
        }
        weivel_standard_lock_release(driver->pool_lock);
        if (job == NULL) {
            return;
        }
        if (job->kind == JOB_RELEASE) {
            run_host_release(driver, job->item);
        } else {
            do_job(driver, job);
            free_job(job);
        }
        activity_end(driver);
    }
}

/** Takes a worker for the job: an idle one, or a new one below the ceiling; 0 when neither, nothing queued. */
static int take_worker(weivel_standard_wire_driver *driver) {
    driver_worker *worker;
    if (driver->idle > 0) {
        driver->idle--;
        return 1;
    }
    if (driver->worker_count >= driver->ceiling) {
        return 0;
    }
    worker = weivel_standard_memory_allocate_zeroed(1, sizeof *worker);
    if (worker == NULL) {
        return 0;
    }
    worker->thread = weivel_standard_thread_start(work, driver, WEIVEL_STANDARD_WIRE_DRIVER_STACK_BYTES);
    if (worker->thread == NULL) {
        weivel_standard_memory_release(worker);
        return 0;
    }
    worker->next = driver->workers;
    driver->workers = worker;
    driver->worker_count++;
    return 1;
}

/**
 * Hands the job to a worker at once; past the ceiling a release waits for the release worker or the next worker to
 * finish. Answers 1 when the job is the pool's, which frees it, and 0 when it is still the caller's.
 */
static int submit_job(weivel_standard_wire_driver *driver, driver_job *job, int release) {
    int taken;
    weivel_standard_lock_acquire(driver->pool_lock);
    taken = !driver->pool_stopping && take_worker(driver);
    if (taken) {
        activity_begin(driver);
        append_job(&driver->jobs, &driver->jobs_tail, job);
        weivel_standard_lock_wake_waiters(driver->pool_lock);
    } else if (release && !driver->pool_stopping) {
        activity_begin(driver);
        append_job(&driver->releases, &driver->releases_tail, job);
        weivel_standard_lock_wake_waiters(driver->pool_lock);
        taken = 1;
    }
    weivel_standard_lock_release(driver->pool_lock);
    return taken;
}

/** Keeps a FED run for the thread reading its connection, which makes it once its feed returned; 0 when it cannot. */
static int keep_fed(weivel_standard_wire_driver *driver, uint64_t run) {
    driver_reading *reading = thread_reading;
    if (reading == NULL || reading->connection->driver != driver || reading->fed_count == FED_RUNS) {
        return 0;
    }
    reading->fed[reading->fed_count++] = run;
    return 1;
}

static int submit_run_job(weivel_standard_wire_driver *driver, uint64_t run, int release) {
    driver_job *job = weivel_standard_memory_allocate_zeroed(1, sizeof *job);
    if (job == NULL) {
        return 0;
    }
    job->kind = JOB_RUN;
    job->id = run;
    if (!submit_job(driver, job, release)) {
        free_job(job);
        return 0;
    }
    return 1;
}

static int submit(void *context, uint64_t run, uint32_t flags) {
    weivel_standard_wire_driver *driver = context;
    if ((flags & WEIVEL_STANDARD_WIRE_ENGINE_SUBMIT_FED) != 0 && keep_fed(driver, run)) {
        return 1;
    }
    return submit_run_job(driver, run, (flags & WEIVEL_STANDARD_WIRE_ENGINE_SUBMIT_RELEASE) != 0);
}

/* The release lane. */

static lane_key **bucket_of(weivel_standard_wire_driver *driver, lane_key_kind kind, uint64_t value) {
    uint64_t mixed = (value ^ ((uint64_t)kind << 59)) * 0x9E3779B97F4A7C15ull;
    return &driver->lane_buckets[(size_t)(mixed >> 54) % LANE_BUCKETS];
}

/** The key of `kind` and `value`; NULL when it lists no item. */
static lane_key *find_key_locked(weivel_standard_wire_driver *driver, lane_key_kind kind, uint64_t value) {
    lane_key *key;
    for (key = *bucket_of(driver, kind, value); key != NULL && (key->kind != kind || key->value != value);
         key = key->next) {
    }
    return key;
}

/** The key of `kind` and `value`, made from the free keys when absent; the lane holds enough free first. */
static lane_key *key_locked(weivel_standard_wire_driver *driver, lane_key_kind kind, uint64_t value) {
    lane_key **bucket = bucket_of(driver, kind, value);
    lane_key *key = find_key_locked(driver, kind, value);
    if (key != NULL) {
        return key;
    }
    key = driver->lane_free_keys;
    driver->lane_free_keys = key->next;
    driver->lane_free_key_count--;
    memset(key, 0, sizeof *key);
    key->kind = kind;
    key->value = value;
    key->next = *bucket;
    *bucket = key;
    return key;
}

static void drop_key_locked(weivel_standard_wire_driver *driver, lane_key *key) {
    lane_key **link;
    for (link = bucket_of(driver, key->kind, key->value); *link != key; link = &(*link)->next) {
    }
    *link = key->next;
    key->next = driver->lane_free_keys;
    driver->lane_free_keys = key;
    driver->lane_free_key_count++;
}

static void make_ready_locked(weivel_standard_wire_driver *driver, lane_item *item) {
    item->next = NULL;
    if (driver->lane_ready_last == NULL) {
        driver->lane_ready = item;
    } else {
        driver->lane_ready_last->next = item;
    }
    driver->lane_ready_last = item;
}

/** Lists the item's place last under the key of `kind` and `value`. */
static void join_key_locked(weivel_standard_wire_driver *driver, lane_member *place, lane_item *item,
                            lane_key_kind kind, uint64_t value) {
    lane_key *key = key_locked(driver, kind, value);
    memset(place, 0, sizeof *place);
    place->key = key;
    place->item = item;
    place->older = key->newest;
    if (key->newest == NULL) {
        key->oldest = place;
    } else {
        key->newest->newer = place;
    }
    key->newest = place;
}

static void end_wait_locked(weivel_standard_wire_driver *driver, lane_wait *wait) {
    lane_item *item = wait->item;
    if (item->waiting == 0) {
        driver->lane_faults++;
        return;
    }
    if (--item->waiting == 0) {
        make_ready_locked(driver, item);
    }
}

static int is_listed_locked(weivel_standard_wire_driver *driver, const lane_member *place) {
    const lane_key *key = place->key;
    return key != NULL && find_key_locked(driver, key->kind, key->value) == key &&
           (place->older == NULL ? key->oldest == place : place->older->newer == place) &&
           (place->newer == NULL ? key->newest == place : place->newer->older == place);
}

/**
 * Takes a finished item's place out of its key. The waits parked on it move to the next older place, which was pushed
 * before each of them as well, or end when it was the oldest. A place not listed where it says is counted a fault and
 * left alone.
 */
static void leave_key_locked(weivel_standard_wire_driver *driver, lane_member *place) {
    lane_key *key = place->key;
    if (!is_listed_locked(driver, place)) {
        driver->lane_faults++;
        return;
    }
    if (place->older != NULL) {
        if (place->waits != NULL) {
            if (place->older->waits_last == NULL) {
                place->older->waits = place->waits;
            } else {
                place->older->waits_last->next = place->waits;
            }
            place->older->waits_last = place->waits_last;
        }
    } else {
        lane_wait *wait = place->waits;
        while (wait != NULL) {
            lane_wait *next = wait->next;
            end_wait_locked(driver, wait);
            wait = next;
        }
    }
    if (place->older == NULL) {
        key->oldest = place->newer;
    } else {
        place->older->newer = place->newer;
    }
    if (place->newer == NULL) {
        key->newest = place->older;
    } else {
        place->newer->older = place->older;
    }
    memset(place, 0, sizeof *place);
    if (key->oldest == NULL) {
        drop_key_locked(driver, key);
    }
}

/** Makes the item wait for every item listed under the key of `kind` and `value` now, all pushed before it. */
static void wait_for_locked(weivel_standard_wire_driver *driver, lane_item *item, lane_key_kind kind,
                            uint64_t value) {
    lane_key *key = find_key_locked(driver, kind, value);
    lane_wait *wait;
    if (key == NULL) {
        return;
    }
    wait = &item->waits[item->waiting++];
    wait->item = item;
    wait->next = NULL;
    if (key->newest->waits_last == NULL) {
        key->newest->waits = wait;
    } else {
        key->newest->waits_last->next = wait;
    }
    key->newest->waits_last = wait;
}

/** Lists a LET_GO under the key once, its newest place being the LET_GO's own once it is listed. */
static void tie_locked(weivel_standard_wire_driver *driver, lane_item *item, lane_key_kind kind, uint64_t value) {
    lane_key *key = find_key_locked(driver, kind, value);
    if (key == NULL || key->newest->item != item) {
        join_key_locked(driver, &item->ties[item->tie_count++], item, kind, value);
    }
}

/** Ties a LET_GO to the provider and connection of every release listed under `releases`. */
static void tie_to_locked(weivel_standard_wire_driver *driver, lane_item *item, const lane_key *releases) {
    const lane_member *place;
    for (place = releases == NULL ? NULL : releases->oldest; place != NULL; place = place->newer) {
        tie_locked(driver, item, KEY_TIED_PROVIDER, place->item->provider);
        tie_locked(driver, item, KEY_TIED_CONNECTION, place->item->connection);
    }
}

/**
 * Lists a new item under its keys and sets what it waits for, only ever items pushed before it, so no later record
 * holds it. A RELEASE waits for nothing; a LET_GO for every unfinished release of what it drops or by the provider it
 * drops (an adopted definition is served as a provider whose token is its own), and is tied to the provider and
 * connection of each; a PROVIDER_IDLE for its provider's releases and the LET_GOs tied to it; an ENDED for its
 * connection's releases and the LET_GOs tied to it.
 */
static void enter_locked(weivel_standard_wire_driver *driver, lane_item *item) {
    switch (item->kind) {
    case LANE_RELEASE:
        join_key_locked(driver, &item->places[0], item, KEY_RELEASED, item->job.extra);
        join_key_locked(driver, &item->places[1], item, KEY_PROVIDER, item->provider);
        join_key_locked(driver, &item->places[2], item, KEY_CONNECTION, item->connection);
        break;
    case LANE_LET_GO:
        wait_for_locked(driver, item, KEY_RELEASED, item->first);
        wait_for_locked(driver, item, KEY_PROVIDER, item->first);
        tie_to_locked(driver, item, find_key_locked(driver, KEY_RELEASED, item->first));
        tie_to_locked(driver, item, find_key_locked(driver, KEY_PROVIDER, item->first));
        break;
    case LANE_PROVIDER_IDLE:
        if (item->has_provider) {
            wait_for_locked(driver, item, KEY_PROVIDER, item->provider);
            wait_for_locked(driver, item, KEY_TIED_PROVIDER, item->provider);
        }
        break;
    case LANE_ENDED:
        wait_for_locked(driver, item, KEY_CONNECTION, item->connection);
        wait_for_locked(driver, item, KEY_TIED_CONNECTION, item->connection);
        break;
    case LANE_CANCELS_RAN:
        break;
    }
    if (item->waiting == 0) {
        make_ready_locked(driver, item);
    }
}

/** Takes a finished item out of the keys it was listed under, which may make the items waiting for it ready. */
static void leave_locked(weivel_standard_wire_driver *driver, lane_item *item) {
    uint32_t at;
    if (item->kind == LANE_RELEASE) {
        for (at = 0; at < LANE_RELEASE_PLACES; at++) {
            leave_key_locked(driver, &item->places[at]);
        }
    }
    for (at = 0; at < item->tie_count; at++) {
        leave_key_locked(driver, &item->ties[at]);
    }
}

/** A free slot or, once every slot is taken, memory of its own; NULL when neither. Under the lane's lock. */
static lane_item *take_slot_locked(weivel_standard_wire_driver *driver) {
    lane_item *item = driver->lane_free;
    if (item != NULL) {
        driver->lane_free = item->next;
        memset(item, 0, sizeof *item);
        return item;
    }
    item = weivel_standard_memory_allocate_zeroed(1, sizeof *item);
    if (item != NULL) {
        item->allocated = 1;
    }
    return item;
}

static void give_back_locked(weivel_standard_wire_driver *driver, lane_item *item) {
    weivel_standard_memory_release(item->ties);
    item->ties = NULL;
    if (item->allocated) {
        weivel_standard_memory_release(item);
    } else {
        item->next = driver->lane_free;
        driver->lane_free = item;
    }
}

/** Holds at least `needed` free keys; 0 when there was no memory for them. */
static int hold_free_keys_locked(weivel_standard_wire_driver *driver, uint32_t needed) {
    while (driver->lane_free_key_count < needed) {
        lane_key *key = weivel_standard_memory_allocate_zeroed(1, sizeof *key);
        if (key == NULL) {
            return 0;
        }
        key->next = driver->lane_free_keys;
        driver->lane_free_keys = key;
        driver->lane_free_key_count++;
    }
    return 1;
}

static void free_keys(weivel_standard_wire_driver *driver) {
    size_t at;
    for (at = 0; at < LANE_BUCKETS; at++) {
        while (driver->lane_buckets[at] != NULL) {
            lane_key *key = driver->lane_buckets[at];
            driver->lane_buckets[at] = key->next;
            weivel_standard_memory_release(key);
        }
    }
    while (driver->lane_free_keys != NULL) {
        lane_key *key = driver->lane_free_keys;
        driver->lane_free_keys = key->next;
        weivel_standard_memory_release(key);
    }
}

/** Counts the releases listed under `releases`, and the tie keys absent for them into `*absent`. */
static uint32_t releases_under_locked(weivel_standard_wire_driver *driver, const lane_key *releases,
                                      uint32_t *absent) {
    const lane_member *place;
    uint32_t count = 0;
    for (place = releases == NULL ? NULL : releases->oldest; place != NULL; place = place->newer) {
        count++;
        *absent += find_key_locked(driver, KEY_TIED_PROVIDER, place->item->provider) == NULL;
        *absent += find_key_locked(driver, KEY_TIED_CONNECTION, place->item->connection) == NULL;
    }
    return count;
}

/**
 * Takes what the item needs before it enters, so entering cannot fail: a slot, the keys it may add, and a LET_GO's
 * places for its ties, two per release it waits for at most. NULL, nothing kept, when memory ran out.
 */
static lane_item *reserve_locked(weivel_standard_wire_driver *driver, const lane_item *made) {
    lane_item *item = take_slot_locked(driver);
    uint32_t absent = 0;
    uint32_t releases = 0;
    int allocated;
    if (item == NULL) {
        return NULL;
    }
    allocated = item->allocated;
    *item = *made;
    item->allocated = allocated;
    item->next = NULL;
    item->ties = NULL;
    item->tie_count = 0;
    item->waiting = 0;
    item->job.item = item;
    if (item->kind == LANE_RELEASE) {
        absent += find_key_locked(driver, KEY_RELEASED, item->job.extra) == NULL;
        absent += find_key_locked(driver, KEY_PROVIDER, item->provider) == NULL;
        absent += find_key_locked(driver, KEY_CONNECTION, item->connection) == NULL;
    } else if (item->kind == LANE_LET_GO) {
        releases += releases_under_locked(driver, find_key_locked(driver, KEY_RELEASED, item->first), &absent);
        releases += releases_under_locked(driver, find_key_locked(driver, KEY_PROVIDER, item->first), &absent);
    }
    if (releases > 0) {
        item->ties = weivel_standard_memory_allocate_zeroed((size_t)releases * 2u, sizeof *item->ties);
    }
    if ((releases > 0 && item->ties == NULL) || !hold_free_keys_locked(driver, absent)) {
        give_back_locked(driver, item);
        return NULL;
    }
    return item;
}

/** Takes an item whose callback returned off the lane, which may make the items waiting for it ready. */
static void finish_lane_item(weivel_standard_wire_driver *driver, lane_item *item) {
    weivel_standard_lock_acquire(driver->lane_lock);
    leave_locked(driver, item);
    give_back_locked(driver, item);
    driver->lane_live--;
    weivel_standard_lock_wake_waiters(driver->lane_lock);
    weivel_standard_lock_release(driver->lane_lock);
    activity_end(driver);
}

static void run_host_release(weivel_standard_wire_driver *driver, lane_item *item) {
    const weivel_standard_wire_driver_callbacks *callbacks = &driver->callbacks;
    callbacks->release(callbacks->context, item->job.subject, item->job.connection, item->job.capability,
                       item->job.operation, item->job.extra);
    finish_lane_item(driver, item);
}

/**
 * Hands a RELEASE to the pool, which runs it past its ceiling on its release worker, or runs any other kind here. A
 * release the pool no longer takes, once it stopped while destroy's last drain still hands releases on, runs here.
 */
static void run_lane_item(weivel_standard_wire_driver *driver, lane_item *item) {
    const weivel_standard_wire_driver_callbacks *callbacks = &driver->callbacks;
    switch (item->kind) {
    case LANE_RELEASE:
        if (!submit_job(driver, &item->job, 1)) {
            run_host_release(driver, item);
        }
        return;
    case LANE_LET_GO:
        callbacks->let_go(callbacks->context, item->first, item->second, item->third);
        break;
    case LANE_PROVIDER_IDLE:
        callbacks->provider_idle(callbacks->context, item->first);
        break;
    case LANE_ENDED:
        callbacks->ended(callbacks->context, item->first, item->number, item->detail);
        break;
    case LANE_CANCELS_RAN:
        callbacks->cancels_ran(callbacks->context, item->first);
        break;
    }
    finish_lane_item(driver, item);
}

/** The next ready item, waiting for one; NULL once the lane is stopping and holds none. */
static lane_item *await_ready(weivel_standard_wire_driver *driver) {
    lane_item *item;
    weivel_standard_lock_acquire(driver->lane_lock);
    while (driver->lane_ready == NULL && !(driver->lane_stopping && driver->lane_live == 0)) {
        weivel_standard_lock_wait(driver->lane_lock);
    }
    item = driver->lane_ready;
    if (item != NULL) {
        driver->lane_ready = item->next;
        if (driver->lane_ready == NULL) {
            driver->lane_ready_last = NULL;
        }
    }
    weivel_standard_lock_release(driver->lane_lock);
    return item;
}

/**
 * Runs the lane on a thread marked as the engine's, so a release through a stand-in a lane callback makes takes the
 * binding's branch and never waits for the peer, and a stand-in call one makes waits under spec 10.7's rules for a
 * marked thread.
 */
static void run_lane(void *argument) {
    weivel_standard_wire_driver *driver = argument;
    lane_item *item;
    driver->api->mark_thread(driver->engine, 1);
    while ((item = await_ready(driver)) != NULL) {
        run_lane_item(driver, item);
    }
    driver->api->mark_thread(driver->engine, 0);
}

#ifdef WEIVEL_STANDARD_WIRE_LANE_TEST
/**
 * Set by the lane's test, under the lane's lock, to make the lane find no memory: the testing allocator counts on one
 * thread only, and the lane allocates while the driver's other threads do.
 */
static int lane_memory_refused;
#endif

/**
 * Queues an item in the engine's order, never waiting: the lane holds as many items as are pushed, bounded per
 * connection by the holdings the engine lets one side hand across (spec 9.7). Answers 0, nothing queued, when there was
 * no memory for the item.
 */
static int lane_push(weivel_standard_wire_driver *driver, const lane_item *made) {
    lane_item *item = NULL;
    weivel_standard_lock_acquire(driver->lane_lock);
#ifdef WEIVEL_STANDARD_WIRE_LANE_TEST
    if (!lane_memory_refused)
#endif
        item = reserve_locked(driver, made);
    if (item != NULL) {
        driver->lane_live++;
        activity_begin(driver);
        enter_locked(driver, item);
        weivel_standard_lock_wake_waiters(driver->lane_lock);
    }
    weivel_standard_lock_release(driver->lane_lock);
    return item != NULL;
}

/* Connections. */

/** The engine's `try_write`: what the transport takes now, written by the thread that made the frame. */
static size_t write_now(void *context, const uint8_t *bytes, size_t length) {
    driver_connection *connection = context;
    weivel_standard_wire_connection *transport;
    size_t written = 0;
    weivel_standard_lock_acquire(connection->lock);
    transport = connection->transport;
    weivel_standard_wire_connection_retain(transport);
    weivel_standard_lock_release(connection->lock);
    if (transport != NULL) {
        written = weivel_standard_wire_try_send(transport, bytes, length);
        weivel_standard_wire_connection_close(transport);
    }
    return written;
}

/** One of a connection's reading threads, all joined when the connection closes. */
typedef struct driver_reader {
    struct driver_reader *next;
    driver_connection *connection;
    weivel_standard_thread *thread;
    /** Set under the connection's lock as the thread returns, so the next thread added joins it. */
    int finished;
} driver_reader;

static void read_connection(void *argument);

/** Joins the reading threads that returned once idle; the caller holds the connection's lock. */
static void join_finished_locked(driver_connection *connection) {
    driver_reader **link = &connection->readers;
    while (*link != NULL) {
        driver_reader *reader = *link;
        if (reader->finished) {
            *link = reader->next;
            weivel_standard_thread_join(reader->thread);
            weivel_standard_memory_release(reader);
        } else {
            link = &reader->next;
        }
    }
}

/**
 * Starts one more reading thread for the connection, unless it is closing, with the pool's stack, since it makes calls
 * as a pool thread does; the caller holds its lock.
 */
static int add_reader_locked(driver_connection *connection) {
    driver_reader *reader;
    if (connection->closing) {
        return 0;
    }
    join_finished_locked(connection);
    reader = weivel_standard_memory_allocate_zeroed(1, sizeof *reader);
    if (reader == NULL) {
        return 0;
    }
    reader->connection = connection;
    reader->thread = weivel_standard_thread_start(read_connection, reader, WEIVEL_STANDARD_WIRE_DRIVER_STACK_BYTES);
    if (reader->thread == NULL) {
        weivel_standard_memory_release(reader);
        return 0;
    }
    reader->next = connection->readers;
    connection->readers = reader;
    return 1;
}

/**
 * Lets go of the reading of a holder making FED runs, unless it already did, so an idle reading thread of the
 * connection, or a new one, takes it up; the caller holds the connection's lock, so the holder cannot read meanwhile.
 * Answers 0 when there is no thread to take it, the reading then still the holder's.
 */
static int hand_on_locked(driver_connection *connection) {
    driver_reading *reading = connection->running;
    if (reading == NULL || reading->handed_on) {
        return 1;
    }
    if (connection->idle_readers == 0 && !add_reader_locked(connection)) {
        return 0;
    }
    reading->handed_on = 1;
    connection->running = NULL;
    connection->reading_held = 0;
    weivel_standard_lock_wake_waiters(connection->lock);
    return 1;
}

static void set_running(driver_connection *connection, driver_reading *reading, driver_reading *was) {
    weivel_standard_lock_acquire(connection->lock);
    if (connection->running == was) {
        connection->running = reading;
    }
    weivel_standard_lock_release(connection->lock);
}

/** Makes the FED runs the last feed handed this thread, in the order it read them. */
static void run_fed(driver_reading *reading) {
    weivel_standard_wire_driver *driver = reading->connection->driver;
    if (reading->fed_count == 0) {
        return;
    }
    set_running(reading->connection, reading, NULL);
    for (reading->next = 0; reading->next < reading->fed_count;) {
        driver->api->run(driver->engine, reading->fed[reading->next++], NULL, NULL);
    }
    reading->fed_count = 0;
    set_running(reading->connection, NULL, reading);
}

/**
 * Hands the FED runs still to make to the pool once the reading was handed on, so none waits behind the run that is
 * about to wait; one the pool cannot take now is still made here.
 */
static void pool_the_rest(driver_reading *reading) {
    size_t kept = reading->next;
    size_t at;
    for (at = reading->next; at < reading->fed_count; at++) {
        if (!submit_run_job(reading->connection->driver, reading->fed[at], 0)) {
            reading->fed[kept++] = reading->fed[at];
        }
    }
    reading->fed_count = kept;
}

/**
 * The engine's `waits`: a thread making a FED run lets go of its connection's reading before it waits, so what it waits
 * for is still read by another of the connection's reading threads; answers 0 only when no such thread could be had
 * (no memory or thread, or the connection closing), and 1 on any other thread.
 */
static int hand_reading_on(void *context) {
    weivel_standard_wire_driver *driver = context;
    driver_reading *reading = thread_reading;
    driver_connection *connection;
    int handed;
    if (reading == NULL || reading->connection->driver != driver) {
        return 1;
    }
    connection = reading->connection;
    weivel_standard_lock_acquire(connection->lock);
    handed = connection->running != reading || hand_on_locked(connection);
    weivel_standard_lock_release(connection->lock);
    if (handed && reading->handed_on) {
        pool_the_rest(reading);
    }
    return handed;
}

/**
 * Interrupts the connection's transport, letting go of its reading when its holder is making FED runs, so a read that
 * fails at once ends the connection, closing the transport the other side hears, without waiting for those runs.
 */
static void interrupt_reading(driver_connection *connection, weivel_standard_wire_connection *transport) {
    weivel_standard_wire_interrupt(transport);
    weivel_standard_lock_acquire(connection->lock);
    hand_on_locked(connection);
    weivel_standard_lock_release(connection->lock);
}

/**
 * Waits while the engine holds the connection's reading paused, asking the engine, the one record of a pause, after
 * every RESUME the drain handed on; answers 0 once the connection is closing.
 */
static int await_resume(driver_connection *connection) {
    weivel_standard_wire_driver *driver = connection->driver;
    int open;
    weivel_standard_lock_acquire(connection->lock);
    for (;;) {
        uint64_t resumes = connection->resumes;
        int paused;
        if (connection->closing) {
            break;
        }
        weivel_standard_lock_release(connection->lock);
        paused = engine_reading_paused(driver->engine, connection->id);
        weivel_standard_lock_acquire(connection->lock);
        if (!paused) {
            connection->pause_seen = 0;
            break;
        }
        if (connection->resumes == resumes && !connection->closing) {
            weivel_standard_lock_wait(connection->lock);
        }
    }
    open = !connection->closing;
    weivel_standard_lock_release(connection->lock);
    return open;
}

/** Waits out a pause a feed answered, whichever thread fed it; answers 0 once the connection is closing. */
static int await_resume_if_paused(driver_connection *connection) {
    int seen;
    weivel_standard_lock_acquire(connection->lock);
    seen = connection->pause_seen;
    weivel_standard_lock_release(connection->lock);
    return !seen || await_resume(connection);
}

static void note_pause(driver_connection *connection) {
    weivel_standard_lock_acquire(connection->lock);
    connection->pause_seen = 1;
    weivel_standard_lock_release(connection->lock);
}

/**
 * Feeds bytes the transport read and makes the FED runs the feed handed this thread; answers 0 once the connection
 * ended or a run let go of the reading, after which the thread holding it waits out a pause.
 */
static int feed(driver_connection *connection, const uint8_t *bytes, size_t length) {
    weivel_standard_wire_driver *driver = connection->driver;
    weivel_standard_wire_engine_outcome outcome =
        driver->api->feed(driver->engine, connection->id, bytes, length, NULL, NULL, NULL);
    if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_PAUSE) {
        note_pause(connection);
    }
    run_fed(thread_reading);
    return (outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE || outcome == WEIVEL_STANDARD_WIRE_ENGINE_PAUSE) &&
           !thread_reading->handed_on;
}

/**
 * Reads what has arrived, any pieces of any number of frames, and feeds it, so frames that arrived together cost one
 * read; the engine refuses a frame's length before a byte of the frame is allocated.
 */
static int read_some(driver_connection *connection) {
    size_t received = 0;
    return weivel_standard_wire_receive_some(connection->transport, connection->chunk, READ_CHUNK, &received) ==
               WEIVEL_STANDARD_WIRE_DONE &&
           feed(connection, connection->chunk, received);
}

static void signal_connection(driver_connection *connection, int *flag, int value);

/**
 * Stops the writer and closes the transport as soon as reading ends, so the other side hears the end at once while
 * the engine still waits out the calls in flight before ENDED.
 *
 * @implNote The writer is joined before the transport is closed and the field is cleared under the driver's lock
 * before it is, so neither the writer nor a thread holding that lock can reach a closed handle; on Windows a
 * connecting side's pipe has no half close, so this close is the only way its other side hears the end.
 */
static void close_when_read(driver_connection *connection) {
    weivel_standard_wire_driver *driver = connection->driver;
    weivel_standard_wire_connection *transport;
    weivel_standard_thread *writer;
    weivel_standard_lock_acquire(driver->lock);
    transport = connection->transport;
    writer = connection->writer;
    weivel_standard_lock_release(driver->lock);
    weivel_standard_wire_interrupt(transport);
    signal_connection(connection, &connection->closing, 1);
    weivel_standard_thread_join(writer);
    weivel_standard_lock_acquire(driver->lock);
    weivel_standard_lock_acquire(connection->lock);
    connection->writer_joined = 1;
    connection->transport = NULL;
    weivel_standard_lock_release(connection->lock);
    weivel_standard_lock_release(driver->lock);
    weivel_standard_wire_connection_close(transport);
}

/** Ends the connection once its holder's read failed, and lets every reading thread know reading ended. */
static void end_reading(driver_connection *connection) {
    weivel_standard_wire_driver *driver = connection->driver;
    close_when_read(connection);
    driver->api->end(driver->engine, connection->id, WEIVEL_STANDARD_WIRE_ENGINE_WHY_HOST, NULL);
    weivel_standard_lock_acquire(connection->lock);
    connection->reading_ended = 1;
    connection->reading_held = 0;
    weivel_standard_lock_wake_waiters(connection->lock);
    weivel_standard_lock_release(connection->lock);
}

/**
 * Reads and feeds while this thread holds the connection's reading, until a FED run let go of it or a read failed,
 * when this thread ends the connection.
 */
static void read_while_held(driver_connection *connection) {
    driver_reading reading;
    memset(&reading, 0, sizeof reading);
    reading.connection = connection;
    thread_reading = &reading;
    for (;;) {
        int read = await_resume_if_paused(connection) && read_some(connection);
        if (reading.handed_on) {
            break;
        }
        if (!read) {
            end_reading(connection);
            break;
        }
    }
    thread_reading = NULL;
}

/**
 * Waits, idle, until no thread holds the connection's reading and takes it; answers 0 once reading ended, or when
 * another reading thread is already idle, so a connection keeps one idle reading thread at most.
 */
static int take_reading(driver_connection *connection) {
    int taken = 0;
    weivel_standard_lock_acquire(connection->lock);
    for (;;) {
        if (connection->reading_ended) {
            break;
        }
        if (!connection->reading_held) {
            connection->reading_held = 1;
            taken = 1;
            break;
        }
        if (connection->idle_readers > 0) {
            break;
        }
        connection->idle_readers++;
        weivel_standard_lock_wait(connection->lock);
        connection->idle_readers--;
    }
    weivel_standard_lock_release(connection->lock);
    return taken;
}

static void finish_reader(driver_reader *reader) {
    weivel_standard_lock_acquire(reader->connection->lock);
    reader->finished = 1;
    weivel_standard_lock_release(reader->connection->lock);
}

/**
 * A reading thread of the connection: the first is started with it, and one more each time a FED run lets go of the
 * reading while no other is idle; one finding another idle returns, joined by the next thread added or when the
 * connection closes, so none outlives its record.
 */
static void read_connection(void *argument) {
    driver_reader *reader = argument;
    driver_connection *connection = reader->connection;
    if (connection->chunk == NULL) {
        end_reading(connection);
    }
    while (connection->chunk != NULL && take_reading(connection)) {
        read_while_held(connection);
    }
    finish_reader(reader);
}

/** Waits for an OUTGOING record; answers 0 once the connection is closing. */
static int await_write(driver_connection *connection) {
    int open;
    weivel_standard_lock_acquire(connection->lock);
    while (!connection->write_wanted && !connection->closing) {
        weivel_standard_lock_wait(connection->lock);
    }
    connection->write_wanted = 0;
    open = !connection->closing;
    weivel_standard_lock_release(connection->lock);
    return open;
}

static void write_connection(void *argument) {
    driver_connection *connection = argument;
    weivel_standard_wire_driver *driver = connection->driver;
    uint8_t *chunk = weivel_standard_memory_allocate(READ_CHUNK);
    while (chunk != NULL && await_write(connection)) {
        size_t length = 0;
        size_t needed = 0;
        int sent = 1;
        weivel_standard_wire_engine_outcome taken = WEIVEL_STANDARD_WIRE_ENGINE_NONE;
        while (sent && (taken = driver->api->take(driver->engine, connection->id, chunk, READ_CHUNK, &length,
                                                  &needed)) == WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
            sent = weivel_standard_wire_send(connection->transport, chunk, length) == WEIVEL_STANDARD_WIRE_DONE;
        }
        if (!sent || taken == WEIVEL_STANDARD_WIRE_ENGINE_ENDED) {
            interrupt_reading(connection, connection->transport);
            break;
        }
        driver->api->writable(driver->engine, connection->id);
    }
    weivel_standard_memory_release(chunk);
}

static void signal_connection(driver_connection *connection, int *flag, int value) {
    weivel_standard_lock_acquire(connection->lock);
    *flag = value;
    weivel_standard_lock_wake_waiters(connection->lock);
    weivel_standard_lock_release(connection->lock);
}

static weivel_standard_wire_engine_outcome open_connection(weivel_standard_wire_driver *driver,
                                                           weivel_standard_wire_connection *transport, uint32_t role,
                                                           uint64_t export_id, const uint8_t *secret,
                                                           size_t secret_length, uint64_t *id) {
    weivel_standard_wire_engine_opening opening;
    uint8_t nonce[WEIVEL_STANDARD_WIRE_ENGINE_NONCE_BYTES];
    driver_connection *connection = weivel_standard_memory_allocate_zeroed(1, sizeof *connection);
    weivel_standard_wire_engine_outcome outcome;
    uint64_t opened = 0;
    int started = 0;
    if (connection == NULL || (connection->lock = weivel_standard_lock_create()) == NULL) {
        weivel_standard_memory_release(connection);
        weivel_standard_wire_connection_close(transport);
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    if (!weivel_standard_wire_stream_random(nonce, sizeof nonce)) {
        weivel_standard_lock_destroy(connection->lock);
        weivel_standard_memory_release(connection);
        weivel_standard_wire_connection_close(transport);
        return WEIVEL_STANDARD_WIRE_ENGINE_REFUSED;
    }
    connection->driver = driver;
    connection->transport = transport;
    connection->export_id = export_id;
    connection->chunk = weivel_standard_memory_allocate(READ_CHUNK);
    memset(&opening, 0, sizeof opening);
    opening.size = (uint32_t)sizeof opening;
    opening.role = role;
    opening.export_id = export_id;
    opening.secret = secret;
    opening.secret_length = secret_length;
    opening.nonce = nonce;
    opening.now = (int64_t)weivel_standard_wire_stream_now();
    opening.try_write = write_now;
    opening.try_write_context = connection;
    weivel_standard_lock_acquire(driver->lock);
    outcome = driver->stopping ? WEIVEL_STANDARD_WIRE_ENGINE_ENDED
                               : driver->api->open(driver->engine, &opening, &connection->id);
    if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        connection->next = driver->connections;
        driver->connections = connection;
        weivel_standard_lock_acquire(connection->lock);
        started = add_reader_locked(connection);
        weivel_standard_lock_release(connection->lock);
        connection->writer = weivel_standard_thread_start(write_connection, connection, 0);
        started = started && connection->writer != NULL;
        opened = connection->id;
    }
    weivel_standard_lock_release(driver->lock);
    if (outcome != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        weivel_standard_lock_destroy(connection->lock);
        weivel_standard_memory_release(connection->chunk);
        weivel_standard_memory_release(connection);
        weivel_standard_wire_connection_close(transport);
        return outcome;
    }
    if (!started) {
        driver->api->end(driver->engine, opened, WEIVEL_STANDARD_WIRE_ENGINE_WHY_MEMORY, NULL);
    }
    if (id != NULL) {
        *id = opened;
    }
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/* Records. */

typedef struct record_reader {
    const uint8_t *at;
    size_t left;
} record_reader;

/** Copies a record's text, which is not terminated in the record, into `into`; answers it. */
static const char *read_text(record_reader *reader, char *into, size_t capacity) {
    uint32_t length = reader->left >= 4 ? wire_get_u32(reader->at) : 0;
    size_t copied;
    if (reader->left < 4 || length > reader->left - 4) {
        into[0] = 0;
        return into;
    }
    copied = length < capacity - 1 ? length : capacity - 1;
    memcpy(into, reader->at + 4, copied);
    into[copied] = 0;
    reader->at += 4 + (size_t)length;
    reader->left -= 4 + (size_t)length;
    return into;
}

/** Copies a record's text, terminated, to `*area` and moves past it; NULL when the record ends first. */
static const char *take_text(record_reader *reader, char **area) {
    uint32_t length;
    char *text = *area;
    if (reader->left < 4) {
        return NULL;
    }
    length = wire_get_u32(reader->at);
    if (length > reader->left - 4) {
        return NULL;
    }
    memcpy(text, reader->at + 4, length);
    text[length] = 0;
    *area += (size_t)length + 1;
    reader->at += 4 + (size_t)length;
    reader->left -= 4 + (size_t)length;
    return text;
}

static int skip_text(record_reader *reader) {
    uint32_t length;
    if (reader->left < 4 || (length = wire_get_u32(reader->at)) > reader->left - 4) {
        return 0;
    }
    reader->at += 4 + (size_t)length;
    reader->left -= 4 + (size_t)length;
    return 1;
}

/** The capability count a MIRROR record states past its two names; 0 when it ends first. */
static uint32_t stated_count(record_reader reader) {
    return skip_text(&reader) && skip_text(&reader) && reader.left >= 4 ? wire_get_u32(reader.at) : 0;
}

/** Reads one capability of a MIRROR record into `into`, its name into `*area`; 0 when the record ends first. */
static int read_mirrored(record_reader *reader, weivel_standard_wire_driver_capability *into, char **area) {
    uint32_t operations;
    if (reader->left < 8) {
        return 0;
    }
    into->entry = wire_get_u64(reader->at);
    reader->at += 8;
    reader->left -= 8;
    into->capability = take_text(reader, area);
    if (into->capability == NULL || reader->left < 4) {
        return 0;
    }
    operations = wire_get_u32(reader->at);
    reader->at += 4;
    reader->left -= 4;
    if (((size_t)operations + 7u) / 8u > reader->left) {
        return 0;
    }
    reader->at += ((size_t)operations + 7u) / 8u;
    reader->left -= ((size_t)operations + 7u) / 8u;
    return 1;
}

/** The fewest bytes one capability of a MIRROR record takes: its entry, its name's length and its operation count. */
#define MIRRORED_LEAST_BYTES 16u

/** A mirror the driver cannot hand the host whole is logged and reported REFUSED, never skipped or cut short. */
static void refuse_mirror(weivel_standard_wire_driver *driver, uint64_t mirror) {
    if (driver->callbacks.log != NULL) {
        driver->callbacks.log(driver->callbacks.context, WEIVEL_STANDARD_WIRE_ENGINE_WARNING,
                              "a mirror the driver could not read whole or make room for is refused");
    }
    driver->api->mirrored(driver->engine, mirror, WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_REFUSED);
}

/** Reads a MIRROR record whole into `capabilities` and `area`; 0 when it does not read whole. */
static int read_mirror(record_reader *reader, const char **import_name, const char **identity, uint32_t count,
                       weivel_standard_wire_driver_capability *capabilities, char *area) {
    uint32_t at;
    *import_name = take_text(reader, &area);
    *identity = *import_name == NULL ? NULL : take_text(reader, &area);
    if (*identity == NULL || reader->left < 4 || wire_get_u32(reader->at) != count) {
        return 0;
    }
    reader->at += 4;
    reader->left -= 4;
    for (at = 0; at < count; at++) {
        if (!read_mirrored(reader, &capabilities[at], &area)) {
            return 0;
        }
    }
    return 1;
}

static void act_on_mirror(weivel_standard_wire_driver *driver, const uint8_t *record, size_t length) {
    weivel_standard_wire_driver_capability *capabilities = NULL;
    const char *import_name = NULL;
    const char *identity = NULL;
    char *area = NULL;
    record_reader reader;
    uint32_t count = 0;
    uint64_t mirror;
    if (length < 24 || driver->callbacks.mirror == NULL) {
        return;
    }
    mirror = wire_get_u64(record + 16);
    reader.at = record + 24;
    reader.left = length - 24;
    count = stated_count(reader);
    if (count <= reader.left / MIRRORED_LEAST_BYTES) {
        capabilities = weivel_standard_memory_allocate_zeroed(count == 0 ? 1 : count, sizeof *capabilities);
        area = weivel_standard_memory_allocate(reader.left + (size_t)count + 2);
    }
    if (capabilities == NULL || area == NULL ||
        !read_mirror(&reader, &import_name, &identity, count, capabilities, area)) {
        refuse_mirror(driver, mirror);
    } else {
        driver->callbacks.mirror(driver->callbacks.context, wire_get_u64(record + 8), mirror, import_name, identity,
                                 count, capabilities);
    }
    weivel_standard_memory_release(capabilities);
    weivel_standard_memory_release(area);
}

/** Takes the connection off the driver's list; NULL when it is not on it. */
static driver_connection *unlist_connection(weivel_standard_wire_driver *driver, uint64_t id) {
    driver_connection **link;
    driver_connection *found = NULL;
    weivel_standard_lock_acquire(driver->lock);
    for (link = &driver->connections; *link != NULL; link = &(*link)->next) {
        if ((*link)->id == id) {
            found = *link;
            *link = found->next;
            break;
        }
    }
    weivel_standard_lock_release(driver->lock);
    return found;
}

/** Interrupts the transport unless the reader already closed it. */
static void interrupt_transport(driver_connection *connection) {
    weivel_standard_lock_acquire(connection->driver->lock);
    interrupt_reading(connection, connection->transport);
    weivel_standard_lock_release(connection->driver->lock);
}

/** Joins every reading thread of the connection; none is added once it is closing. */
static void join_readers(driver_connection *connection) {
    for (;;) {
        driver_reader *reader;
        weivel_standard_lock_acquire(connection->lock);
        reader = connection->readers;
        if (reader != NULL) {
            connection->readers = reader->next;
        }
        weivel_standard_lock_release(connection->lock);
        if (reader == NULL) {
            return;
        }
        weivel_standard_thread_join(reader->thread);
        weivel_standard_memory_release(reader);
    }
}

/**
 * Joins an unlisted connection's threads, which a closing flag and an interrupted read end promptly, and closes the
 * transport where no reader did, which gives its place in the listener's census back. Never called holding the
 * driver's lock, which the reader takes on its way out.
 */
static void stop_connection_threads(driver_connection *connection) {
    weivel_standard_wire_connection *transport;
    interrupt_transport(connection);
    signal_connection(connection, &connection->closing, 1);
    join_readers(connection);
    if (!connection->writer_joined) {
        weivel_standard_thread_join(connection->writer);
    }
    weivel_standard_lock_acquire(connection->driver->lock);
    weivel_standard_lock_acquire(connection->lock);
    transport = connection->transport;
    connection->transport = NULL;
    connection->writer_joined = 1;
    weivel_standard_lock_release(connection->lock);
    weivel_standard_lock_release(connection->driver->lock);
    weivel_standard_wire_connection_close(transport);
}

static void free_connection_record(driver_connection *connection) {
    weivel_standard_lock_destroy(connection->lock);
    weivel_standard_memory_release(connection->chunk);
    weivel_standard_memory_release(connection);
}

static void close_connection(driver_connection *connection) {
    stop_connection_threads(connection);
    free_connection_record(connection);
}

/**
 * Closes the connection's transport at once; the host hears ENDED on the release lane, after the releases. Answers 0
 * when the lane had no memory for it, the transport closed all the same, so acting on it again only queues it.
 */
static int act_on_ended(weivel_standard_wire_driver *driver, const uint8_t *record, size_t length) {
    driver_connection *connection = unlist_connection(driver, wire_get_u64(record + 8));
    lane_item item;
    record_reader reader;
    if (connection != NULL) {
        close_connection(connection);
    }
    if (driver->callbacks.ended == NULL) {
        return 1;
    }
    memset(&item, 0, sizeof item);
    item.kind = LANE_ENDED;
    item.first = wire_get_u64(record + 8);
    item.connection = item.first;
    item.number = wire_get_u32(record + 16);
    reader.at = record + 20;
    reader.left = length - 20;
    read_text(&reader, item.detail, sizeof item.detail);
    return lane_push(driver, &item);
}

static void act_on_log(weivel_standard_wire_driver *driver, const uint8_t *record, size_t length) {
    char text[512];
    record_reader reader;
    reader.at = record + 12;
    reader.left = length - 12;
    if (driver->callbacks.log != NULL) {
        driver->callbacks.log(driver->callbacks.context, wire_get_u32(record + 8),
                              read_text(&reader, text, sizeof text));
    }
}

/** Acts on a connection's record under the driver's lock, so a destroy closing the connection meanwhile waits. */
static void act_on_connection(weivel_standard_wire_driver *driver, uint32_t kind, uint64_t id) {
    driver_connection *connection;
    uint64_t export_id;
    weivel_standard_lock_acquire(driver->lock);
    for (connection = driver->connections; connection != NULL && connection->id != id;
         connection = connection->next) {
    }
    if (connection != NULL && kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_OUTGOING) {
        signal_connection(connection, &connection->write_wanted, 1);
    } else if (connection != NULL && kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RESUME) {
        weivel_standard_lock_acquire(connection->lock);
        connection->resumes++;
        weivel_standard_lock_wake_waiters(connection->lock);
        weivel_standard_lock_release(connection->lock);
    } else if (connection != NULL && kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_CONNECTED) {
        weivel_standard_wire_proven(connection->transport);
    }
    export_id = connection == NULL ? 0 : connection->export_id;
    weivel_standard_lock_release(driver->lock);
    if (connection != NULL && kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_CONNECTED &&
        driver->callbacks.connected != NULL) {
        driver->callbacks.connected(driver->callbacks.context, id, export_id);
    }
}

static const char NO_SERVE_REFUSAL[] = "this program gave its driver no serve, so it serves none of its providers";
static const char POOL_REFUSAL[] = "this program's threads are all in use";
static const char MEMORY_REFUSAL[] = "this program had no memory to hand the call to its serve";
static const char SHORT_REFUSAL[] = "the driver could not read the call whole";

/** The bytes of a SERVE record before its staged inputs. */
#define SERVE_INPUTS 44u

static void warn(weivel_standard_wire_driver *driver, const char *text) {
    if (driver->callbacks.log != NULL) {
        driver->callbacks.log(driver->callbacks.context, WEIVEL_STANDARD_WIRE_ENGINE_WARNING, text);
    }
}

/** The job a SERVE record hands a pool thread, its staged inputs copied; NULL when memory ran out. */
static driver_job *serve_job(const uint8_t *record, size_t length) {
    driver_job *job = weivel_standard_memory_allocate_zeroed(1, sizeof *job);
    if (job == NULL) {
        return NULL;
    }
    job->kind = JOB_SERVE;
    job->id = wire_get_u64(record + 8);
    job->subject = wire_get_u64(record + 16);
    job->capability = wire_get_u32(record + 24);
    job->operation = wire_get_u32(record + 28);
    job->blocking = wire_get_u32(record + 32);
    job->extra = wire_get_u64(record + 36);
    job->inputs_length = length - SERVE_INPUTS;
    if (job->inputs_length > 0) {
        job->inputs = weivel_standard_memory_allocate(job->inputs_length);
        if (job->inputs == NULL) {
            weivel_standard_memory_release(job);
            return NULL;
        }
        memcpy(job->inputs, record + SERVE_INPUTS, job->inputs_length);
    }
    return job;
}

/**
 * Hands a SERVE record to `serve` on a pool thread, or answers it REFUSED at once when there is no `serve` or no
 * thread for it, since the engine holds every SERVE until it is answered.
 */
static void act_on_serve(weivel_standard_wire_driver *driver, const uint8_t *record, size_t length) {
    driver_job *job = NULL;
    const char *refusal = NULL;
    if (length < 16) {
        warn(driver, "a SERVE record too short to name its call was ignored");
        return;
    }
    if (length < SERVE_INPUTS) {
        refusal = SHORT_REFUSAL;
    } else if (driver->callbacks.serve == NULL) {
        refusal = NO_SERVE_REFUSAL;
    } else if ((job = serve_job(record, length)) == NULL) {
        refusal = MEMORY_REFUSAL;
    } else if (!submit_job(driver, job, 0)) {
        free_job(job);
        refusal = POOL_REFUSAL;
    }
    if (refusal != NULL) {
        engine_host_refuse(driver->engine, wire_get_u64(record + 8), refusal);
    }
}

/** The bytes of a RELEASE record: its token, connection, capability, operation and what is released. */
#define RELEASE_BYTES 40u

/**
 * Queues a RELEASE, LET_GO, PROVIDER_IDLE or CANCELS_RAN record on the release lane; ignored when the host gave no
 * callback. Answers 0 when the lane had no memory for it.
 */
static int act_on_lane_record(weivel_standard_wire_driver *driver, uint32_t kind, const uint8_t *record,
                               size_t length) {
    const weivel_standard_wire_driver_callbacks *callbacks = &driver->callbacks;
    lane_item item;
    memset(&item, 0, sizeof item);
    item.first = length >= 16 ? wire_get_u64(record + 8) : 0;
    if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RELEASE && callbacks->release != NULL && length >= RELEASE_BYTES) {
        item.kind = LANE_RELEASE;
        item.has_provider = 1;
        item.provider = item.first;
        item.job.kind = JOB_RELEASE;
        item.connection = wire_get_u64(record + 16);
        item.job.subject = item.first;
        item.job.connection = item.connection;
        item.job.capability = wire_get_u32(record + 24);
        item.job.operation = wire_get_u32(record + 28);
        item.job.extra = wire_get_u64(record + 32);
    } else if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LET_GO && callbacks->let_go != NULL && length >= 32) {
        item.kind = LANE_LET_GO;
        item.second = wire_get_u64(record + 16);
        item.third = wire_get_u64(record + 24);
    } else if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_PROVIDER_IDLE && callbacks->provider_idle != NULL &&
               length >= 16) {
        item.kind = LANE_PROVIDER_IDLE;
        item.has_provider = engine_provider_token(driver->engine, item.first, &item.provider);
    } else if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_CANCELS_RAN && callbacks->cancels_ran != NULL &&
               length >= 16) {
        item.kind = LANE_CANCELS_RAN;
        item.connection = item.first;
    } else {
        return 1;
    }
    return lane_push(driver, &item);
}

/** Acts on one record; answers 0 only for a release lane record the lane had no memory for, to be tried again. */
static int act_on_record(weivel_standard_wire_driver *driver, const uint8_t *record, size_t length) {
    uint32_t kind = wire_get_u32(record);
    switch (kind) {
    case WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR:
        act_on_mirror(driver, record, length);
        break;
    case WEIVEL_STANDARD_WIRE_ENGINE_RECORD_WITHDRAWN:
        if (driver->callbacks.withdrawn != NULL) {
            driver->callbacks.withdrawn(driver->callbacks.context, wire_get_u64(record + 8));
        }
        break;
    case WEIVEL_STANDARD_WIRE_ENGINE_RECORD_PROVIDER_IDLE:
    case WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RELEASE:
    case WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LET_GO:
    case WEIVEL_STANDARD_WIRE_ENGINE_RECORD_CANCELS_RAN:
        return act_on_lane_record(driver, kind, record, length);
    case WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ENDED:
        return act_on_ended(driver, record, length);
    case WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LOG:
        act_on_log(driver, record, length);
        break;
    case WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LISTED:
        if (driver->callbacks.listed != NULL && length >= 20) {
            driver->callbacks.listed(driver->callbacks.context, wire_get_u64(record + 8), wire_get_u32(record + 16));
        }
        break;
    case WEIVEL_STANDARD_WIRE_ENGINE_RECORD_SERVE:
        act_on_serve(driver, record, length);
        break;
    case WEIVEL_STANDARD_WIRE_ENGINE_RECORD_OUTGOING:
    case WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RESUME:
    case WEIVEL_STANDARD_WIRE_ENGINE_RECORD_CONNECTED:
        act_on_connection(driver, kind, wire_get_u64(record + 8));
        break;
    default:
        break;
    }
    return 1;
}

/** A kind no record has, which marks a signal in the area as acted on early. */
#define RECORD_ACTED_ON 0xFFFFFFFFu
#define SIGNALS_PER_TAKE 64u

static int is_signal(uint32_t kind) {
    return kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_OUTGOING || kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RESUME;
}

/**
 * Acts on every OUTGOING and RESUME in the area from `from` on, marking each acted on, and on every one still in the
 * engine's queue, while a record ahead of them waits: each only wakes a connection's writer or reader to look at what
 * the engine already holds, so acting on one early reorders nothing the host sees.
 */
static void deliver_signals(weivel_standard_wire_driver *driver, weivel_standard_wire_engine_area *area, size_t from) {
    uint32_t kinds[SIGNALS_PER_TAKE];
    uint64_t connections[SIGNALS_PER_TAKE];
    size_t taken;
    size_t at;
    for (at = from; at + 16 <= area->out_length; at += wire_get_u32(area->out + at + 4)) {
        uint32_t kind = wire_get_u32(area->out + at);
        if (is_signal(kind)) {
            act_on_connection(driver, kind, wire_get_u64(area->out + at + 8));
            wire_put_u32(area->out + at, RECORD_ACTED_ON);
        }
    }
    do {
        taken = engine_take_signals(driver->engine, kinds, connections, SIGNALS_PER_TAKE);
        for (at = 0; at < taken; at++) {
            act_on_connection(driver, kinds[at], connections[at]);
        }
    } while (taken == SIGNALS_PER_TAKE);
}

/**
 * Acts on the record at `at`. While the lane has no memory for it, every OUTGOING and RESUME behind it is still acted
 * on and it is tried again each tick, so a host's release making a stand-in call, which needs its frames written and
 * its answer read, never waits on the lane; the records behind it otherwise wait, so the lane's order holds.
 */
static void act_until_taken(weivel_standard_wire_driver *driver, weivel_standard_wire_engine_area *area, size_t at,
                            size_t length) {
    int warned = 0;
    while (!act_on_record(driver, area->out + at, length)) {
        if (!warned) {
            warn(driver, "a record the release lane had no memory for waits until there is");
            warned = 1;
        }
        deliver_signals(driver, area, at + length);
        weivel_standard_thread_sleep(TIMER_TICK);
    }
}

static void wake(void *context) {
    weivel_standard_wire_driver *driver = context;
    weivel_standard_lock_acquire(driver->drain_lock);
    if (!driver->woken) {
        activity_begin(driver);
    }
    driver->woken = 1;
    weivel_standard_lock_wake_waiters(driver->drain_lock);
    weivel_standard_lock_release(driver->drain_lock);
}

/** Clears the wake flag, then drains until nothing is pending, so a record queued meanwhile wakes it again. */
static int await_wake(weivel_standard_wire_driver *driver) {
    int running;
    weivel_standard_lock_acquire(driver->drain_lock);
    if (driver->drain_counted) {
        driver->drain_counted = 0;
        activity_end(driver);
    }
    while (!driver->woken && !driver->drain_stopping) {
        weivel_standard_lock_wait(driver->drain_lock);
    }
    if (driver->woken) {
        driver->woken = 0;
        driver->drain_counted = 1;
    }
    running = !driver->drain_stopping;
    weivel_standard_lock_release(driver->drain_lock);
    return running;
}

/**
 * The most bytes one record can take. A SERVE or ANSWERED record is staged into a buffer reserved under the frame
 * limit, and a MIRROR record is never longer than the list frame it came from, so the frame limit holds every record.
 */
static size_t record_limit(const weivel_standard_wire_driver *driver) {
    return ENGINE_OF(driver->engine)->limits.frame_bytes;
}

/** Replaces the area's out region with one of `capacity` bytes; 0 when there was no memory, the old one kept. */
static int resize_area(weivel_standard_wire_engine_area *area, size_t capacity) {
    uint8_t *out = weivel_standard_memory_allocate(capacity);
    if (out == NULL) {
        return 0;
    }
    weivel_standard_memory_release(area->out);
    area->out = out;
    area->out_capacity = capacity;
    return 1;
}

static int driver_is_stopping(weivel_standard_wire_driver *driver) {
    int stopping;
    weivel_standard_lock_acquire(driver->lock);
    stopping = driver->stopping;
    weivel_standard_lock_release(driver->lock);
    return stopping;
}

static int drain_is_stopping(weivel_standard_wire_driver *driver) {
    int stopping;
    weivel_standard_lock_acquire(driver->drain_lock);
    stopping = driver->drain_stopping;
    weivel_standard_lock_release(driver->drain_lock);
    return stopping;
}

static const char OVERSIZED_REFUSAL[] = "the call's record passed the frame limit, which no record may";

/**
 * Takes a record past the frame limit out of the queue, which no record can be (`record_limit`), so that one never
 * holds back what is queued behind it: a SERVE is answered REFUSED, any other kind is logged and dropped.
 */
static void drop_oversized(weivel_standard_wire_driver *driver) {
    uint8_t head[16];
    size_t length = engine_take_oversized_record(driver->engine, record_limit(driver), head, sizeof head);
    if (length == sizeof head && wire_get_u32(head) == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_SERVE) {
        engine_host_refuse(driver->engine, wire_get_u64(head + 8), OVERSIZED_REFUSAL);
    }
    if (length > 0) {
        warn(driver, "a record past the frame limit was taken out of the queue");
    }
}

/**
 * Makes room for a record the area cannot hold, which the engine keeps at the head of its queue meanwhile; while there
 * is no memory for it, waits a tick and tries again, so nothing behind it is ever skipped. Answers 0 only once the
 * driver is stopping.
 */
static int make_room(weivel_standard_wire_driver *driver, weivel_standard_wire_engine_area *area, size_t needed) {
    int warned = 0;
    if (needed > record_limit(driver)) {
        drop_oversized(driver);
        return 1;
    }
    while (!resize_area(area, needed)) {
        if (!warned) {
            warn(driver, "a record the driver had no room for waits until there is");
            warned = 1;
        }
        if (drain_is_stopping(driver) || driver_is_stopping(driver)) {
            return 0;
        }
        deliver_signals(driver, area, area->out_length);
        weivel_standard_thread_sleep(TIMER_TICK);
    }
    return 1;
}

static void drain_records(weivel_standard_wire_driver *driver, weivel_standard_wire_engine_area *area) {
    for (;;) {
        uint32_t count = 0;
        uint32_t pending = 0;
        weivel_standard_wire_engine_outcome outcome = driver->api->records(driver->engine, area, &count, &pending);
        if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
            size_t at = 0;
            while (at + 8 <= area->out_length) {
                size_t length = wire_get_u32(area->out + at + 4);
                act_until_taken(driver, area, at, length);
                at += length;
            }
        } else if (outcome != WEIVEL_STANDARD_WIRE_ENGINE_SPACE || !make_room(driver, area, count)) {
            break;
        }
    }
    if (area->out_capacity > RECORD_AREA) {
        resize_area(area, RECORD_AREA);
    }
}

static void drain(void *argument) {
    weivel_standard_wire_driver *driver = argument;
    weivel_standard_wire_engine_area area;
    memset(&area, 0, sizeof area);
    area.size = (uint32_t)sizeof area;
    area.out = weivel_standard_memory_allocate(RECORD_AREA);
    area.out_capacity = area.out == NULL ? 0 : RECORD_AREA;
    while (area.out != NULL && await_wake(driver)) {
        drain_records(driver, &area);
    }
    if (area.out != NULL) {
        drain_records(driver, &area);
    }
    weivel_standard_memory_release(area.out);
}

/** Advances the engine's time each tick, so handshake, list and withdrawal deadlines end what ran past them. */
static void tick(void *argument) {
    weivel_standard_wire_driver *driver = argument;
    for (;;) {
        int stopping;
        weivel_standard_lock_acquire(driver->lock);
        stopping = driver->stopping;
        weivel_standard_lock_release(driver->lock);
        if (stopping) {
            return;
        }
        driver->api->advance(driver->engine, (int64_t)weivel_standard_wire_stream_now(), NULL);
        weivel_standard_thread_sleep(TIMER_TICK);
    }
}

/* Making and freeing. */

static void free_driver(weivel_standard_wire_driver *driver) {
    weivel_standard_lock_destroy(driver->lock);
    weivel_standard_lock_destroy(driver->drain_lock);
    weivel_standard_lock_destroy(driver->pool_lock);
    weivel_standard_lock_destroy(driver->lane_lock);
    weivel_standard_lock_destroy(driver->activity_lock);
    free_keys(driver);
    weivel_standard_memory_release(driver->lane_slots);
    weivel_standard_memory_release(driver);
}

static weivel_standard_wire_engine_outcome make_engine(weivel_standard_wire_driver *driver,
                                                       const weivel_standard_wire_driver_options *read) {
    weivel_standard_wire_engine_options options;
    uint64_t seed = 0;
    if (!weivel_standard_wire_stream_random(&seed, sizeof seed)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_REFUSED;
    }
    memset(&options, 0, sizeof options);
    options.size = (uint32_t)sizeof options;
    options.version = WEIVEL_STANDARD_WIRE_ENGINE_VERSION;
    options.limits = read->limits;
    options.bounds = read->bounds;
    options.wake = wake;
    options.wake_context = driver;
    options.submit = submit;
    options.submit_context = driver;
    options.seed = seed;
    options.withdrawal_milliseconds = read->withdrawal_milliseconds;
    options.waits = hand_reading_on;
    options.waits_context = driver;
    return driver->api->create(&options, &driver->engine);
}

weivel_standard_wire_engine_outcome weivel_standard_wire_driver_create(
    const weivel_standard_wire_driver_options *options, weivel_standard_wire_driver **made) {
    weivel_standard_wire_driver_options read;
    weivel_standard_wire_driver *driver;
    weivel_standard_wire_engine_outcome outcome;
    uint32_t slot;
    if (options == NULL || made == NULL || options->size < OPTIONS_FIRST_SHAPE) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    weivel_standard_sized_read(&read, sizeof read, options);
    driver = weivel_standard_memory_allocate_zeroed(1, sizeof *driver);
    if (driver == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    if (read.callbacks != NULL && read.callbacks->size >= CALLBACKS_FIRST_SHAPE) {
        weivel_standard_sized_read(&driver->callbacks, sizeof driver->callbacks, read.callbacks);
    }
    driver->api = weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    driver->ceiling = read.thread_ceiling != 0 ? read.thread_ceiling : (sizeof(void *) >= 8 ? 1024u : 256u);
    driver->lock = weivel_standard_lock_create();
    driver->drain_lock = weivel_standard_lock_create();
    driver->pool_lock = weivel_standard_lock_create();
    driver->lane_lock = weivel_standard_lock_create();
    driver->activity_lock = weivel_standard_lock_create();
    driver->lane_slots = weivel_standard_memory_allocate_zeroed(LANE_SLOTS, sizeof *driver->lane_slots);
    if (driver->lock == NULL || driver->drain_lock == NULL || driver->pool_lock == NULL || driver->lane_lock == NULL ||
        driver->activity_lock == NULL || driver->lane_slots == NULL) {
        free_driver(driver);
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    for (slot = 0; slot < LANE_SLOTS; slot++) {
        driver->lane_slots[slot].next = driver->lane_free;
        driver->lane_free = &driver->lane_slots[slot];
    }
    outcome = make_engine(driver, &read);
    if (outcome != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        free_driver(driver);
        return outcome;
    }
    driver->release_worker =
        weivel_standard_thread_start(work_releases, driver, WEIVEL_STANDARD_WIRE_DRIVER_STACK_BYTES);
    driver->lane = weivel_standard_thread_start(run_lane, driver, WEIVEL_STANDARD_WIRE_DRIVER_STACK_BYTES);
    driver->drain = weivel_standard_thread_start(drain, driver, 0);
    driver->timer = weivel_standard_thread_start(tick, driver, 0);
    if (driver->release_worker == NULL || driver->lane == NULL || driver->drain == NULL || driver->timer == NULL) {
        weivel_standard_wire_driver_destroy(driver);
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    *made = driver;
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

weivel_standard_wire_engine *weivel_standard_wire_driver_engine(weivel_standard_wire_driver *driver) {
    return driver == NULL ? NULL : driver->engine;
}

const weivel_standard_wire_engine_functions *weivel_standard_wire_driver_api(void) {
    return weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
}

/* Listening and connecting. */

static void accept_connections(void *argument) {
    driver_listener *listener = argument;
    for (;;) {
        weivel_standard_wire_connection *transport = NULL;
        weivel_standard_wire_outcome outcome = weivel_standard_wire_accept(listener->transport, &transport, NULL);
        if (outcome == WEIVEL_STANDARD_WIRE_END_OF_STREAM) {
            return;
        }
        if (outcome == WEIVEL_STANDARD_WIRE_DONE) {
            open_connection(listener->driver, transport, WEIVEL_STANDARD_WIRE_ENGINE_ROLE_ACCEPTED,
                            listener->export_id, listener->secret, listener->secret_length, NULL);
        } else if (outcome != WEIVEL_STANDARD_WIRE_REFUSED) {
            weivel_standard_thread_sleep(TIMER_TICK);
        }
    }
}

static int secret_is_usable(const uint8_t *secret, size_t length) {
    return secret != NULL && length >= WEIVEL_STANDARD_WIRE_SECRET_MINIMUM && length <= WEIVEL_STANDARD_WIRE_SECRET_LIMIT;
}

weivel_standard_wire_engine_outcome weivel_standard_wire_driver_listen(weivel_standard_wire_driver *driver,
                                                                       uint64_t export_id, const char *endpoint,
                                                                       const uint8_t *secret, size_t secret_length,
                                                                       weivel_standard_refusal *refusal) {
    driver_listener *listener;
    weivel_standard_wire_outcome outcome;
    if (driver == NULL || endpoint == NULL || export_id == 0 || !secret_is_usable(secret, secret_length)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    listener = weivel_standard_memory_allocate_zeroed(1, sizeof *listener);
    if (listener == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    outcome = weivel_standard_wire_listen(endpoint, &listener->transport, refusal);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        weivel_standard_memory_release(listener);
        return outcome == WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY ? WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY
                                                             : WEIVEL_STANDARD_WIRE_ENGINE_REFUSED;
    }
    listener->driver = driver;
    listener->export_id = export_id;
    memcpy(listener->secret, secret, secret_length);
    listener->secret_length = secret_length;
    listener->accepting = weivel_standard_thread_start(accept_connections, listener, 0);
    if (listener->accepting == NULL) {
        weivel_standard_wire_listener_close(listener->transport);
        weivel_standard_memory_release(listener);
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    weivel_standard_lock_acquire(driver->lock);
    listener->next = driver->listeners;
    driver->listeners = listener;
    weivel_standard_lock_release(driver->lock);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

weivel_standard_wire_engine_outcome weivel_standard_wire_driver_connect(weivel_standard_wire_driver *driver,
                                                                        const char *endpoint, const uint8_t *secret,
                                                                        size_t secret_length, uint64_t *connection,
                                                                        weivel_standard_refusal *refusal) {
    weivel_standard_wire_connection *transport = NULL;
    weivel_standard_wire_outcome outcome;
    if (driver == NULL || endpoint == NULL || connection == NULL || !secret_is_usable(secret, secret_length)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    outcome = weivel_standard_wire_connect_unproven(endpoint, 0, &transport, refusal);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        return outcome == WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY ? WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY
                                                             : WEIVEL_STANDARD_WIRE_ENGINE_REFUSED;
    }
    return open_connection(driver, transport, WEIVEL_STANDARD_WIRE_ENGINE_ROLE_CONNECTED, 0, secret, secret_length,
                           connection);
}

weivel_standard_wire_engine_outcome weivel_standard_wire_driver_end(weivel_standard_wire_driver *driver,
                                                                    uint64_t id) {
    driver_connection *connection;
    if (driver == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    weivel_standard_lock_acquire(driver->lock);
    for (connection = driver->connections; connection != NULL && connection->id != id;
         connection = connection->next) {
    }
    if (connection != NULL) {
        interrupt_reading(connection, connection->transport);
    }
    weivel_standard_lock_release(driver->lock);
    return driver->api->end(driver->engine, id, WEIVEL_STANDARD_WIRE_ENGINE_WHY_HOST, NULL);
}

weivel_standard_wire_engine_outcome weivel_standard_wire_driver_accepted(weivel_standard_wire_driver *driver,
                                                                         uint64_t export_id, uint64_t *connections,
                                                                         size_t capacity, size_t *count) {
    driver_connection *connection;
    size_t found = 0;
    if (driver == NULL || count == NULL || (connections == NULL && capacity > 0)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    weivel_standard_lock_acquire(driver->lock);
    for (connection = driver->connections; connection != NULL; connection = connection->next) {
        if (export_id != 0 && connection->export_id == export_id) {
            if (found < capacity) {
                connections[found] = connection->id;
            }
            found++;
        }
    }
    weivel_standard_lock_release(driver->lock);
    *count = found;
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/* Stopping. */

static void stop_listeners(weivel_standard_wire_driver *driver) {
    while (driver->listeners != NULL) {
        driver_listener *listener = driver->listeners;
        driver->listeners = listener->next;
        weivel_standard_wire_listener_interrupt(listener->transport);
        weivel_standard_thread_join(listener->accepting);
        weivel_standard_wire_listener_close(listener->transport);
        weivel_standard_memory_release(listener);
    }
}

static void stop_connections(weivel_standard_wire_driver *driver) {
    for (;;) {
        driver_connection *connection;
        weivel_standard_lock_acquire(driver->lock);
        connection = driver->connections;
        if (connection != NULL) {
            driver->connections = connection->next;
        }
        weivel_standard_lock_release(driver->lock);
        if (connection == NULL) {
            return;
        }
        interrupt_transport(connection);
        driver->api->end(driver->engine, connection->id, WEIVEL_STANDARD_WIRE_ENGINE_WHY_HOST, NULL);
        stop_connection_threads(connection);
        connection->next = driver->stopped;
        driver->stopped = connection;
    }
}

/**
 * Frees the records of the connections destroy stopped, once the pool, the drain and the lane have returned: a call
 * answered on the pool, a host's serve or a release may still write through a record until then.
 */
static void free_stopped_connections(weivel_standard_wire_driver *driver) {
    while (driver->stopped != NULL) {
        driver_connection *connection = driver->stopped;
        driver->stopped = connection->next;
        free_connection_record(connection);
    }
}

/** Frees every connection the drain did not close, once the drain thread, the last that reads them, has stopped. */
static void free_connections(weivel_standard_wire_driver *driver) {
    while (driver->connections != NULL) {
        driver_connection *connection = driver->connections;
        driver->connections = connection->next;
        close_connection(connection);
    }
}

static void stop_pool(weivel_standard_wire_driver *driver) {
    weivel_standard_lock_acquire(driver->pool_lock);
    driver->pool_stopping = 1;
    weivel_standard_lock_wake_waiters(driver->pool_lock);
    weivel_standard_lock_release(driver->pool_lock);
    while (driver->workers != NULL) {
        driver_worker *worker = driver->workers;
        driver->workers = worker->next;
        weivel_standard_thread_join(worker->thread);
        weivel_standard_memory_release(worker);
    }
    weivel_standard_thread_join(driver->release_worker);
    while (driver->jobs != NULL) {
        driver_job *job = driver->jobs;
        driver->jobs = job->next;
        free_job(job);
    }
    while (driver->releases != NULL) {
        driver_job *job = driver->releases;
        driver->releases = job->next;
        free_job(job);
    }
}

/**
 * Waits until the pool, the drain and the lane are quiet at once, since each can give the others work: a lane callback
 * calling the engine queues records for the drain, the drain hands the lane and the pool what it drained, and a pool
 * run queues records. Every unit of that work is counted in `active` from before it is handed on until it is done, so
 * a hop from one to another is never uncounted; quiet is no work counted and `activity` unmoved across two checks.
 */
static void settle(weivel_standard_wire_driver *driver) {
    int quiet_checks = 0;
    while (quiet_checks < 2) {
        uint64_t seen;
        int quiet;
        weivel_standard_lock_acquire(driver->activity_lock);
        while (driver->active != 0) {
            weivel_standard_lock_wait(driver->activity_lock);
        }
        seen = driver->activity;
        weivel_standard_lock_release(driver->activity_lock);
        weivel_standard_thread_sleep(1);
        weivel_standard_lock_acquire(driver->activity_lock);
        quiet = driver->active == 0 && driver->activity == seen;
        weivel_standard_lock_release(driver->activity_lock);
        quiet_checks = quiet ? quiet_checks + 1 : 0;
    }
}

static void stop_lane(weivel_standard_wire_driver *driver) {
    if (driver->lane_lock == NULL) {
        return;
    }
    weivel_standard_lock_acquire(driver->lane_lock);
    driver->lane_stopping = 1;
    weivel_standard_lock_wake_waiters(driver->lane_lock);
    weivel_standard_lock_release(driver->lane_lock);
    weivel_standard_thread_join(driver->lane);
}

void weivel_standard_wire_driver_destroy(weivel_standard_wire_driver *driver) {
    if (driver == NULL) {
        return;
    }
    weivel_standard_lock_acquire(driver->lock);
    driver->stopping = 1;
    weivel_standard_lock_release(driver->lock);
    stop_listeners(driver);
    stop_connections(driver);
    weivel_standard_thread_join(driver->timer);
    settle(driver);
    stop_pool(driver);
    weivel_standard_lock_acquire(driver->drain_lock);
    driver->drain_stopping = 1;
    weivel_standard_lock_wake_waiters(driver->drain_lock);
    weivel_standard_lock_release(driver->drain_lock);
    weivel_standard_thread_join(driver->drain);
    stop_lane(driver);
    free_connections(driver);
    free_stopped_connections(driver);
    if (driver->engine != NULL) {
        driver->api->destroy(driver->engine);
    }
    free_driver(driver);
}
