#ifndef WEIVEL_CALLS_ARENA_H
#define WEIVEL_CALLS_ARENA_H

#include <stddef.h>

typedef struct arena_block arena_block;

/** Zeroed memory freed all at once; `failed` once memory ran out, after which every call answers NULL. */
typedef struct arena {
    arena_block *blocks;
    int failed;
} arena;

/** Room for `count` items of `size` bytes, aligned for any of them; never NULL for a count of 0 while memory lasts. */
void *arena_take(arena *from, size_t count, size_t size);

/** The `length` bytes at `text` and a NUL. */
char *arena_copy(arena *from, const char *text, size_t length);

/** A path one step longer: `path.step`, or `step` when `path` is empty. */
const char *arena_join(arena *from, const char *path, const char *step);

/** The path of an item: `path[at]`. */
const char *arena_item(arena *from, const char *path, size_t at);

void arena_release(arena *from);

#endif
