/**
 * @file
 * A call between two engines with each allocation of it failing in turn, on both sides: the call always comes back,
 * and nothing is left behind. Both engines run on the calling thread, so an armed failure falls on whichever side
 * allocates next.
 */

#include "allocation.h"
#include "check.h"
#include "test_threads.h"
#include "wire/engine_couple.h"

#include <stdlib.h>
#include <string.h>

#define MOST_ALLOCATIONS 10000u
#define WATCH_MILLISECONDS 10000u

/** Makes one call and answers its status, or COUPLE_NEVER_ANSWERED when it never came back. */
typedef uint32_t (*one_call)(couple *made);

static uint32_t call_scalars(couple *made) {
    const probe *mirror = couple_stand_in(made);
    uint32_t inverted;
    uint64_t doubled;
    int64_t negated;
    double half;
    size_t grown;
    return mirror == NULL ? WEIVEL_STATUS_OUT_OF_MEMORY
                          : (uint32_t)mirror->scalars(mirror->context, 7, 9, -3, 0.5, 4, &inverted, &doubled,
                                                      &negated, &half, &grown);
}

static uint32_t call_find(couple *made) {
    const probe *mirror = couple_stand_in(made);
    const char *keys[1] = {"key"};
    const uint8_t bytes[1] = {1};
    const char *found = NULL;
    return mirror == NULL
               ? WEIVEL_STATUS_OUT_OF_MEMORY
               : (uint32_t)mirror->find(mirror->context, "a key", keys, 1, bytes, sizeof bytes, &found, NULL);
}

/** The call of a binding, whose answer is a record. */
static uint32_t call_staged(couple *made) {
    uint64_t call = 0;
    if (couple_call_scalars(made, &call) != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    made->failed = weivel_standard_memory_failed();
    weivel_standard_memory_fail_at(0);
    return couple_status_of(made, call);
}

typedef struct attempt {
    one_call call;
    uint64_t failing;
    couple *made;
    uint32_t status;
    int failed;
    guarded_flag returned;
} attempt;

static void attempt_on_thread(void *argument) {
    attempt *tried = argument;
    weivel_standard_memory_fail_at(tried->failing);
    tried->status = tried->call(tried->made);
    tried->failed = tried->made->failed || weivel_standard_memory_failed();
    weivel_standard_memory_fail_at(0);
    flag_set(&tried->returned);
}

static int came_back(guarded_flag *returned) {
    unsigned long long began = milliseconds_now();
    while (!flag_read(returned) && milliseconds_now() - began < WATCH_MILLISECONDS) {
        sleep_milliseconds(1);
    }
    return flag_read(returned);
}

/** Makes the call with its `failing`th allocation failing; answers 0 once it makes fewer. */
static int call_once(one_call call, const char *name, uint64_t failing) {
    attempt tried;
    started_thread thread;
    memset(&tried, 0, sizeof tried);
    tried.call = call;
    tried.failing = failing;
    tried.made = couple_make(NULL, NULL);
    flag_initialise(&tried.returned);
    CHECK(thread_start(&thread, attempt_on_thread, &tried));
    if (!came_back(&tried.returned)) {
        fprintf(stderr, "%s waits for ever once allocation %llu failed\n", name, (unsigned long long)failing);
        exit(1);
    }
    thread_join(&thread);
    flag_destroy(&tried.returned);
    if (tried.status == COUPLE_NEVER_ANSWERED) {
        fprintf(stderr, "%s was never answered once allocation %llu failed\n", name, (unsigned long long)failing);
    }
    CHECK(tried.status != COUPLE_NEVER_ANSWERED);
    CHECK(tried.made->provider_calls == 0 || tried.status == WEIVEL_STATUS_OK ||
          tried.status == WEIVEL_STATUS_OUTCOME_UNKNOWN);
    CHECK(tried.failed || (tried.status == WEIVEL_STATUS_OK && tried.made->provider_calls == 1));
    couple_free(tried.made);
    CHECK(weivel_standard_memory_live_blocks() == 0);
    return tried.failed;
}

static void check_a_call_comes_back_whatever_allocation_fails(one_call call, const char *name) {
    uint64_t failing = 1;
    while (failing < MOST_ALLOCATIONS && call_once(call, name, failing)) {
        failing++;
    }
    CHECK(failing > 1 && failing < MOST_ALLOCATIONS);
}

int main(void) {
    check_a_call_comes_back_whatever_allocation_fails(call_scalars, "a call");
    check_a_call_comes_back_whatever_allocation_fails(call_find, "a call answering a text");
    check_a_call_comes_back_whatever_allocation_fails(call_staged, "a binding's call");
    return check_summary("wire_engine_memory_test");
}
