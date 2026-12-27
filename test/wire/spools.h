#ifndef WEIVEL_STANDARD_TEST_WIRE_SPOOLS_H
#define WEIVEL_STANDARD_TEST_WIRE_SPOOLS_H

/**
 * @file
 * A contract whose blocking operations take a handle in every place one can stand: alone, in a struct, in an array of
 * structs and beside a definition, so a release can come while each of them runs.
 */

#include <stddef.h>
#include <stdint.h>

#include "kinds.h"

/** A spool, opaque to everyone but its provider. */
typedef struct spool spool;

/** How far to wind a spool: no size, and it never grows. */
typedef struct spool_turn {
    spool *wound;
    uint64_t turns;
} spool_turn;

/**
 * Winds spools. First shape ends at `release_spool`.
 *
 * @revision 1
 */
typedef struct spools {
    uint32_t size;
    void *context;
    /**
     * Opens a spool which calls `heard` until it is released.
     *
     * @param opened the consumer's empty handle, freed by `release_spool`. Required.
     */
    weivel_status (*open)(void *context, const listener *heard, spool **opened);
    /** Winds `wound` once. @blocking until it is wound. */
    weivel_status (*wind)(void *context, spool *wound);
    /** Winds the spool of `turn`. @blocking until it is wound. */
    weivel_status (*wind_turn)(void *context, const spool_turn *turn);
    /** Winds the spool of each of `turns`. @blocking until they are wound. */
    weivel_status (*wind_turns)(void *context, const spool_turn *turns, size_t turn_count);
    /** Winds `wound`, telling `told`. @blocking until it is wound. @borrows it calls `told` during the call only. */
    weivel_status (*wind_telling)(void *context, spool *wound, const listener *told);
    void (*release_spool)(void *context, spool *opened);
} spools;

const weivel_standard_description *spools_description(void);

#endif
