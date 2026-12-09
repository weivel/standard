#ifndef WEIVEL_STANDARD_VALUE_COPY_H
#define WEIVEL_STANDARD_VALUE_COPY_H

#include "weivel/core.h"
#include "weivel/value.h"

#include <stddef.h>

/** The most a copy may take: nodes counted from the root, each reached as often as the tree reaches it, and bytes. */
typedef struct weivel_standard_value_budget {
    size_t nodes;
    size_t bytes;
} weivel_standard_value_budget;

/**
 * Copies a value tree whole into one allocation, `*storage`, freed with weivel_standard_memory_release, so the copy
 * keeps nothing of the caller's. The tree must not change during the call: one that does is refused rather than
 * written past what was measured. OK; MALFORMED, with nothing allocated, for a tree it cannot walk (a kind value.h does
 * not publish, NONE below the root, a NULL text or key, a NULL array beside a count above zero, a number that is not
 * finite, a boolean other than 0 or 1, a node deeper below the root than WEIVEL_STANDARD_VALUE_DEPTH_LIMIT) or one past
 * the budget, which the walk stops at as soon as it is spent; OUT_OF_MEMORY.
 */
weivel_status weivel_standard_value_copy(const weivel_standard_value *source,
                                         const weivel_standard_value_budget *budget, weivel_standard_value *copy,
                                         void **storage);

#endif
