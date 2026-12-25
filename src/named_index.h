#ifndef WEIVEL_STANDARD_NAMED_INDEX_H
#define WEIVEL_STANDARD_NAMED_INDEX_H

/**
 * @file
 * A list of items found by name without comparing each with every other, for the lists of a description, which an
 * untrusted text may make as long as its limits allow. Each item is a struct whose first member is its name.
 */

#include <stddef.h>

typedef struct named_index {
    /** Each item's address, which is that of its name, in the order of the names. */
    const char *const **sorted;
    size_t count;
    int is_allocated;
} named_index;

/** Fills `index` as named_index_make does, in `place`, which has room for `count` and outlives it. */
void named_index_fill(named_index *index, const char *const **place, const void *items, size_t stride, size_t count);

/** Fills the empty `index` with `count` items of `stride` bytes, none of a NULL name; 0 when memory ran out. */
int named_index_make(named_index *index, const void *items, size_t stride, size_t count);

/** The item named `name`, or NULL. */
const void *named_index_find(const named_index *index, const char *name);

int named_index_holds_twice(const named_index *index);

void named_index_release(named_index *index);

#endif
