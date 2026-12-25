#include "named_index.h"

#include <stdlib.h>
#include <string.h>

#include "allocation.h"

static int compare_names(const void *one, const void *other) {
    return strcmp(**(const char *const *const *)one, **(const char *const *const *)other);
}

void named_index_fill(named_index *index, const char *const **place, const void *items, size_t stride, size_t count) {
    const char *bytes = items;
    size_t at;
    index->sorted = place;
    index->is_allocated = 0;
    for (at = 0; at < count; at++) {
        index->sorted[at] = (const char *const *)(const void *)(bytes + at * stride);
    }
    index->count = count;
    qsort((void *)index->sorted, count, sizeof *index->sorted, compare_names);
}

int named_index_make(named_index *index, const void *items, size_t stride, size_t count) {
    const char *const **place = weivel_standard_memory_allocate_zeroed(count + 1, sizeof *place);
    if (place == NULL) {
        return 0;
    }
    named_index_fill(index, place, items, stride, count);
    index->is_allocated = 1;
    return 1;
}

const void *named_index_find(const named_index *index, const char *name) {
    size_t from = 0;
    size_t to = index->count;
    while (from < to) {
        size_t middle = from + (to - from) / 2;
        int order = strcmp(*index->sorted[middle], name);
        if (order == 0) {
            return index->sorted[middle];
        }
        if (order < 0) {
            from = middle + 1;
        } else {
            to = middle;
        }
    }
    return NULL;
}

int named_index_holds_twice(const named_index *index) {
    size_t at;
    for (at = 1; at < index->count; at++) {
        if (strcmp(*index->sorted[at - 1], *index->sorted[at]) == 0) {
            return 1;
        }
    }
    return 0;
}

void named_index_release(named_index *index) {
    if (index->is_allocated) {
        weivel_standard_memory_release((void *)index->sorted);
    }
    index->is_allocated = 0;
    index->sorted = NULL;
    index->count = 0;
}
