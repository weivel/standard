#include "test_threads.h"

#include "case_deadline.h"
#include "check.h"
#include "lock.h"
#include "thread.h"
#include "weivel/wire_pool.h"

#include <stdlib.h>
#include <string.h>

/**
 * @file
 * The pool alone, as a TypeScript host's `invoke` uses it: jobs of the host's own, each with a thread at once up to the
 * ceiling, releases never refused, and a stop that runs every job it took.
 */

#define CASE_DEADLINE 30000u
#define RUN_CASE(body) run_case(#body, body, CASE_DEADLINE)
#define WATCH_MILLISECONDS 10000u
#define MOST_JOBS 16u

/** What the jobs of one case share: how many entered and returned, and whether a held job may return. */
typedef struct shared {
    weivel_standard_lock *lock;
    uint32_t entered;
    uint32_t returned;
    int open;
} shared;

typedef struct counted_job {
    weivel_standard_wire_pool_job pooled;
    shared *seen;
    int held;
    /** Set: the job hands this one to the pool from its own thread before it returns. */
    struct counted_job *nested;
    const weivel_standard_wire_pool_functions *pooling;
    weivel_standard_wire_pool *pool;
    int nested_taken;
} counted_job;

static const weivel_standard_wire_pool_functions *pooling(void) {
    return weivel_standard_wire_pool_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
}

static uint32_t read_count(shared *seen, const uint32_t *count) {
    uint32_t value;
    weivel_standard_lock_acquire(seen->lock);
    value = *count;
    weivel_standard_lock_release(seen->lock);
    return value;
}

static int await_count(shared *seen, const uint32_t *count, uint32_t wanted) {
    unsigned long long began = milliseconds_now();
    while (read_count(seen, count) < wanted && milliseconds_now() - began < WATCH_MILLISECONDS) {
        sleep_milliseconds(1);
    }
    return read_count(seen, count) >= wanted;
}

static void open_held(shared *seen) {
    weivel_standard_lock_acquire(seen->lock);
    seen->open = 1;
    weivel_standard_lock_release(seen->lock);
}

/** Counts itself in, waits while held and not yet opened, hands on its nested job, and counts itself out. */
static void run_counted(weivel_standard_wire_pool_job *pooled) {
    counted_job *job = (counted_job *)pooled;
    shared *seen = job->seen;
    weivel_standard_lock_acquire(seen->lock);
    seen->entered++;
    while (job->held && !seen->open) {
        weivel_standard_lock_release(seen->lock);
        sleep_milliseconds(1);
        weivel_standard_lock_acquire(seen->lock);
    }
    weivel_standard_lock_release(seen->lock);
    if (job->nested != NULL) {
        job->nested_taken = job->pooling->submit(job->pool, &job->nested->pooled, 0);
    }
    weivel_standard_lock_acquire(seen->lock);
    seen->returned++;
    weivel_standard_lock_release(seen->lock);
}

static void make_shared(shared *seen) {
    memset(seen, 0, sizeof *seen);
    seen->lock = weivel_standard_lock_create();
    CHECK(seen->lock != NULL);
}

static void make_jobs(counted_job *jobs, size_t count, shared *seen, int held) {
    size_t at;
    memset(jobs, 0, count * sizeof *jobs);
    for (at = 0; at < count; at++) {
        jobs[at].pooled.run = run_counted;
        jobs[at].seen = seen;
        jobs[at].held = held;
    }
}

static weivel_standard_wire_pool *make_pool(uint32_t ceiling) {
    weivel_standard_wire_pool_options options;
    weivel_standard_wire_pool *pool = NULL;
    memset(&options, 0, sizeof options);
    options.size = (uint32_t)sizeof options;
    options.thread_ceiling = ceiling;
    CHECK(pooling()->create(&options, &pool) == WEIVEL_STANDARD_WIRE_ENGINE_DONE && pool != NULL);
    return pool;
}

static void check_the_table_refuses_what_it_cannot_serve(void) {
    weivel_standard_wire_pool_options options;
    weivel_standard_wire_pool *pool = NULL;
    weivel_standard_wire_pool_job bare;
    CHECK(weivel_standard_wire_pool_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION + 1) == NULL);
    CHECK(weivel_standard_wire_pool_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION - 1) == NULL);
    CHECK(pooling() != NULL && pooling()->size == sizeof(weivel_standard_wire_pool_functions));
    memset(&options, 0, sizeof options);
    CHECK(pooling()->create(&options, &pool) == WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED && pool == NULL);
    CHECK(pooling()->create(NULL, &pool) == WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED);
    pool = make_pool(1);
    memset(&bare, 0, sizeof bare);
    CHECK(pooling()->submit(pool, NULL, 0) == 0);
    CHECK(pooling()->submit(pool, &bare, 0) == 0);
    CHECK(pooling()->submit(NULL, &bare, 0) == 0);
    pooling()->stop(NULL);
    pooling()->destroy(NULL);
    pooling()->destroy(pool);
}

/** Every job up to the ceiling runs at once: each holds until all entered, which they would not behind each other. */
static void check_every_job_gets_a_thread_at_once(void) {
    weivel_standard_wire_pool *pool = make_pool(MOST_JOBS);
    counted_job jobs[MOST_JOBS];
    shared seen;
    uint32_t at;
    make_shared(&seen);
    make_jobs(jobs, MOST_JOBS, &seen, 1);
    for (at = 0; at < MOST_JOBS; at++) {
        CHECK(pooling()->submit(pool, &jobs[at].pooled, 0) == 1);
    }
    CHECK(await_count(&seen, &seen.entered, MOST_JOBS));
    open_held(&seen);
    CHECK(await_count(&seen, &seen.returned, MOST_JOBS));
    pooling()->destroy(pool);
    weivel_standard_lock_destroy(seen.lock);
}

/** Submits `job` once a thread came free: a job's count of itself out comes just before its thread goes idle. */
static int submit_once_free(weivel_standard_wire_pool *pool, counted_job *job) {
    unsigned long long began = milliseconds_now();
    while (!pooling()->submit(pool, &job->pooled, 0)) {
        if (milliseconds_now() - began >= WATCH_MILLISECONDS) {
            return 0;
        }
        sleep_milliseconds(1);
    }
    return 1;
}

/** Past the ceiling a job is refused and stays the caller's; a thread that came free takes the next one. */
static void check_a_job_past_the_ceiling_is_refused_and_a_free_thread_is_reused(void) {
    weivel_standard_wire_pool *pool = make_pool(2);
    counted_job jobs[4];
    shared seen;
    make_shared(&seen);
    make_jobs(jobs, 4, &seen, 1);
    CHECK(pooling()->submit(pool, &jobs[0].pooled, 0) == 1);
    CHECK(pooling()->submit(pool, &jobs[1].pooled, 0) == 1);
    CHECK(await_count(&seen, &seen.entered, 2));
    CHECK(pooling()->submit(pool, &jobs[2].pooled, 0) == 0);
    open_held(&seen);
    CHECK(await_count(&seen, &seen.returned, 2));
    CHECK(submit_once_free(pool, &jobs[2]));
    CHECK(submit_once_free(pool, &jobs[3]));
    CHECK(await_count(&seen, &seen.returned, 4));
    pooling()->destroy(pool);
    weivel_standard_lock_destroy(seen.lock);
}

/** With every thread held, a release past the ceiling is still taken and runs on the release worker. */
static void check_a_release_past_the_ceiling_runs_while_every_thread_is_held(void) {
    weivel_standard_wire_pool *pool = make_pool(1);
    counted_job held[1];
    counted_job released[3];
    shared seen;
    shared released_seen;
    uint32_t at;
    make_shared(&seen);
    make_shared(&released_seen);
    make_jobs(held, 1, &seen, 1);
    make_jobs(released, 3, &released_seen, 0);
    CHECK(pooling()->submit(pool, &held[0].pooled, 0) == 1);
    CHECK(await_count(&seen, &seen.entered, 1));
    for (at = 0; at < 3; at++) {
        CHECK(pooling()->submit(pool, &released[at].pooled, WEIVEL_STANDARD_WIRE_POOL_RELEASE) == 1);
    }
    CHECK(await_count(&released_seen, &released_seen.returned, 3));
    CHECK(read_count(&seen, &seen.returned) == 0);
    open_held(&seen);
    CHECK(await_count(&seen, &seen.returned, 1));
    pooling()->destroy(pool);
    weivel_standard_lock_destroy(seen.lock);
    weivel_standard_lock_destroy(released_seen.lock);
}

/** A job may hand the pool another from its own thread. */
static void check_a_job_may_hand_the_pool_another(void) {
    weivel_standard_wire_pool *pool = make_pool(2);
    counted_job jobs[2];
    shared seen;
    make_shared(&seen);
    make_jobs(jobs, 2, &seen, 0);
    jobs[0].nested = &jobs[1];
    jobs[0].pooling = pooling();
    jobs[0].pool = pool;
    jobs[1].pooled.run = run_counted;
    CHECK(pooling()->submit(pool, &jobs[0].pooled, 0) == 1);
    CHECK(await_count(&seen, &seen.returned, 2));
    CHECK(jobs[0].nested_taken == 1);
    pooling()->destroy(pool);
    weivel_standard_lock_destroy(seen.lock);
}

typedef struct opener {
    shared *seen;
} opener;

static void open_later(void *argument) {
    opener *opening = argument;
    sleep_milliseconds(100);
    open_held(opening->seen);
}

/**
 * A stop waits for the held job and runs every release it took, past the ceiling included, before it returns, and the
 * stopped pool refuses what comes after, a release included.
 */
static void check_a_stop_runs_every_job_it_took_and_refuses_the_rest(void) {
    weivel_standard_wire_pool *pool = make_pool(1);
    counted_job jobs[MOST_JOBS];
    shared seen;
    opener opening;
    weivel_standard_thread *thread;
    uint32_t at;
    make_shared(&seen);
    make_jobs(jobs, MOST_JOBS, &seen, 1);
    for (at = 0; at < MOST_JOBS - 1; at++) {
        CHECK(pooling()->submit(pool, &jobs[at].pooled, at == 0 ? 0 : WEIVEL_STANDARD_WIRE_POOL_RELEASE) == 1);
    }
    CHECK(await_count(&seen, &seen.entered, 2));
    opening.seen = &seen;
    thread = weivel_standard_thread_start(open_later, &opening, 0);
    CHECK(thread != NULL);
    pooling()->stop(pool);
    CHECK(read_count(&seen, &seen.returned) == MOST_JOBS - 1);
    CHECK(pooling()->submit(pool, &jobs[MOST_JOBS - 1].pooled, WEIVEL_STANDARD_WIRE_POOL_RELEASE) == 0);
    pooling()->stop(pool);
    weivel_standard_thread_join(thread);
    pooling()->destroy(pool);
    weivel_standard_lock_destroy(seen.lock);
}

/** A second release, the release worker held by the first, runs on the next thread that comes free. */
static void check_a_release_takes_the_next_free_thread(void) {
    weivel_standard_wire_pool *pool = make_pool(1);
    counted_job held[1];
    counted_job first[1];
    counted_job second[1];
    shared held_seen;
    shared first_seen;
    shared second_seen;
    make_shared(&held_seen);
    make_shared(&first_seen);
    make_shared(&second_seen);
    make_jobs(held, 1, &held_seen, 1);
    make_jobs(first, 1, &first_seen, 1);
    make_jobs(second, 1, &second_seen, 0);
    CHECK(pooling()->submit(pool, &held[0].pooled, 0) == 1);
    CHECK(await_count(&held_seen, &held_seen.entered, 1));
    CHECK(pooling()->submit(pool, &first[0].pooled, WEIVEL_STANDARD_WIRE_POOL_RELEASE) == 1);
    CHECK(await_count(&first_seen, &first_seen.entered, 1));
    CHECK(pooling()->submit(pool, &second[0].pooled, WEIVEL_STANDARD_WIRE_POOL_RELEASE) == 1);
    sleep_milliseconds(50);
    CHECK(read_count(&second_seen, &second_seen.entered) == 0);
    open_held(&held_seen);
    CHECK(await_count(&second_seen, &second_seen.returned, 1));
    CHECK(read_count(&first_seen, &first_seen.returned) == 0);
    open_held(&first_seen);
    pooling()->destroy(pool);
    weivel_standard_lock_destroy(held_seen.lock);
    weivel_standard_lock_destroy(first_seen.lock);
    weivel_standard_lock_destroy(second_seen.lock);
}

#define DEFAULT_CEILING_64 1024u
#define DEFAULT_CEILING_32 256u

/** A ceiling of 0 is 1024 threads in a 64-bit process and 256 in a 32-bit one: that many held jobs, and no more. */
static void check_the_default_ceiling_follows_the_pointer_size(void) {
    uint32_t ceiling = sizeof(void *) >= 8 ? DEFAULT_CEILING_64 : DEFAULT_CEILING_32;
    weivel_standard_wire_pool *pool = make_pool(0);
    counted_job *jobs = calloc(ceiling + 1, sizeof *jobs);
    shared seen;
    uint32_t taken = 0;
    uint32_t at;
    CHECK(jobs != NULL);
    make_shared(&seen);
    make_jobs(jobs, ceiling + 1, &seen, 1);
    for (at = 0; at < ceiling; at++) {
        taken += (uint32_t)pooling()->submit(pool, &jobs[at].pooled, 0);
    }
    CHECK(taken == ceiling);
    CHECK(await_count(&seen, &seen.entered, ceiling));
    CHECK(pooling()->submit(pool, &jobs[ceiling].pooled, 0) == 0);
    open_held(&seen);
    pooling()->destroy(pool);
    CHECK(read_count(&seen, &seen.returned) == ceiling);
    weivel_standard_lock_destroy(seen.lock);
    free(jobs);
}

typedef struct stopping {
    weivel_standard_wire_pool *pool;
    shared *seen;
    uint32_t returned_at_stop;
} stopping;

static void stop_and_look(void *argument) {
    stopping *stop = argument;
    pooling()->stop(stop->pool);
    stop->returned_at_stop = read_count(stop->seen, &stop->seen->returned);
}

/** Two stops at once each return only once the pool's threads were joined, its held job run to its end. */
static void check_two_stops_at_once_each_wait_for_the_pool(void) {
    weivel_standard_wire_pool *pool = make_pool(2);
    counted_job jobs[2];
    shared seen;
    stopping stops[2];
    weivel_standard_thread *threads[2];
    opener opening;
    weivel_standard_thread *thread;
    int at;
    make_shared(&seen);
    make_jobs(jobs, 2, &seen, 1);
    CHECK(pooling()->submit(pool, &jobs[0].pooled, 0) == 1);
    CHECK(pooling()->submit(pool, &jobs[1].pooled, WEIVEL_STANDARD_WIRE_POOL_RELEASE) == 1);
    CHECK(await_count(&seen, &seen.entered, 2));
    for (at = 0; at < 2; at++) {
        stops[at].pool = pool;
        stops[at].seen = &seen;
        stops[at].returned_at_stop = 0;
        threads[at] = weivel_standard_thread_start(stop_and_look, &stops[at], 0);
        CHECK(threads[at] != NULL);
    }
    opening.seen = &seen;
    thread = weivel_standard_thread_start(open_later, &opening, 0);
    CHECK(thread != NULL);
    for (at = 0; at < 2; at++) {
        weivel_standard_thread_join(threads[at]);
        CHECK(stops[at].returned_at_stop == 2);
    }
    weivel_standard_thread_join(thread);
    pooling()->destroy(pool);
    weivel_standard_lock_destroy(seen.lock);
}

int main(void) {
    RUN_CASE(check_the_table_refuses_what_it_cannot_serve);
    RUN_CASE(check_every_job_gets_a_thread_at_once);
    RUN_CASE(check_a_job_past_the_ceiling_is_refused_and_a_free_thread_is_reused);
    RUN_CASE(check_a_release_past_the_ceiling_runs_while_every_thread_is_held);
    RUN_CASE(check_a_job_may_hand_the_pool_another);
    RUN_CASE(check_a_stop_runs_every_job_it_took_and_refuses_the_rest);
    RUN_CASE(check_a_release_takes_the_next_free_thread);
    RUN_CASE(check_the_default_ceiling_follows_the_pointer_size);
    RUN_CASE(check_two_stops_at_once_each_wait_for_the_pool);
    return check_summary("wire_pool_test");
}
