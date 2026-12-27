#ifndef WEIVEL_STANDARD_TEST_WIRE_ENGINE_PAIR_H
#define WEIVEL_STANDARD_TEST_WIRE_ENGINE_PAIR_H

/**
 * @file
 * Two wire engines in one process over an in-memory pair of connections: each side's writes land in a pipe a pump
 * thread feeds to the other side, each side has a pool that starts a thread per call, and a drain thread acts on its
 * records as a C host would (a mirror reported active, a withdrawn one forgotten, an ended connection's pipe closed).
 */

#include <stddef.h>
#include <stdint.h>

#include "test_threads.h"

#include "lock.h"
#include "weivel/wire_engine.h"

typedef struct pair_pipe {
    weivel_standard_lock *lock;
    uint8_t *bytes;
    size_t length;
    size_t capacity;
    int closed;
    /** Called with the bytes before they are written, holding no lock; NULL for none. */
    void (*on_write)(void *context, const uint8_t *bytes, size_t length);
    void *on_write_context;
} pair_pipe;

#define PAIR_MOST_THREADS 512
#define PAIR_MOST_MIRRORS 16

typedef struct pair_side {
    const weivel_standard_wire_engine_functions *api;
    weivel_standard_wire_engine *engine;
    uint64_t connection;
    uint64_t export_id;
    pair_pipe *outgoing;
    pair_pipe *incoming;
    started_thread pump;
    started_thread drain;
    weivel_standard_lock *lock;
    int woken;
    int stopping;
    int pump_started;
    /** What the drain saw, guarded by `lock`. */
    uint32_t record_counts[32];
    /** The same, counted once `on_record` returned, which pair_await_records waits on. */
    uint32_t acted_counts[32];
    /** Every entry the MIRROR records named, the reference stand_in takes, with its capability and its mirror. */
    uint64_t mirrors[PAIR_MOST_MIRRORS];
    char mirror_capabilities[PAIR_MOST_MIRRORS][64];
    uint64_t mirror_groups[PAIR_MOST_MIRRORS];
    size_t mirror_count;
    size_t mirror_group_count;
    size_t first_of_last_mirror;
    /** What the drain reports of each MIRROR record; 0 for ACTIVE. */
    uint32_t mirror_outcome;
    /** The stand-in of each entry, asked for before a MIRROR record is reported refused. */
    const void *stand_ins[PAIR_MOST_MIRRORS];
    /** The providers the last LISTED record counted. */
    uint32_t listed_providers;
    uint64_t withdrawn[PAIR_MOST_MIRRORS];
    size_t withdrawn_count;
    uint64_t idle_provider;
    uint32_t ended_why;
    char ended_detail[256];
    char last_log[256];
    int forgets;
    /** The pool: threads started per call, joined at the end; a ceiling of 0 means none. */
    started_thread threads[PAIR_MOST_THREADS];
    size_t thread_count;
    size_t ceiling;
    /** 1 to take each run and never make it, as a pool stopped with work left does; how many it took so. */
    int drops_runs;
    uint32_t dropped_runs;
    /** 1 once `pair_free` destroys the engine, and how often it called `wake` or `submit` from then on. */
    int destroying;
    uint32_t calls_while_destroying;
    /** Called on the drain thread for every record after the side acted on it, holding no lock; NULL for none. */
    void (*on_record)(struct pair_side *side, const uint8_t *record);
    void *user;
} pair_side;

typedef struct pair {
    pair_side exporter;
    pair_side importer;
    pair_pipe to_importer;
    pair_pipe to_exporter;
} pair;

/** Makes both engines; `bounds` NULL for C's defaults. Answers 1, or 0 when they could not be made. */
int pair_make(pair *made, const weivel_standard_wire_engine_bounds *bounds);

/** As pair_make, each side with bounds of its own. */
int pair_make_bounded(pair *made, const weivel_standard_wire_engine_bounds *exporter_bounds,
                      const weivel_standard_wire_engine_bounds *importer_bounds);

/** The mirror the importer stood for `capability`, or 0. */
uint64_t pair_mirror_named(pair_side *side, const char *capability);

/** Opens the connection: the exporter accepts serving `export_id`, the importer connects. */
int pair_open(pair *made, const uint8_t *exporter_secret, const uint8_t *importer_secret);

/** Waits up to ten seconds until `side` acted on `count` records of `kind`, its `on_record` included; 1 once it did. */
int pair_await_records(pair_side *side, uint32_t kind, uint32_t count);

uint32_t pair_records(pair_side *side, uint32_t kind);
/** Waits up to ten seconds until the side's pool dropped `count` runs. */
int pair_await_dropped(pair_side *side, uint32_t count);
/** Waits up to ten seconds until the side holds back the release of `count` handles its calls still use. */
int pair_await_held_back(pair_side *side, size_t count);

/** Closes both pipes, so each side's transport reads as closed, and returns at once. */
void pair_cut(pair *made);

/** Ends both connections and waits until both sides recorded their end. */
void pair_end(pair *made);

/** Ends both connections, stops every thread and destroys both engines. */
void pair_free(pair *made);

/** 32 bytes of a session's secret, the same for every test. */
extern const uint8_t PAIR_SECRET[32];

#endif
