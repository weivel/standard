#ifndef WEIVEL_STANDARD_TEST_WIRE_ENGINE_COUPLE_H
#define WEIVEL_STANDARD_TEST_WIRE_ENGINE_COUPLE_H

/**
 * @file
 * Two engines joined on one thread, the exporter serving a probe: each write is fed to the other side at once, and
 * what the exporter hands its pool runs before the write returns, so every step of a call falls in one known order.
 */

#include <stddef.h>
#include <stdint.h>

#include "probe.h"

#include "weivel/wire_engine.h"

#define COUPLE_HANDSHAKE_BYTES 65536u
#define COUPLE_MOST_RUNS 16u
#define COUPLE_MOST_ANSWERS 16u
#define COUPLE_NEVER_ANSWERED UINT32_MAX

typedef struct side {
    const weivel_standard_wire_engine_functions *api;
    weivel_standard_wire_engine *engine;
    uint64_t connection;
    struct side *other;
    /** What the side wrote before both connections were open; once `linked`, a write is fed at once. */
    uint8_t held[COUPLE_HANDSHAKE_BYTES];
    size_t held_length;
    int linked;
    /** The bytes the side's transport still takes before it would block; SIZE_MAX for all. */
    size_t room;
    /** 1 when what the side writes from now on never arrives. */
    int loses;
    /** 1 when the transport breaks inside the next write, whatever it took of it. */
    int breaks;
    uint64_t runs[COUPLE_MOST_RUNS];
    size_t run_count;
    uint64_t mirror;
    /** The calls the ANSWERED records drained name, with their statuses. */
    uint64_t answered_calls[COUPLE_MOST_ANSWERS];
    uint32_t answered_statuses[COUPLE_MOST_ANSWERS];
    size_t answered_count;
} side;

typedef struct couple {
    side exporter;
    side importer;
    /** What the exporter serves; a test may put an operation of its own in place of one here. */
    probe provider;
    uint32_t provider_calls;
    /** 1 when the armed failure fell before the test disarmed it to drain. */
    int failed;
} couple;

/** Joins both engines, the importer's mirror of the probe active; `bounds` NULL for C's defaults. */
couple *couple_make(const weivel_standard_wire_engine_bounds *exporter_bounds,
                    const weivel_standard_wire_engine_bounds *importer_bounds);

/** Acts on every record `own` has queued. */
void couple_drain(side *own);

/** The stand-in a C caller on the importer's side calls the probe through; NULL without memory for it. */
const probe *couple_stand_in(couple *made);

/** Makes a binding's call of `scalars`, answering its id in `*call`. */
weivel_standard_wire_engine_outcome couple_call_scalars(couple *made, uint64_t *call);

/** Drains the importer and answers the status `call` was answered with, or COUPLE_NEVER_ANSWERED. */
uint32_t couple_status_of(couple *made, uint64_t call);

/** Ends both connections and frees both engines. */
void couple_free(couple *made);

#endif
