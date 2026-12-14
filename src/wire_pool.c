#include "weivel/wire_pool.h"

#include "allocation.h"
#include "lock.h"
#include "sized.h"
#include "thread.h"

/**
 * @file
 * The pool: an idle thread takes each job at once, or a new one below the ceiling; a release past it waits in
 * `releases` for the release worker or the next thread that comes free.
 */

#define OPTIONS_FIRST_SHAPE (offsetof(weivel_standard_wire_pool_options, thread_ceiling) + sizeof(uint32_t))
#define OLDEST_POOL_VERSION 11u

typedef struct pool_worker {
    struct pool_worker *next;
    weivel_standard_thread *thread;
} pool_worker;

typedef struct job_queue {
    weivel_standard_wire_pool_job *head;
    weivel_standard_wire_pool_job *tail;
} job_queue;

struct weivel_standard_wire_pool {
    /** Guards everything below. */
    weivel_standard_lock *lock;
    job_queue jobs;
    job_queue releases;
    pool_worker *workers;
    weivel_standard_thread *release_worker;
    uint32_t worker_count;
    uint32_t idle;
    uint32_t ceiling;
    int stopping;
    /** Set by the stop that joins the threads, and `joined` once it did, so a second stop waits for the first. */
    int joining;
    int joined;
};

static void append(job_queue *queue, weivel_standard_wire_pool_job *job) {
    job->next = NULL;
    if (queue->tail == NULL) {
        queue->head = job;
    } else {
        queue->tail->next = job;
    }
    queue->tail = job;
}

static weivel_standard_wire_pool_job *take_first(job_queue *queue) {
    weivel_standard_wire_pool_job *job = queue->head;
    if (job != NULL) {
        queue->head = job->next;
        if (queue->head == NULL) {
            queue->tail = NULL;
        }
    }
    return job;
}

/** The next job of `queue`, waiting for one; NULL once the pool is stopping and `queue` is empty. */
static weivel_standard_wire_pool_job *await_job(weivel_standard_wire_pool *pool, job_queue *queue) {
    weivel_standard_wire_pool_job *job;
    weivel_standard_lock_acquire(pool->lock);
    while (queue->head == NULL && !pool->stopping) {
        weivel_standard_lock_wait(pool->lock);
    }
    job = take_first(queue);
    weivel_standard_lock_release(pool->lock);
    return job;
}

/** A thread done with its job takes the first release waiting past the ceiling, keeping its place, or goes idle. */
static void finish_job(weivel_standard_wire_pool *pool) {
    weivel_standard_wire_pool_job *release;
    weivel_standard_lock_acquire(pool->lock);
    release = take_first(&pool->releases);
    if (release != NULL) {
        append(&pool->jobs, release);
    } else {
        pool->idle++;
    }
    weivel_standard_lock_wake_waiters(pool->lock);
    weivel_standard_lock_release(pool->lock);
}

static void work(void *argument) {
    weivel_standard_wire_pool *pool = argument;
    weivel_standard_wire_pool_job *job;
    while ((job = await_job(pool, &pool->jobs)) != NULL) {
        job->run(job);
        finish_job(pool);
    }
}

/** Runs the releases past the ceiling, and nothing else, so no blocked job ever holds one back. */
static void work_releases(void *argument) {
    weivel_standard_wire_pool *pool = argument;
    weivel_standard_wire_pool_job *job;
    while ((job = await_job(pool, &pool->releases)) != NULL) {
        job->run(job);
    }
}

/** Takes a thread for a job: an idle one, or a new one below the ceiling; 0 when neither. The caller holds the lock. */
static int take_worker_locked(weivel_standard_wire_pool *pool) {
    pool_worker *worker;
    if (pool->idle > 0) {
        pool->idle--;
        return 1;
    }
    if (pool->worker_count >= pool->ceiling) {
        return 0;
    }
    worker = weivel_standard_memory_allocate_zeroed(1, sizeof *worker);
    if (worker == NULL) {
        return 0;
    }
    worker->thread = weivel_standard_thread_start(work, pool, WEIVEL_STANDARD_WIRE_POOL_STACK_BYTES);
    if (worker->thread == NULL) {
        weivel_standard_memory_release(worker);
        return 0;
    }
    worker->next = pool->workers;
    pool->workers = worker;
    pool->worker_count++;
    return 1;
}

static int pool_submit(weivel_standard_wire_pool *pool, weivel_standard_wire_pool_job *job, uint32_t flags) {
    int taken = 0;
    if (pool == NULL || job == NULL || job->run == NULL) {
        return 0;
    }
    weivel_standard_lock_acquire(pool->lock);
    if (!pool->stopping) {
        if (take_worker_locked(pool)) {
            append(&pool->jobs, job);
            taken = 1;
        } else if ((flags & WEIVEL_STANDARD_WIRE_POOL_RELEASE) != 0) {
            append(&pool->releases, job);
            taken = 1;
        }
    }
    if (taken) {
        weivel_standard_lock_wake_waiters(pool->lock);
    }
    weivel_standard_lock_release(pool->lock);
    return taken;
}

static void free_pool(weivel_standard_wire_pool *pool) {
    weivel_standard_lock_destroy(pool->lock);
    weivel_standard_memory_release(pool);
}

static weivel_standard_wire_engine_outcome pool_create(const weivel_standard_wire_pool_options *options,
                                                       weivel_standard_wire_pool **made) {
    weivel_standard_wire_pool_options read;
    weivel_standard_wire_pool *pool;
    if (options == NULL || made == NULL || options->size < OPTIONS_FIRST_SHAPE) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    weivel_standard_sized_read(&read, sizeof read, options);
    pool = weivel_standard_memory_allocate_zeroed(1, sizeof *pool);
    if (pool == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    pool->ceiling = read.thread_ceiling != 0 ? read.thread_ceiling : (sizeof(void *) >= 8 ? 1024u : 256u);
    pool->lock = weivel_standard_lock_create();
    if (pool->lock == NULL) {
        free_pool(pool);
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    pool->release_worker = weivel_standard_thread_start(work_releases, pool, WEIVEL_STANDARD_WIRE_POOL_STACK_BYTES);
    if (pool->release_worker == NULL) {
        free_pool(pool);
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    *made = pool;
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

static void join_workers(pool_worker *workers, weivel_standard_thread *release_worker) {
    while (workers != NULL) {
        pool_worker *worker = workers;
        workers = worker->next;
        weivel_standard_thread_join(worker->thread);
        weivel_standard_memory_release(worker);
    }
    weivel_standard_thread_join(release_worker);
}

/** The first stop takes the threads off the pool under its lock and joins them; any other waits until it did. */
static void pool_stop(weivel_standard_wire_pool *pool) {
    pool_worker *workers;
    weivel_standard_thread *release_worker;
    if (pool == NULL) {
        return;
    }
    weivel_standard_lock_acquire(pool->lock);
    pool->stopping = 1;
    weivel_standard_lock_wake_waiters(pool->lock);
    if (pool->joining) {
        while (!pool->joined) {
            weivel_standard_lock_wait(pool->lock);
        }
        weivel_standard_lock_release(pool->lock);
        return;
    }
    pool->joining = 1;
    workers = pool->workers;
    pool->workers = NULL;
    release_worker = pool->release_worker;
    pool->release_worker = NULL;
    weivel_standard_lock_release(pool->lock);
    join_workers(workers, release_worker);
    weivel_standard_lock_acquire(pool->lock);
    pool->joined = 1;
    weivel_standard_lock_wake_waiters(pool->lock);
    weivel_standard_lock_release(pool->lock);
}

static void pool_destroy(weivel_standard_wire_pool *pool) {
    if (pool == NULL) {
        return;
    }
    pool_stop(pool);
    free_pool(pool);
}

static const weivel_standard_wire_pool_functions FUNCTIONS = {
    (uint32_t)sizeof(weivel_standard_wire_pool_functions),
    pool_create,
    pool_submit,
    pool_stop,
    pool_destroy,
};

const weivel_standard_wire_pool_functions *weivel_standard_wire_pool_api(uint32_t version) {
    if (version < OLDEST_POOL_VERSION || version > WEIVEL_STANDARD_WIRE_ENGINE_VERSION) {
        return NULL;
    }
    return &FUNCTIONS;
}
