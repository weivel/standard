#ifndef WEIVEL_STANDARD_WIRE_POOL_H
#define WEIVEL_STANDARD_WIRE_POOL_H

/**
 * @file
 * The standard's pool (spec 10.6): every job handed to it gets a thread at once, an idle one or a new one, up to a
 * ceiling, so no job waits behind another; past the ceiling a job is refused, but for a release, which is never
 * refused and waits for the pool's release worker, one thread beyond the ceiling that runs only releases, or for the
 * next thread that comes free, so a release never waits behind jobs blocked on something only a release frees.
 *
 * It knows nothing of the engine: a job is a `weivel_standard_wire_pool_job` inside a structure of the host's, which
 * the pool links while it is queued and hands back to its `run`. The engine's `submit` is a few lines over it, a job
 * per run that calls the engine's `run`, flagged a release when the engine flags one; the standard's driver
 * (`weivel/wire_driver.h`) is built so, and a TypeScript host's `invoke` of a `@blocking` C operation runs on it rather
 * than on libuv's thread pool (spec 10.6, 10.7).
 *
 * Threads. `submit` may come from any thread, a pool thread's job included; `stop` and `destroy` from none of the
 * pool's.
 */

#include <stddef.h>
#include <stdint.h>

#include "weivel/standard.h"
#include "weivel/standard_api.h"
#include "weivel/wire_engine.h"

typedef struct weivel_standard_wire_pool weivel_standard_wire_pool;

/**
 * One job, inside a structure of the host's that owns it. The pool uses `next` while the job is queued and calls `run`
 * with the job once on a pool thread, every job it took being run, a stop's included; the job is the host's again once
 * `run` was called, and `run` may free it.
 */
typedef struct weivel_standard_wire_pool_job {
    void (*run)(struct weivel_standard_wire_pool_job *job);
    struct weivel_standard_wire_pool_job *next;
} weivel_standard_wire_pool_job;

/** `submit`'s flag for a release: never refused, past the ceiling it waits for the release worker or a free thread. */
#define WEIVEL_STANDARD_WIRE_POOL_RELEASE 1u

/** A pool thread's stack: four times what the deepest part needs (spec 10.6). */
#define WEIVEL_STANDARD_WIRE_POOL_STACK_BYTES (1024u * 1024u)

/** What create takes. First shape ends at `thread_ceiling`. */
typedef struct weivel_standard_wire_pool_options {
    uint32_t size;
    /** Threads for jobs; 0 for 1024 in a 64-bit process and 256 in a 32-bit one. The release worker is one more. */
    uint32_t thread_ceiling;
} weivel_standard_wire_pool_options;

/** The pool's calls, for a binding that reaches the standard through its function tables (spec 10.6, S8). */
typedef struct weivel_standard_wire_pool_functions {
    uint32_t size;
    /**
     * Makes a pool and its release worker.
     *
     * @return DONE; MALFORMED for NULL or a size below the first shape; OUT_OF_MEMORY when no lock or thread could be
     * made.
     */
    weivel_standard_wire_engine_outcome (*create)(const weivel_standard_wire_pool_options *options,
                                                  weivel_standard_wire_pool **pool);
    /**
     * Hands `job` to a thread at once: an idle one, or a new one below the ceiling. With
     * WEIVEL_STANDARD_WIRE_POOL_RELEASE in `flags` it is never refused while the pool runs: past the ceiling, or with
     * no thread to be had, it waits for the release worker or the next thread that comes free.
     *
     * @return 1 when the job is the pool's until its `run` is called; 0 when it is still the caller's: past the
     * ceiling, no memory or thread for a new one, a NULL pool or job, a job with no `run`, or the pool stopping.
     */
    int (*submit)(weivel_standard_wire_pool *pool, weivel_standard_wire_pool_job *job, uint32_t flags);
    /**
     * Refuses every later `submit`, runs every job already taken, and joins every thread of the pool; the pool stays,
     * refusing, until destroy. A no-op for NULL and once stopped.
     */
    void (*stop)(weivel_standard_wire_pool *pool);
    /** Stops the pool if it was not, and frees it. A no-op for NULL. */
    void (*destroy)(weivel_standard_wire_pool *pool);
} weivel_standard_wire_pool_functions;

/** The pool's calls for a binding built against engine `version`: NULL above the library's version or below 10. */
WEIVEL_STANDARD_API const weivel_standard_wire_pool_functions *weivel_standard_wire_pool_api(uint32_t version);

#endif
