#ifndef WEIVEL_STANDARD_VALUE_COPY_H
#define WEIVEL_STANDARD_VALUE_COPY_H

#include "weivel/core.h"
#include "weivel/value.h"

/**
 * Copies a value tree whole into one allocation, `*storage`, freed with weivel_standard_memory_release, so the copy
 * keeps nothing of the caller's. OK; MALFORMED, with nothing allocated, for a tree it cannot walk: a kind value.h does
 * not publish, NONE below the root, a NULL text or key, a NULL array beside a count above zero, a number that is not
 * finite, a boolean other than 0 or 1, or a node deeper below the root than WEIVEL_STANDARD_VALUE_DEPTH_LIMIT;
 * OUT_OF_MEMORY.
 */
weivel_status weivel_standard_value_copy(const weivel_standard_value *source, weivel_standard_value *copy,
                                         void **storage);

#endif
