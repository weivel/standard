#include "value_copy.h"

#include "allocation.h"

#include <math.h>
#include <stdint.h>
#include <string.h>

/** Lays the copy out in one allocation; with no `base` it only measures, so one walk both sizes and fills. */
typedef struct value_arena {
    unsigned char *base;
    size_t used;
    int overflowed;
} value_arena;

typedef union widest_field {
    double number;
    void *pointer;
    uint64_t integer;
} widest_field;

static void *take(value_arena *arena, size_t bytes) {
    size_t alignment = sizeof(widest_field);
    size_t start = (arena->used + alignment - 1) / alignment * alignment;
    void *taken;
    if (start < arena->used || bytes > SIZE_MAX - start) {
        arena->overflowed = 1;
        return NULL;
    }
    taken = arena->base == NULL ? NULL : arena->base + start;
    arena->used = start + bytes;
    return taken;
}

static weivel_status keep_text(value_arena *arena, const char *text, size_t length, const char **kept) {
    char *copy;
    if (text == NULL || length == SIZE_MAX) {
        return WEIVEL_STATUS_MALFORMED;
    }
    copy = take(arena, length + 1);
    if (copy != NULL) {
        memcpy(copy, text, length);
        copy[length] = '\0';
    }
    *kept = copy;
    return WEIVEL_STATUS_OK;
}

static int counts_an_array(const void *array, size_t count, size_t element_size) {
    return (count == 0 || array != NULL) && count <= SIZE_MAX / element_size;
}

static weivel_status walk(value_arena *arena, const weivel_standard_value *from, weivel_standard_value *into,
                          size_t depth);

static weivel_status walk_items(value_arena *arena, const weivel_standard_value *from, weivel_standard_value *made,
                                size_t depth) {
    weivel_standard_value *items;
    size_t at;
    if (!counts_an_array(from->items, from->count, sizeof *items)) {
        return WEIVEL_STATUS_MALFORMED;
    }
    items = from->count == 0 ? NULL : take(arena, from->count * sizeof *items);
    for (at = 0; at < from->count; at++) {
        weivel_status status = walk(arena, &from->items[at], items == NULL ? NULL : &items[at], depth + 1);
        if (status != WEIVEL_STATUS_OK) {
            return status;
        }
    }
    made->items = items;
    made->count = from->count;
    return WEIVEL_STATUS_OK;
}

static weivel_status walk_entry(value_arena *arena, const weivel_standard_entry *from, weivel_standard_entry *into,
                                size_t depth) {
    weivel_standard_entry made;
    weivel_status status;
    memset(&made, 0, sizeof made);
    status = keep_text(arena, from->key, from->key_length, &made.key);
    if (status == WEIVEL_STATUS_OK) {
        made.key_length = from->key_length;
        status = walk(arena, &from->value, &made.value, depth + 1);
    }
    if (status == WEIVEL_STATUS_OK && into != NULL) {
        *into = made;
    }
    return status;
}

static weivel_status walk_entries(value_arena *arena, const weivel_standard_value *from, weivel_standard_value *made,
                                  size_t depth) {
    weivel_standard_entry *entries;
    size_t at;
    if (!counts_an_array(from->entries, from->count, sizeof *entries)) {
        return WEIVEL_STATUS_MALFORMED;
    }
    entries = from->count == 0 ? NULL : take(arena, from->count * sizeof *entries);
    for (at = 0; at < from->count; at++) {
        weivel_status status = walk_entry(arena, &from->entries[at], entries == NULL ? NULL : &entries[at], depth);
        if (status != WEIVEL_STATUS_OK) {
            return status;
        }
    }
    made->entries = entries;
    made->count = from->count;
    return WEIVEL_STATUS_OK;
}

static weivel_status walk_scalar(const weivel_standard_value *from, weivel_standard_value *made, size_t depth) {
    switch (from->kind) {
    case WEIVEL_STANDARD_VALUE_NONE:
        return depth == 0 ? WEIVEL_STATUS_OK : WEIVEL_STATUS_MALFORMED;
    case WEIVEL_STANDARD_VALUE_NULL:
        return WEIVEL_STATUS_OK;
    case WEIVEL_STANDARD_VALUE_BOOLEAN:
        made->boolean = from->boolean;
        return from->boolean <= 1 ? WEIVEL_STATUS_OK : WEIVEL_STATUS_MALFORMED;
    case WEIVEL_STANDARD_VALUE_NUMBER:
        made->number = from->number;
        return isfinite(from->number) ? WEIVEL_STATUS_OK : WEIVEL_STATUS_MALFORMED;
    default:
        return WEIVEL_STATUS_MALFORMED;
    }
}

static weivel_status walk(value_arena *arena, const weivel_standard_value *from, weivel_standard_value *into,
                          size_t depth) {
    weivel_standard_value made;
    weivel_status status;
    if (depth > WEIVEL_STANDARD_VALUE_DEPTH_LIMIT) {
        return WEIVEL_STATUS_MALFORMED;
    }
    memset(&made, 0, sizeof made);
    made.kind = from->kind;
    if (from->kind == WEIVEL_STANDARD_VALUE_TEXT) {
        status = keep_text(arena, from->text, from->length, &made.text);
        made.length = from->length;
    } else if (from->kind == WEIVEL_STANDARD_VALUE_LIST) {
        status = walk_items(arena, from, &made, depth);
    } else if (from->kind == WEIVEL_STANDARD_VALUE_RECORD) {
        status = walk_entries(arena, from, &made, depth);
    } else {
        status = walk_scalar(from, &made, depth);
    }
    if (status == WEIVEL_STATUS_OK && into != NULL) {
        *into = made;
    }
    return status;
}

weivel_status weivel_standard_value_copy(const weivel_standard_value *source, weivel_standard_value *copy,
                                         void **storage) {
    value_arena measuring = {NULL, 0, 0};
    value_arena filling = {NULL, 0, 0};
    weivel_status status = walk(&measuring, source, NULL, 0);
    *storage = NULL;
    if (status != WEIVEL_STATUS_OK) {
        return status;
    }
    if (measuring.overflowed) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    filling.base = weivel_standard_memory_allocate(measuring.used == 0 ? 1 : measuring.used);
    if (filling.base == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    walk(&filling, source, copy, 0);
    *storage = filling.base;
    return WEIVEL_STATUS_OK;
}
