#include "arena.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "allocation.h"

struct arena_block {
    arena_block *next;
    double aligned;
};

void *arena_take(arena *from, size_t count, size_t size) {
    arena_block *block = NULL;
    if (!from->failed && (size == 0 || count <= (SIZE_MAX - sizeof *block) / size)) {
        block = weivel_standard_memory_allocate_zeroed(1, sizeof *block + count * size);
    }
    if (block == NULL) {
        from->failed = 1;
        return NULL;
    }
    block->next = from->blocks;
    from->blocks = block;
    return block + 1;
}

char *arena_copy(arena *from, const char *text, size_t length) {
    char *copy = arena_take(from, length + 1, 1);
    if (copy != NULL) {
        memcpy(copy, text, length);
    }
    return copy;
}

const char *arena_join(arena *from, const char *path, const char *step) {
    size_t length = strlen(path) + strlen(step) + 2;
    char *joined = arena_take(from, length, 1);
    if (joined != NULL) {
        snprintf(joined, length, "%s%s%s", path, path[0] == '\0' ? "" : ".", step);
    }
    return joined == NULL ? "" : joined;
}

const char *arena_item(arena *from, const char *path, size_t at) {
    size_t length = strlen(path) + 32;
    char *item = arena_take(from, length, 1);
    if (item != NULL) {
        snprintf(item, length, "%s[%lu]", path, (unsigned long)at);
    }
    return item == NULL ? "" : item;
}

void arena_release(arena *from) {
    while (from->blocks != NULL) {
        arena_block *block = from->blocks;
        from->blocks = block->next;
        weivel_standard_memory_release(block);
    }
}
