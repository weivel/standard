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

/** One call and what its provider answers. */
typedef struct tried_call {
    const char *name;
    one_call call;
    weivel_status answered;
} tried_call;

static weivel_status the_answered = WEIVEL_STATUS_OK;

static weivel_status answer_without_answers(void *context, uint32_t flags, uint64_t big, int64_t delta, double ratio,
                                            size_t amount, uint32_t *inverted, uint64_t *doubled, int64_t *negated,
                                            double *half, size_t *grown) {
    (void)flags;
    (void)big;
    (void)delta;
    (void)ratio;
    (void)amount;
    (void)inverted;
    (void)doubled;
    (void)negated;
    (void)half;
    (void)grown;
    ((couple *)context)->provider_calls++;
    return the_answered;
}

static weivel_status refuse_with_texts(void *context, const char *key, const char *const *keys, size_t key_count,
                                       const uint8_t *bytes, size_t length, const char **found,
                                       weivel_standard_service_refusal *refusal) {
    (void)key;
    (void)keys;
    (void)key_count;
    (void)bytes;
    (void)length;
    (void)found;
    ((couple *)context)->provider_calls++;
    refusal->detail = "no such key";
    refusal->fix = "add it";
    return the_answered;
}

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
    const tried_call *tried;
    uint64_t failing;
    couple *made;
    uint32_t status;
    int failed;
    guarded_flag returned;
} attempt;

static void attempt_on_thread(void *argument) {
    attempt *tried = argument;
    weivel_standard_memory_fail_at(tried->failing);
    tried->status = tried->tried->call(tried->made);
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

/** What the caller may be told once the provider ran: what it answered, or that nobody knows. */
static int is_told_what_happened(const attempt *tried) {
    return tried->status == (uint32_t)tried->tried->answered || tried->status == WEIVEL_STATUS_OUTCOME_UNKNOWN;
}

/** Makes the call with its `failing`th allocation failing; answers 0 once it makes fewer. */
static int call_once(const tried_call *call, uint64_t failing) {
    attempt tried;
    started_thread thread;
    memset(&tried, 0, sizeof tried);
    tried.tried = call;
    tried.failing = failing;
    tried.made = couple_make(NULL, NULL);
    the_answered = call->answered;
    if (call->answered != WEIVEL_STATUS_OK) {
        tried.made->provider.scalars = answer_without_answers;
        tried.made->provider.find = refuse_with_texts;
    }
    flag_initialise(&tried.returned);
    CHECK(thread_start(&thread, attempt_on_thread, &tried));
    if (!came_back(&tried.returned)) {
        fprintf(stderr, "%s waits for ever once allocation %llu failed\n", call->name, (unsigned long long)failing);
        exit(1);
    }
    thread_join(&thread);
    flag_destroy(&tried.returned);
    if (tried.status == COUPLE_NEVER_ANSWERED) {
        fprintf(stderr, "%s was never answered once allocation %llu failed\n", call->name, (unsigned long long)failing);
    }
    CHECK(tried.status != COUPLE_NEVER_ANSWERED);
    if (tried.made->provider_calls > 0 && !is_told_what_happened(&tried)) {
        fprintf(stderr, "%s was told %u once allocation %llu failed\n", call->name, (unsigned)tried.status,
                (unsigned long long)failing);
    }
    CHECK(tried.made->provider_calls == 0 || is_told_what_happened(&tried));
    CHECK(tried.failed || (tried.status == (uint32_t)call->answered && tried.made->provider_calls == 1));
    couple_free(tried.made);
    CHECK(weivel_standard_memory_live_blocks() == 0);
    return tried.failed;
}

static void check_a_call_comes_back_whatever_allocation_fails(const tried_call *call) {
    uint64_t failing = 1;
    while (failing < MOST_ALLOCATIONS && call_once(call, failing)) {
        failing++;
    }
    CHECK(failing > 1 && failing < MOST_ALLOCATIONS);
}

static uint64_t the_failing_allocation;
static int a_hand_in_failed;

/** Hands the contract in with one allocation failing and, once refused for it, a second time. */
static void hand_in_past_a_failure(side *own, const couple_served *served) {
    weivel_standard_wire_engine_outcome outcome;
    int failed;
    weivel_standard_memory_fail_at(the_failing_allocation);
    outcome = own->api->contract(own->engine, served->capability, served->description, NULL);
    failed = weivel_standard_memory_failed();
    weivel_standard_memory_fail_at(0);
    CHECK(outcome == (failed ? WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY : WEIVEL_STANDARD_WIRE_ENGINE_DONE));
    if (failed) {
        a_hand_in_failed = 1;
        CHECK(own->api->contract(own->engine, served->capability, served->description, NULL) ==
              WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    }
}

/** A contract refused for want of memory leaves nothing a second one would find freed. */
static void check_a_contract_handed_in_again_serves(void) {
    the_failing_allocation = 0;
    the_answered = WEIVEL_STATUS_OK;
    do {
        couple *made;
        a_hand_in_failed = 0;
        the_failing_allocation++;
        made = couple_make_handing_in(hand_in_past_a_failure);
        CHECK(call_scalars(made) == WEIVEL_STATUS_OK && made->provider_calls == 1);
        CHECK(call_find(made) == WEIVEL_STATUS_OK);
        couple_free(made);
        CHECK(weivel_standard_memory_live_blocks() == 0);
    } while (a_hand_in_failed && the_failing_allocation < MOST_ALLOCATIONS);
    CHECK(the_failing_allocation > 1 && the_failing_allocation < MOST_ALLOCATIONS);
}

int main(void) {
    static const tried_call CALLS[] = {
        {"a call", call_scalars, WEIVEL_STATUS_OK},
        {"a call answering none", call_scalars, WEIVEL_STATUS_NONE},
        {"a call refused", call_scalars, WEIVEL_STATUS_REFUSED},
        {"a call of an unknown outcome", call_scalars, WEIVEL_STATUS_OUTCOME_UNKNOWN},
        {"a call answering a text", call_find, WEIVEL_STATUS_OK},
        {"a call refused with texts", call_find, WEIVEL_STATUS_REFUSED},
        {"a binding's call", call_staged, WEIVEL_STATUS_OK},
        {"a binding's call answering none", call_staged, WEIVEL_STATUS_NONE},
        {"a binding's call of an unknown outcome", call_staged, WEIVEL_STATUS_OUTCOME_UNKNOWN},
    };
    size_t at;
    for (at = 0; at < sizeof CALLS / sizeof *CALLS; at++) {
        check_a_call_comes_back_whatever_allocation_fails(&CALLS[at]);
    }
    check_a_contract_handed_in_again_serves();
    return check_summary("wire_engine_memory_test");
}
