#ifndef WEIVEL_STANDARD_WIRE_CANONICAL_H
#define WEIVEL_STANDARD_WIRE_CANONICAL_H

#include "weivel/description.h"

#include <stddef.h>
#include <stdint.h>

/** Where a description's canonical form goes: the bytes of a part, or a hash. */
typedef struct wire_canonical_sink {
    void *context;
    /** Takes the next bytes; 0 stops the walk. */
    int (*put)(void *context, const void *bytes, size_t length);
} wire_canonical_sink;

/** Why an emit stopped short of the end. */
typedef enum wire_canonical_fault {
    WIRE_CANONICAL_DONE = 0,
    /** The sink refused. */
    WIRE_CANONICAL_SINK = 1,
    /** A name holds NUL or ill-formed UTF-8, which no reader takes. */
    WIRE_CANONICAL_UNCLEAN = 2,
    /** A name is longer than a `u32` counts. */
    WIRE_CANONICAL_TOO_LONG = 3
} wire_canonical_fault;

/**
 * Writes the canonical form of a description the check passed: everything but offsets, sizes, first shapes and
 * `answered_by`, `blocking` and `cancels` only `for_serving`, nested descriptions in order: both decide what the
 * serving side does, never what the bytes mean, so a fingerprint leaves them out. Each description is read within its
 * own `size`.
 */
wire_canonical_fault weivel_standard_wire_canonical_emit(const weivel_standard_description *description,
                                                         int for_serving, const wire_canonical_sink *sink);

/** The nodes a description counts as it crosses: one per type, member, enum, entry, operation, parameter, name of
 * `blocking` or `borrowing`, cancel, copy, and nested description, its nested ones included. */
size_t weivel_standard_wire_canonical_nodes(const weivel_standard_description *description);

/** How many structs a description holds, its nested ones counted apart; the most of any one of them. */
size_t weivel_standard_wire_canonical_most_types(const weivel_standard_description *description);

#endif
