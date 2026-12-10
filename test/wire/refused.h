#ifndef WEIVEL_STANDARD_TEST_WIRE_REFUSED_H
#define WEIVEL_STANDARD_TEST_WIRE_REFUSED_H

/**
 * @file
 * Contracts each reaching one kind the wire refuses, described by weivel-describe into the shared test library
 * `weivel_standard_wire_probe` beside the probe.
 */

#include <stddef.h>
#include <stdint.h>

#include "export.h"
#include "weivel/description.h"
#include "weivel/services.h"

/** A definition a caller hands in. First shape ends at `hear`. */
typedef struct listener {
    uint32_t size;
    void *context;
    weivel_status (*hear)(void *context, uint64_t value);
} listener;

/** Takes a definition. First shape ends at `subscribe`. */
typedef struct takes_definition {
    uint32_t size;
    void *context;
    weivel_status (*subscribe)(void *context, uint64_t topic, const listener *heard);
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
} loan;

/** Answers a struct carrying a definition. First shape ends at `borrow`. */
typedef struct carries_definition {
    uint32_t size;
    void *context;
    weivel_status (*borrow)(void *context, uint64_t amount, loan *answer);
} carries_definition;

/** A struct carrying a definition known only when answered. First shape ends at `served_description`. */
typedef struct offered {
    uint32_t size;
    const void *served;
    const weivel_standard_description *served_description;
} offered;

/** Answers a struct carrying a described definition. First shape ends at `offer`. */
typedef struct carries_description {
    uint32_t size;
    void *context;
    weivel_status (*offer)(void *context, uint64_t amount, offered *answer);
} carries_description;

WIRE_PROBE_API const weivel_standard_description *wire_takes_definition_description(void);
WIRE_PROBE_API const weivel_standard_description *wire_answers_definition_description(void);
WIRE_PROBE_API const weivel_standard_description *wire_carries_definition_description(void);
WIRE_PROBE_API const weivel_standard_description *wire_carries_description_description(void);

#endif
