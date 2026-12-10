#ifndef WEIVEL_STANDARD_TEST_WIRE_KINDS_H
#define WEIVEL_STANDARD_TEST_WIRE_KINDS_H

/**
 * @file
 * Contracts carrying the kinds that cross as more than bytes: a definition handed in and answered, an answer holding
 * one, and a definition described beside it, described by weivel-describe into the shared test library
 * `weivel_standard_wire_probe` beside the probe.
 */

#include <stddef.h>
#include <stdint.h>

#include "export.h"
#include "weivel/description.h"
#include "weivel/services.h"

/** A definition a caller hands in, whose `wake` a caller may leave out. First shape ends at `hear`. */
typedef struct listener {
    uint32_t size;
    void *context;
    weivel_status (*hear)(void *context, uint64_t value);
    weivel_status (*wake)(void *context);
} listener;

/** Takes a definition. First shape ends at `visit`. */
typedef struct takes_definition {
    uint32_t size;
    void *context;
    weivel_status (*subscribe)(void *context, uint64_t topic, const listener *heard);
    /** Calls `visitor` once for each value. @borrows it calls the visitor during the call only. */
    weivel_status (*visit)(void *context, uint64_t values, const listener *visitor);
} takes_definition;

/** Answers a definition. First shape ends at `lend`. */
typedef struct answers_definition {
    uint32_t size;
    void *context;
    weivel_status (*lend)(void *context, const listener **lent);
} answers_definition;

/** A struct carrying a definition. First shape ends at `lent`. */
typedef struct loan {
    uint32_t size;
    const listener *lent;
    uint64_t amount;
} loan;

/** Answers a struct carrying a definition, which its release frees. First shape ends at `release_loan`. */
typedef struct carries_definition {
    uint32_t size;
    void *context;
    weivel_status (*borrow)(void *context, uint64_t amount, loan *answer);
    void (*release_loan)(void *context, loan *answer);
} carries_definition;

/** A struct carrying a definition known only when answered, its description after it. First shape ends at
 * `served_description`. */
typedef struct offered {
    uint32_t size;
    const void *served;
    const weivel_standard_description *served_description;
} offered;

/** The same, its description before it. First shape ends at `served`. */
typedef struct offered_first {
    uint32_t size;
    const weivel_standard_description *served_description;
    const void *served;
} offered_first;

/** Answers a struct carrying a described definition. First shape ends at `release_offered_first`. */
typedef struct carries_description {
    uint32_t size;
    void *context;
    weivel_status (*offer)(void *context, uint64_t amount, offered *answer);
    weivel_status (*offer_first)(void *context, uint64_t amount, offered_first *answer);
    void (*release_offered)(void *context, offered *answer);
    void (*release_offered_first)(void *context, offered_first *answer);
} carries_description;

WIRE_PROBE_API const weivel_standard_description *wire_takes_definition_description(void);
WIRE_PROBE_API const weivel_standard_description *wire_answers_definition_description(void);
WIRE_PROBE_API const weivel_standard_description *wire_carries_definition_description(void);
WIRE_PROBE_API const weivel_standard_description *wire_carries_description_description(void);

#endif
