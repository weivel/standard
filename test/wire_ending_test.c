#include "case_deadline.h"
#include "check.h"
#include "test_threads.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "allocation.h"
#include "lock.h"
#include "weivel/wire_engine.h"
#include "wire_bytes.h"
#include "wire/engine_pair.h"
#include "wire/kinds.h"
#include "wire_engine_internal.h"

/**
 * @file
 * A connection ends once and stays ended, whatever ends it: each allocation of the handshake, the list, a provider
 * added or withdrawn and a mirror forgotten failing in turn, and ends racing the handshake and each other. Its host
 * hears ENDED once and no CONNECTED after it, nothing is written after it, and no side waits for what was lost.
 */

#define CONNECTED WEIVEL_STANDARD_WIRE_ENGINE_RECORD_CONNECTED
#define ENDED WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ENDED
#define MIRROR WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR
#define LISTED WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LISTED
#define WITHDRAWN WEIVEL_STANDARD_WIRE_ENGINE_RECORD_WITHDRAWN
#define PROVIDER_IDLE WEIVEL_STANDARD_WIRE_ENGINE_RECORD_PROVIDER_IDLE
#define DONE WEIVEL_STANDARD_WIRE_ENGINE_DONE

#define SETTLE_MILLISECONDS 10000u
#define HANDSHAKE_FEEDS 3u
#define RACES 60u

/** What one side's host heard, under the side's lock. */
typedef struct heard {
    uint32_t ended;
    uint32_t after_ended;
    uint32_t written_after_ended;
} heard;

typedef struct watched_pair {
    pair made;
    heard exporter;
    heard importer;
    carries_description provider;
    uint64_t provider_id;
} watched_pair;

/** The allocation failing where a case arms it, alone or with all after it, and whether it fell. */
static uint64_t fails_at;
static int fails_on_from_there;
static guarded_flag fell;

/** The feed of the armed side the failure is armed for, the first being 1, or 0 for every one. */
static uint32_t armed_feed;
static uint32_t feeds_seen;

static void run_out_of_memory(void) {
    if (fails_on_from_there) {
        weivel_standard_memory_fail_from(fails_at);
    } else {
        weivel_standard_memory_fail_at(fails_at);
    }
}

static void find_memory_again(void) {
    if (weivel_standard_memory_failed()) {
        flag_set(&fell);
    }
    weivel_standard_memory_fail_at(0);
}

static void run_out_while_fed(pair_side *side, int fed) {
    (void)side;
    if (fed) {
        find_memory_again();
    } else if (++feeds_seen == armed_feed || armed_feed == 0) {
        run_out_of_memory();
    }
}

static void hear(pair_side *side, const uint8_t *record) {
    heard *of = side->user;
    uint32_t kind = wire_get_u32(record);
    weivel_standard_lock_acquire(side->lock);
    if (kind == ENDED) {
        of->ended++;
    } else if (of->ended > 0 && kind == CONNECTED) {
        of->after_ended++;
    }
    weivel_standard_lock_release(side->lock);
}

static void hear_a_write(void *context, const uint8_t *bytes, size_t length) {
    pair_side *side = context;
    heard *of = side->user;
    (void)bytes;
    (void)length;
    weivel_standard_lock_acquire(side->lock);
    of->written_after_ended += of->ended > 0;
    weivel_standard_lock_release(side->lock);
}

static void releases_nothing(void *context, void *answer) {
    (void)context;
    (void)answer;
}

static weivel_standard_wire_engine_outcome provide(watched_pair *watched, const char *import_name, uint64_t *id) {
    static const char *const capability = "fixture";
    pair_side *exporter = &watched->made.exporter;
    const void *definition = &watched->provider;
    weivel_standard_wire_engine_provider provider;
    memset(&provider, 0, sizeof provider);
    provider.size = (uint32_t)sizeof provider;
    provider.import_name = import_name;
    provider.identity = "fixture.identity";
    provider.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE;
    provider.capabilities = &capability;
    provider.definitions = &definition;
    provider.capability_count = 1;
    return exporter->api->provide(exporter->engine, exporter->export_id, &provider, id);
}

static void watch(pair_side *side, heard *of) {
    side->user = of;
    side->on_record = hear;
    side->outgoing->on_write = hear_a_write;
    side->outgoing->on_write_context = side;
}

static void make_watched(watched_pair *watched) {
    static const char *const capability = "fixture";
    weivel_standard_host_export planned;
    pair *made = &watched->made;
    memset(watched, 0, sizeof *watched);
    watched->provider.size = (uint32_t)sizeof watched->provider;
    watched->provider.release_offered = (void (*)(void *, offered *))releases_nothing;
    watched->provider.release_offered_first = (void (*)(void *, offered_first *))releases_nothing;
    watched->provider.release_offer_list = (void (*)(void *, offer_list *))releases_nothing;
    CHECK(pair_make(made, NULL));
    made->importer.forgets = 1;
    watch(&made->exporter, &watched->exporter);
    watch(&made->importer, &watched->importer);
    CHECK(made->exporter.api->contract(made->exporter.engine, capability, wire_carries_description_description(),
                                       NULL) == DONE);
    CHECK(made->importer.api->contract(made->importer.engine, capability, wire_carries_description_description(),
                                       NULL) == DONE);
    memset(&planned, 0, sizeof planned);
    planned.capabilities = &capability;
    planned.capability_count = 1;
    CHECK(made->exporter.api->export_capabilities(made->exporter.engine, &planned, &made->exporter.export_id) == DONE);
    CHECK(provide(watched, "fixture", &watched->provider_id) == DONE);
}

static int heard_once(pair_side *side, const heard *of) {
    int once;
    weivel_standard_lock_acquire(side->lock);
    once = of->ended <= 1 && of->after_ended == 0 && of->written_after_ended == 0;
    if (!once) {
        fprintf(stderr, "ENDED %u times, %u CONNECTED and %u writes after it\n", (unsigned)of->ended,
                (unsigned)of->after_ended, (unsigned)of->written_after_ended);
    }
    weivel_standard_lock_release(side->lock);
    return once;
}

/** Ends the pair and frees it, each side having heard one end at most and no block left. */
static void free_watched(watched_pair *watched, int64_t blocks_before) {
    int64_t left;
    if (watched->made.exporter.pump_started) {
        pair_end(&watched->made);
        CHECK(pair_records(&watched->made.exporter, ENDED) == 1);
        CHECK(pair_records(&watched->made.importer, ENDED) == 1);
    }
    CHECK(heard_once(&watched->made.exporter, &watched->exporter));
    CHECK(heard_once(&watched->made.importer, &watched->importer));
    pair_free(&watched->made);
    left = weivel_standard_memory_live_blocks() - blocks_before;
    CHECK(left == 0);
}

typedef int (*settled)(watched_pair *watched);

static int both_ended(watched_pair *watched) {
    return pair_records(&watched->made.exporter, ENDED) > 0 && pair_records(&watched->made.importer, ENDED) > 0;
}

/** 1 once `reached` holds or both sides heard the end; 0 when one is left waiting. */
static int settles(watched_pair *watched, settled reached) {
    unsigned long long until = milliseconds_now() + SETTLE_MILLISECONDS;
    while (!reached(watched) && !both_ended(watched)) {
        if (milliseconds_now() > until) {
            return 0;
        }
        sleep_milliseconds(1);
    }
    return 1;
}

static int is_listed(watched_pair *watched) {
    return pair_records(&watched->made.exporter, CONNECTED) > 0 && pair_records(&watched->made.importer, LISTED) > 0 &&
           pair_records(&watched->made.importer, MIRROR) > 0;
}

static int hears_two_mirrors(watched_pair *watched) {
    return pair_records(&watched->made.importer, MIRROR) >= 2;
}

static int hears_the_withdrawal(watched_pair *watched) {
    return pair_records(&watched->made.importer, WITHDRAWN) > 0 &&
           pair_records(&watched->made.exporter, PROVIDER_IDLE) > 0;
}

static int hears_withdrawn(watched_pair *watched) {
    return pair_records(&watched->made.importer, WITHDRAWN) > 0;
}

/** Runs `one` with each allocation in turn failing, alone and then with all after it, until the failure falls on none. */
static void sweep(const char *what, void (*one)(watched_pair *watched)) {
    for (fails_on_from_there = 0; fails_on_from_there < 2; fails_on_from_there++) {
        int falls = 1;
        for (fails_at = 1; falls; fails_at++) {
            static watched_pair watched;
            int64_t before = weivel_standard_memory_live_blocks();
            int failures = check_failures;
            feeds_seen = 0;
            flag_initialise(&fell);
            make_watched(&watched);
            one(&watched);
            free_watched(&watched, before);
            falls = flag_read(&fell);
            flag_destroy(&fell);
            if (check_failures != failures) {
                fprintf(stderr, "%s, feed %u, allocation %u failing%s\n", what, (unsigned)armed_feed,
                        (unsigned)fails_at, fails_on_from_there ? " and all after it" : "");
            }
        }
        printf("%s, feed %u: %u allocations\n", what, (unsigned)armed_feed, (unsigned)(fails_at - 2));
    }
    fails_at = 0;
}

static int open_watched(watched_pair *watched) {
    return pair_open(&watched->made, PAIR_SECRET, PAIR_SECRET);
}

/* The handshake. */

static void the_exporter_runs_out_shaking_hands(watched_pair *watched) {
    pair_watch_feeds(&watched->made.exporter, run_out_while_fed);
    CHECK(open_watched(watched));
    CHECK(settles(watched, is_listed));
}

static void the_importer_runs_out_shaking_hands(watched_pair *watched) {
    pair_watch_feeds(&watched->made.importer, run_out_while_fed);
    CHECK(open_watched(watched));
    CHECK(settles(watched, is_listed));
}

#define CONNECTOR_PROOF_STEP 3u
#define WELCOME_STEP 4u

static int is_step(const uint8_t *frame, uint32_t step) {
    return wire_get_u32(frame + 4) == WEIVEL_STANDARD_WIRE_HELLO &&
           wire_get_u32(frame + WEIVEL_STANDARD_WIRE_HEADER_SIZE) == step;
}

static void put_in(pair_pipe *pipe, const uint8_t *bytes, size_t length) {
    if (pipe->capacity < pipe->length + length) {
        uint8_t *grown = realloc(pipe->bytes, pipe->length + length);
        CHECK(grown != NULL);
        if (grown == NULL) {
            return;
        }
        pipe->bytes = grown;
        pipe->capacity = pipe->length + length;
    }
    memcpy(pipe->bytes + pipe->length, bytes, length);
    pipe->length += length;
}

/** The importer's proof reaches the exporter more than once in one feed, read on after the first ended it. */
static void write_the_proof_again(void *context, const uint8_t *bytes, size_t length) {
    pair_side *importer = context;
    pair_pipe *pipe = importer->outgoing;
    hear_a_write(context, bytes, length);
    if (is_step(bytes, CONNECTOR_PROOF_STEP)) {
        weivel_standard_lock_acquire(pipe->lock);
        put_in(pipe, bytes, length);
        weivel_standard_lock_release(pipe->lock);
    }
}

static void the_exporter_runs_out_before_a_frame_more(watched_pair *watched) {
    watched->made.importer.outgoing->on_write = write_the_proof_again;
    pair_watch_feeds(&watched->made.exporter, run_out_while_fed);
    CHECK(open_watched(watched));
    CHECK(settles(watched, both_ended));
}

static void check_the_handshake_ends_or_passes(void) {
    for (armed_feed = 1; armed_feed <= HANDSHAKE_FEEDS; armed_feed++) {
        sweep("the exporter shaking hands", the_exporter_runs_out_shaking_hands);
        sweep("the importer shaking hands", the_importer_runs_out_shaking_hands);
    }
    armed_feed = 0;
    sweep("the exporter shaking hands", the_exporter_runs_out_shaking_hands);
    sweep("the importer shaking hands", the_importer_runs_out_shaking_hands);
    armed_feed = 2;
    sweep("the exporter reading a frame more", the_exporter_runs_out_before_a_frame_more);
    armed_feed = 0;
}

/** Opening answers out of memory with nothing opened, or the connection it opened ends or passes. */
static void the_importer_runs_out_opening(watched_pair *watched) {
    int opened;
    run_out_of_memory();
    opened = open_watched(watched);
    find_memory_again();
    if (opened) {
        CHECK(settles(watched, is_listed));
        return;
    }
    if (watched->made.exporter.connection != 0) {
        CHECK(watched->made.exporter.api->end(watched->made.exporter.engine, watched->made.exporter.connection, 0,
                                              NULL) == DONE);
    }
}

static void check_opening_ends_or_passes(void) {
    sweep("opening", the_importer_runs_out_opening);
}

/* The list's updates. */

static int open_listed(watched_pair *watched) {
    int listed = open_watched(watched) && pair_await_records(&watched->made.importer, MIRROR, 1) &&
                 pair_await_records(&watched->made.importer, LISTED, 1);
    CHECK(listed);
    return listed;
}

/** A provide that answers out of memory provided nothing, so the same one provides after it. */
static void the_exporter_runs_out_providing(watched_pair *watched) {
    weivel_standard_wire_engine_outcome outcome;
    uint64_t second = 0;
    if (!open_listed(watched)) {
        return;
    }
    run_out_of_memory();
    outcome = provide(watched, "second", &second);
    find_memory_again();
    if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY) {
        CHECK(!both_ended(watched));
        outcome = provide(watched, "second", &second);
    }
    CHECK(outcome == DONE);
    CHECK(settles(watched, hears_two_mirrors));
}

/** A withdrawal always goes through: the importer hears it, or the end, and the provider becomes idle either way. */
static void the_withdrawal_is_heard(watched_pair *watched) {
    CHECK(settles(watched, hears_withdrawn));
    CHECK(pair_await_records(&watched->made.importer, WITHDRAWN, 1));
    CHECK(pair_await_records(&watched->made.exporter, PROVIDER_IDLE, 1));
    CHECK(hears_the_withdrawal(watched));
}

static void withdraw(watched_pair *watched) {
    pair_side *exporter = &watched->made.exporter;
    CHECK(exporter->api->withdraw(exporter->engine, watched->provider_id) == DONE);
}

static void the_exporter_runs_out_withdrawing(watched_pair *watched) {
    if (!open_listed(watched)) {
        return;
    }
    run_out_of_memory();
    withdraw(watched);
    find_memory_again();
    the_withdrawal_is_heard(watched);
}

static void the_importer_runs_out_reading_a_withdrawal(watched_pair *watched) {
    if (!open_listed(watched)) {
        return;
    }
    pair_watch_feeds(&watched->made.importer, run_out_while_fed);
    withdraw(watched);
    the_withdrawal_is_heard(watched);
}

static void the_exporter_runs_out_reading_the_answer(watched_pair *watched) {
    if (!open_listed(watched)) {
        return;
    }
    pair_watch_feeds(&watched->made.exporter, run_out_while_fed);
    withdraw(watched);
    the_withdrawal_is_heard(watched);
}

static void the_importer_runs_out_forgetting(watched_pair *watched) {
    pair_side *importer = &watched->made.importer;
    importer->forgets = 0;
    if (!open_listed(watched)) {
        return;
    }
    withdraw(watched);
    CHECK(pair_await_records(importer, WITHDRAWN, 1));
    run_out_of_memory();
    CHECK(importer->api->forget(importer->engine, importer->mirror_groups[0]) == DONE);
    find_memory_again();
    CHECK(pair_await_records(&watched->made.exporter, PROVIDER_IDLE, 1));
}

static void the_importer_runs_out_reading_an_addition(watched_pair *watched) {
    uint64_t second = 0;
    if (!open_listed(watched)) {
        return;
    }
    pair_watch_feeds(&watched->made.importer, run_out_while_fed);
    CHECK(provide(watched, "second", &second) == DONE);
    CHECK(settles(watched, hears_two_mirrors));
}

static void check_no_provider_is_added_or_withdrawn_in_silence(void) {
    sweep("providing", the_exporter_runs_out_providing);
    sweep("reading an addition", the_importer_runs_out_reading_an_addition);
    sweep("withdrawing", the_exporter_runs_out_withdrawing);
    sweep("reading a withdrawal", the_importer_runs_out_reading_a_withdrawal);
    sweep("reading its answer", the_exporter_runs_out_reading_the_answer);
    sweep("forgetting", the_importer_runs_out_forgetting);
}

/* Ends racing. */

static void end_side(void *argument) {
    pair_side *side = argument;
    side->api->end(side->engine, side->connection, 0, NULL);
}

/** Another thread ends the exporter's connection while its feed writes the WELCOME, before the handshake passed. */
static void end_while_welcoming(void *context, const uint8_t *bytes, size_t length) {
    pair_side *exporter = context;
    hear_a_write(context, bytes, length);
    if (is_step(bytes, WELCOME_STEP)) {
        started_thread ending;
        CHECK(thread_start(&ending, end_side, exporter));
        thread_join(&ending);
    }
}

static void check_an_end_while_welcoming_stays(void) {
    static watched_pair watched;
    int64_t before = weivel_standard_memory_live_blocks();
    make_watched(&watched);
    watched.made.exporter.outgoing->on_write = end_while_welcoming;
    CHECK(open_watched(&watched));
    CHECK(settles(&watched, both_ended));
    CHECK(pair_records(&watched.made.exporter, CONNECTED) == 0);
    free_watched(&watched, before);
}

/** Two threads and both feeds end one connection at whatever moment of its handshake and list they reach it. */
static void check_racing_ends_are_one(void) {
    unsigned at;
    for (at = 0; at < RACES; at++) {
        static watched_pair watched;
        started_thread first;
        started_thread second;
        int64_t before = weivel_standard_memory_live_blocks();
        make_watched(&watched);
        CHECK(open_watched(&watched));
        if (at % 3 != 0) {
            sleep_milliseconds(at % 3 - 1);
        }
        CHECK(thread_start(&first, end_side, &watched.made.exporter));
        CHECK(thread_start(&second, end_side, at % 2 == 0 ? &watched.made.exporter : &watched.made.importer));
        thread_join(&first);
        thread_join(&second);
        CHECK(settles(&watched, both_ended));
        free_watched(&watched, before);
    }
}

/** The pair a pause point acts on, and the exporter's connection held past its end. */
static watched_pair *paused;
static engine_connection *held;
static started_thread ending_thread;

/** Another thread ends the connection whole before its list begins. */
static void end_before_listing(engine *engine, int point) {
    if (point == ENGINE_PAUSE_LISTING) {
        held = engine_find_connection(engine, paused->made.exporter.connection);
        CHECK(thread_start(&ending_thread, end_side, &paused->made.exporter));
        thread_join(&ending_thread);
    }
}

static guarded_flag listing_over;

static void tell_the_listing_is_over(pair_side *side, int fed) {
    (void)side;
    if (fed && held != NULL) {
        flag_set(&listing_over);
    }
}

static void check_an_ended_connection_lists_nothing(void) {
    static watched_pair watched;
    int64_t before = weivel_standard_memory_live_blocks();
    make_watched(&watched);
    paused = &watched;
    held = NULL;
    flag_initialise(&listing_over);
    pair_watch_feeds(&watched.made.exporter, tell_the_listing_is_over);
    engine_pause_at = end_before_listing;
    CHECK(open_watched(&watched));
    CHECK(wait_for(&listing_over));
    CHECK(held != NULL && held->listed_count == 0);
    engine_connection_release(held);
    pair_end(&watched.made);
    engine_pause_at = NULL;
    free_watched(&watched, before);
    flag_destroy(&listing_over);
}

#define MANY_PROVIDERS 64u

/** Lets the list begin the moment another thread's end began, so what the end walks and the list grows overlap. */
static void end_while_listing(engine *engine, int point) {
    if (point == ENGINE_PAUSE_LISTING) {
        engine_connection *listing = engine_find_connection(engine, paused->made.exporter.connection);
        CHECK(thread_start(&ending_thread, end_side, &paused->made.exporter));
        while (engine_state_of(listing) != STATE_ENDED) {
        }
        engine_connection_release(listing);
    }
}

static void check_ends_racing_the_list(void) {
    unsigned at;
    for (at = 0; at < RACES; at++) {
        static watched_pair watched;
        int64_t before = weivel_standard_memory_live_blocks();
        uint64_t id;
        unsigned provider;
        make_watched(&watched);
        for (provider = 0; provider < MANY_PROVIDERS; provider++) {
            char name[32];
            snprintf(name, sizeof name, "provider%u", provider);
            CHECK(provide(&watched, name, &id) == DONE);
        }
        paused = &watched;
        engine_pause_at = end_while_listing;
        CHECK(open_watched(&watched));
        CHECK(settles(&watched, both_ended));
        thread_join(&ending_thread);
        pair_end(&watched.made);
        engine_pause_at = NULL;
        free_watched(&watched, before);
    }
}

/* A name provided again while its withdrawal has told no connection yet. */

static void provide_again(engine *engine, int point) {
    uint64_t again = 0;
    (void)engine;
    if (point == ENGINE_PAUSE_WITHDRAWING) {
        CHECK(provide(paused, "fixture", &again) == DONE);
    }
}

static void check_a_name_provided_again_is_heard_after_its_withdrawal(void) {
    static watched_pair watched;
    int64_t before = weivel_standard_memory_live_blocks();
    make_watched(&watched);
    CHECK(open_listed(&watched));
    paused = &watched;
    engine_pause_at = provide_again;
    withdraw(&watched);
    CHECK(pair_await_records(&watched.made.importer, WITHDRAWN, 1));
    CHECK(pair_await_records(&watched.made.importer, MIRROR, 2));
    CHECK(pair_await_records(&watched.made.exporter, PROVIDER_IDLE, 1));
    CHECK(pair_records(&watched.made.importer, WITHDRAWN) == 1);
    CHECK(pair_records(&watched.made.importer, ENDED) == 0);
    pair_end(&watched.made);
    engine_pause_at = NULL;
    free_watched(&watched, before);
}

#define CASE_DEADLINE 120000u

int main(void) {
    run_case("an end while welcoming", check_an_end_while_welcoming_stays, CASE_DEADLINE);
    run_case("racing ends", check_racing_ends_are_one, CASE_DEADLINE);
    run_case("an end before the list", check_an_ended_connection_lists_nothing, CASE_DEADLINE);
    run_case("a name provided again", check_a_name_provided_again_is_heard_after_its_withdrawal, CASE_DEADLINE);
    run_case("ends racing the list", check_ends_racing_the_list, CASE_DEADLINE);
    run_case("a handshake without memory", check_the_handshake_ends_or_passes, CASE_DEADLINE);
    run_case("opening without memory", check_opening_ends_or_passes, CASE_DEADLINE);
    run_case("providers without memory", check_no_provider_is_added_or_withdrawn_in_silence, CASE_DEADLINE);
    return check_summary("wire_ending_test");
}
