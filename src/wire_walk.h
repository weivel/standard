#ifndef WEIVEL_STANDARD_WIRE_WALK_H
#define WEIVEL_STANDARD_WIRE_WALK_H

#include "report.h"
#include "wire_contract.h"

#include "weivel/value.h"
#include "weivel/wire.h"

#include <stddef.h>

#define WIRE_HANDLES_FIRST_SHAPE (offsetof(weivel_standard_wire_handles, find) + sizeof(void (*)(void)))
#define WIRE_TREE_FIRST_SHAPE (offsetof(weivel_standard_value_tree, storage) + sizeof(void *))
#define WIRE_BUFFER_FIRST_SHAPE (offsetof(weivel_standard_wire_buffer, capacity) + sizeof(size_t))

/** The first thing an encode or a decode could not do: where, why, and whether memory ran out. */
typedef struct wire_failure {
    int failed;
    int out_of_memory;
    char *path;
    const char *reason;
} wire_failure;

/** Records the first failure, at `path`, and answers 0 so a walk can return it. */
int weivel_standard_wire_fail(wire_failure *failure, const weivel_standard_field_path *path, const char *reason);

/** Records the first failure at a path already made into text, as a refusal names it, and answers 0. */
int weivel_standard_wire_fail_at(wire_failure *failure, const char *path, const char *reason);

/** Records that memory ran out, and answers 0. */
int weivel_standard_wire_fail_memory(wire_failure *failure);

/** Fills the refusal from the failure and frees what it held; MALFORMED, or OUT_OF_MEMORY. */
weivel_status weivel_standard_wire_report(wire_failure *failure, weivel_standard_refusal *refusal);

/**
 * 1 when two of a record's entries hold the same key; sorts a copy of their order, so a record of n entries costs
 * n log n rather than the n squared a pairwise check would let a hostile record cost. Sets `*out_of_memory` and
 * answers 0 when the copy cannot be made.
 */
int weivel_standard_wire_keys_repeat(const weivel_standard_entry *entries, size_t count, int *out_of_memory);

/** The handles' function at `offset`, NULL when the caller's handles end before it or hold none there. */
const void *weivel_standard_wire_handles_function(const weivel_standard_wire_handles *handles, size_t offset);

/** 1 when `length` bytes are well-formed UTF-8 holding no NUL, as every text crossing the wire must be. */
int weivel_standard_wire_text_is_clean(const char *text, size_t length);

/** The checks an encode and a decode share before they touch anything: OK, or MALFORMED with the refusal filled. */
weivel_status weivel_standard_wire_check_call(const weivel_standard_wire_contract *contract, size_t operation,
                                              weivel_standard_wire_part part, void *const *arguments,
                                              weivel_standard_refusal *refusal);

#endif
