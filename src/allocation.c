#include "allocation.h"

#include <stdlib.h>

#ifdef WEIVEL_STANDARD_TESTING

#include "lock.h"

#if defined(_MSC_VER)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static volatile LONG64 live_blocks;

static void count_blocks(LONG64 change) {
    InterlockedExchangeAdd64(&live_blocks, change);
}

static int64_t blocks_counted(void) {
    return InterlockedCompareExchange64(&live_blocks, 0, 0);
}
#else
#include <stdatomic.h>

static atomic_llong live_blocks;

static void count_blocks(long long change) {
    atomic_fetch_add(&live_blocks, change);
}

static int64_t blocks_counted(void) {
    return (int64_t)atomic_load(&live_blocks);
}
#endif

/** @implNote Per thread, so an armed failure lands on the arming thread's allocation whatever other threads allocate. */
static WEIVEL_STANDARD_THREAD_LOCAL uint64_t countdown;
static WEIVEL_STANDARD_THREAD_LOCAL int fails_on;
static WEIVEL_STANDARD_THREAD_LOCAL int failed;

static int fails_now(void) {
    if (countdown == 0) {
        return 0;
    }
    if (countdown > 1) {
        countdown--;
        return 0;
    }
    if (!fails_on) {
        countdown = 0;
    }
    failed = 1;
    return 1;
}

static void *counted(void *block) {
    if (block != NULL) {
        count_blocks(1);
    }
    return block;
}

void *weivel_standard_memory_allocate(size_t bytes) {
    return fails_now() ? NULL : counted(malloc(bytes));
}

void *weivel_standard_memory_allocate_zeroed(size_t count, size_t bytes) {
    return fails_now() ? NULL : counted(calloc(count, bytes));
}

void *weivel_standard_memory_reallocate(void *block, size_t bytes) {
    void *grown;
    if (fails_now()) {
        return NULL;
    }
    grown = realloc(block, bytes);
    return block == NULL ? counted(grown) : grown;
}

void weivel_standard_memory_release(void *block) {
    if (block != NULL) {
        count_blocks(-1);
    }
    free(block);
}

void weivel_standard_memory_fail_at(uint64_t nth) {
    countdown = nth;
    fails_on = 0;
    failed = 0;
}

void weivel_standard_memory_fail_from(uint64_t nth) {
    weivel_standard_memory_fail_at(nth);
    fails_on = 1;
}

int weivel_standard_memory_failed(void) {
    return failed;
}

int64_t weivel_standard_memory_live_blocks(void) {
    return blocks_counted();
}

#else

void *weivel_standard_memory_allocate(size_t bytes) {
    return malloc(bytes);
}

void *weivel_standard_memory_allocate_zeroed(size_t count, size_t bytes) {
    return calloc(count, bytes);
}

void *weivel_standard_memory_reallocate(void *block, size_t bytes) {
    return realloc(block, bytes);
}

void weivel_standard_memory_release(void *block) {
    free(block);
}

#endif
