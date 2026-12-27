#include "case_deadline.h"
#include "check.h"
#include "lock.h"
#include "test_threads.h"
#include "wire/engine_pair.h"
#include "wire/spools.h"
#include "wire_engine_internal.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

/**
 * @file
 * A release that comes while the provider still runs a call with the handle, wherever in the call the handle stood: the
 * provider sees it once the last such call returned, and only once.
 */

#define CASE_DEADLINE 30000u
#define RUN_CASE(body) run_case(#body, body, CASE_DEADLINE)

struct spool {
    const listener *heard;
};

/** Where in its call the spool stands. */
typedef enum winding_way { WIND_ALONE, WIND_IN_A_STRUCT, WIND_IN_AN_ARRAY, WINDING_WAYS } winding_way;

/** The provider's gate, and what it saw; guarded by its lock. */
typedef struct spool_shop {
    weivel_standard_lock *lock;
    /** How many of the calls inside may return. */
    int let_out;
    int entered;
    int inside;
    int opened;
    int released;
    int released_while_wound;
    /** The spool opened last. */
    spool *last;
} spool_shop;

typedef struct standing {
    pair made;
    spool_shop shop;
    spools provider;
    const spools *mirror;
    uint64_t provider_id;
} standing;

typedef struct winding {
    standing *stood;
    winding_way way;
    spool *wound;
    weivel_status status;
} winding;

static int shop_value(spool_shop *shop, const int *value) {
    int read;
    weivel_standard_lock_acquire(shop->lock);
    read = *value;
    weivel_standard_lock_release(shop->lock);
    return read;
}

/** Waits up to ten seconds for a value the provider moves; 1 once it is `wanted`. */
static int await_shop(spool_shop *shop, const int *value, int wanted) {
    time_t deadline = time(NULL) + 10;
    while (shop_value(shop, value) != wanted) {
        if (time(NULL) > deadline) {
            return 0;
        }
        sleep_milliseconds(1);
    }
    return 1;
}

static void let_out(spool_shop *shop, int calls) {
    weivel_standard_lock_acquire(shop->lock);
    shop->let_out += calls;
    weivel_standard_lock_release(shop->lock);
    weivel_standard_lock_wake_waiters(shop->lock);
}

static weivel_status wind_until_let_out(spool_shop *shop) {
    weivel_standard_lock_acquire(shop->lock);
    shop->entered++;
    shop->inside++;
    while (shop->let_out == 0) {
        weivel_standard_lock_wait(shop->lock);
    }
    shop->let_out--;
    shop->inside--;
    weivel_standard_lock_release(shop->lock);
    return WEIVEL_STATUS_OK;
}

static weivel_status shop_open(void *context, const listener *heard, spool **opened) {
    spool_shop *shop = context;
    *opened = calloc(1, sizeof **opened);
    if (*opened == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    (*opened)->heard = heard;
    weivel_standard_lock_acquire(shop->lock);
    shop->opened++;
    shop->last = *opened;
    weivel_standard_lock_release(shop->lock);
    return WEIVEL_STATUS_OK;
}

static weivel_status shop_wind(void *context, spool *wound) {
    (void)wound;
    return wind_until_let_out(context);
}

static weivel_status shop_wind_turn(void *context, const spool_turn *turn) {
    (void)turn;
    return wind_until_let_out(context);
}

static weivel_status shop_wind_turns(void *context, const spool_turn *turns, size_t turn_count) {
    (void)turns;
    (void)turn_count;
    return wind_until_let_out(context);
}

static weivel_status shop_wind_telling(void *context, spool *wound, const listener *told) {
    spool_shop *shop = context;
    weivel_status status;
    (void)wound;
    weivel_standard_lock_acquire(shop->lock);
    shop->inside++;
    weivel_standard_lock_release(shop->lock);
    status = told->hear(told->context, 1);
    weivel_standard_lock_acquire(shop->lock);
    shop->inside--;
    weivel_standard_lock_release(shop->lock);
    return status;
}

static void shop_release(void *context, spool *opened) {
    spool_shop *shop = context;
    weivel_standard_lock_acquire(shop->lock);
    shop->released++;
    shop->released_while_wound += shop->inside > 0;
    weivel_standard_lock_release(shop->lock);
    free(opened);
}

static weivel_status hear_nothing(void *context, uint64_t value) {
    (void)context;
    (void)value;
    return WEIVEL_STATUS_OK;
}

static listener quiet_listener(void) {
    listener made;
    memset(&made, 0, sizeof made);
    made.size = (uint32_t)sizeof made;
    made.hear = hear_nothing;
    return made;
}

static void fill_provider(standing *stood) {
    memset(stood, 0, sizeof *stood);
    stood->shop.lock = weivel_standard_lock_create();
    stood->provider.size = (uint32_t)sizeof stood->provider;
    stood->provider.context = &stood->shop;
    stood->provider.open = shop_open;
    stood->provider.wind = shop_wind;
    stood->provider.wind_turn = shop_wind_turn;
    stood->provider.wind_turns = shop_wind_turns;
    stood->provider.wind_telling = shop_wind_telling;
    stood->provider.release_spool = shop_release;
}

static void provide_spools(standing *stood) {
    const char *capability = "spools";
    const void *definition = &stood->provider;
    pair_side *exporter = &stood->made.exporter;
    weivel_standard_host_export planned;
    weivel_standard_wire_engine_provider provider;
    memset(&planned, 0, sizeof planned);
    planned.capabilities = &capability;
    planned.capability_count = 1;
    CHECK(exporter->api->export_capabilities(exporter->engine, &planned, &exporter->export_id) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    memset(&provider, 0, sizeof provider);
    provider.size = (uint32_t)sizeof provider;
    provider.import_name = "spool-shop";
    provider.identity = "spool-shop.identity";
    provider.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE;
    provider.capabilities = &capability;
    provider.definitions = &definition;
    provider.capability_count = 1;
    CHECK(exporter->api->provide(exporter->engine, exporter->export_id, &provider, &stood->provider_id) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
}

/** Stands the shop across a pair, the exporter's bounds as given; 0 when it has no mirror. */
static int stand(standing *stood, const weivel_standard_wire_engine_bounds *exporter_bounds) {
    const void *mirror = NULL;
    pair *made = &stood->made;
    fill_provider(stood);
    if (stood->shop.lock == NULL || !pair_make_bounded(made, exporter_bounds, NULL)) {
        return 0;
    }
    made->importer.forgets = 1;
    CHECK(made->exporter.api->contract(made->exporter.engine, "spools", spools_description(), NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(made->importer.api->contract(made->importer.engine, "spools", spools_description(), NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    provide_spools(stood);
    if (!pair_open(made, PAIR_SECRET, PAIR_SECRET) ||
        !pair_await_records(&made->importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR, 1)) {
        return 0;
    }
    made->importer.api->stand_in(made->importer.engine, made->importer.mirrors[0], &mirror);
    stood->mirror = mirror;
    return stood->mirror != NULL;
}

static void take_down(standing *stood) {
    let_out(&stood->shop, 1000);
    pair_free(&stood->made);
    CHECK(stood->shop.released == stood->shop.opened);
    weivel_standard_lock_destroy(stood->shop.lock);
}

static spool *opened_spool(standing *stood, const listener *heard) {
    spool *opened = NULL;
    CHECK(stood->mirror->open(stood->mirror->context, heard, &opened) == WEIVEL_STATUS_OK && opened != NULL);
    return opened;
}

static weivel_status wind_across(const winding *one) {
    const spools *mirror = one->stood->mirror;
    spool_turn turns[2];
    turns[0].wound = one->wound;
    turns[0].turns = 1;
    turns[1] = turns[0];
    if (one->way == WIND_ALONE) {
        return mirror->wind(mirror->context, one->wound);
    }
    if (one->way == WIND_IN_A_STRUCT) {
        return mirror->wind_turn(mirror->context, turns);
    }
    return mirror->wind_turns(mirror->context, turns, 2);
}

static void wind_on_thread(void *argument) {
    winding *one = argument;
    one->status = wind_across(one);
}

static void release_across(standing *stood, spool *opened) {
    stood->mirror->release_spool(stood->mirror->context, opened);
}

/** The handles the exporter still keeps for the importer. */
static size_t kept_handles(standing *stood) {
    pair_side *side = &stood->made.exporter;
    engine_connection *connection = engine_find_connection(ENGINE_OF(side->engine), side->connection);
    const engine_entry *entry;
    size_t count = 0;
    if (connection == NULL) {
        return 0;
    }
    weivel_standard_lock_acquire(connection->lock);
    for (entry = connection->entries; entry != NULL; entry = entry->next) {
        count += entry->thing == THING_HANDLE;
    }
    weivel_standard_lock_release(connection->lock);
    engine_connection_release(connection);
    return count;
}

/** Two calls hold one spool; its release waits for the second to return. */
static void check_release_waits(winding_way way) {
    standing stood;
    listener quiet = quiet_listener();
    winding calls[2];
    started_thread threads[2];
    size_t at;
    CHECK(stand(&stood, NULL));
    calls[0].stood = &stood;
    calls[0].way = way;
    calls[0].wound = opened_spool(&stood, &quiet);
    calls[1] = calls[0];
    for (at = 0; at < 2; at++) {
        CHECK(thread_start(&threads[at], wind_on_thread, &calls[at]));
    }
    CHECK(await_shop(&stood.shop, &stood.shop.entered, 2));
    stood.made.importer.api->mark_thread(stood.made.importer.engine, 1);
    release_across(&stood, calls[0].wound);
    stood.made.importer.api->mark_thread(stood.made.importer.engine, 0);
    sleep_milliseconds(50);
    CHECK(shop_value(&stood.shop, &stood.shop.released) == 0);
    let_out(&stood.shop, 1);
    CHECK(await_shop(&stood.shop, &stood.shop.inside, 1));
    sleep_milliseconds(50);
    CHECK(shop_value(&stood.shop, &stood.shop.released) == 0);
    let_out(&stood.shop, 1);
    for (at = 0; at < 2; at++) {
        thread_join(&threads[at]);
        CHECK(calls[at].status == WEIVEL_STATUS_OK);
    }
    CHECK(await_shop(&stood.shop, &stood.shop.released, 1));
    CHECK(stood.shop.released_while_wound == 0);
    CHECK(kept_handles(&stood) == 0);
    take_down(&stood);
}

static void check_a_release_waits_for_calls_with_the_handle(void) {
    check_release_waits(WIND_ALONE);
}

static void check_a_release_waits_for_calls_with_the_handle_in_a_struct(void) {
    check_release_waits(WIND_IN_A_STRUCT);
}

static void check_a_release_waits_for_calls_with_the_handle_in_an_array(void) {
    check_release_waits(WIND_IN_AN_ARRAY);
}

/** The release of one spool passes a call that runs with another. */
static void check_a_release_waits_for_no_call_with_another_handle(void) {
    standing stood;
    listener quiet = quiet_listener();
    winding call;
    started_thread thread;
    spool *other;
    CHECK(stand(&stood, NULL));
    call.stood = &stood;
    call.way = WIND_ALONE;
    call.wound = opened_spool(&stood, &quiet);
    other = opened_spool(&stood, &quiet);
    CHECK(thread_start(&thread, wind_on_thread, &call));
    CHECK(await_shop(&stood.shop, &stood.shop.entered, 1));
    release_across(&stood, other);
    CHECK(await_shop(&stood.shop, &stood.shop.released, 1));
    let_out(&stood.shop, 1);
    thread_join(&thread);
    release_across(&stood, call.wound);
    CHECK(await_shop(&stood.shop, &stood.shop.released, 2));
    take_down(&stood);
}

/** A call the exporter cannot decode past its handle leaves nothing counted that the release would wait for. */
static void check_a_call_refused_half_way_holds_no_handle(void) {
    standing stood;
    listener quiet = quiet_listener();
    listener told = quiet_listener();
    weivel_standard_wire_engine_bounds narrow;
    spool *opened;
    memset(&narrow, 0, sizeof narrow);
    narrow.size = (uint32_t)sizeof narrow;
    narrow.stand_ins = 1;
    CHECK(stand(&stood, &narrow));
    opened = opened_spool(&stood, &quiet);
    CHECK(stood.mirror->wind_telling(stood.mirror->context, opened, &told) == WEIVEL_STATUS_MALFORMED);
    release_across(&stood, opened);
    CHECK(await_shop(&stood.shop, &stood.shop.released, 1));
    CHECK(kept_handles(&stood) == 0);
    take_down(&stood);
}

/** A call no thread is free for leaves nothing counted either. */
static void check_a_call_without_a_thread_holds_no_handle(void) {
    standing stood;
    listener quiet = quiet_listener();
    spool *opened;
    pair_side *exporter;
    CHECK(stand(&stood, NULL));
    exporter = &stood.made.exporter;
    opened = opened_spool(&stood, &quiet);
    weivel_standard_lock_acquire(exporter->lock);
    exporter->ceiling = exporter->thread_count;
    weivel_standard_lock_release(exporter->lock);
    CHECK(stood.mirror->wind(stood.mirror->context, opened) == WEIVEL_STATUS_REFUSED);
    weivel_standard_lock_acquire(exporter->lock);
    exporter->ceiling = 0;
    weivel_standard_lock_release(exporter->lock);
    release_across(&stood, opened);
    CHECK(await_shop(&stood.shop, &stood.shop.released, 1));
    take_down(&stood);
}

/** The provider is not idle, so not unloaded, before the release that waits for its call ran. */
static void check_a_withdrawn_provider_is_idle_only_after_a_waiting_release(void) {
    standing stood;
    listener quiet = quiet_listener();
    winding call;
    started_thread thread;
    pair_side *exporter;
    CHECK(stand(&stood, NULL));
    exporter = &stood.made.exporter;
    call.stood = &stood;
    call.way = WIND_ALONE;
    call.wound = opened_spool(&stood, &quiet);
    CHECK(thread_start(&thread, wind_on_thread, &call));
    CHECK(await_shop(&stood.shop, &stood.shop.entered, 1));
    stood.made.importer.api->mark_thread(stood.made.importer.engine, 1);
    release_across(&stood, call.wound);
    stood.made.importer.api->mark_thread(stood.made.importer.engine, 0);
    CHECK(exporter->api->withdraw(exporter->engine, stood.provider_id) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    sleep_milliseconds(50);
    CHECK(pair_records(exporter, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_PROVIDER_IDLE) == 0);
    let_out(&stood.shop, 1);
    CHECK(pair_await_records(exporter, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_PROVIDER_IDLE, 1));
    CHECK(shop_value(&stood.shop, &stood.shop.released) == 1);
    thread_join(&thread);
    CHECK(stood.shop.released_while_wound == 0);
    take_down(&stood);
}

/** The connection drops while a release waits: the call ends first, then the one release. */
static void check_a_drop_releases_once_what_a_call_still_holds(void) {
    standing stood;
    listener quiet = quiet_listener();
    winding call;
    started_thread thread;
    CHECK(stand(&stood, NULL));
    call.stood = &stood;
    call.way = WIND_IN_A_STRUCT;
    call.wound = opened_spool(&stood, &quiet);
    CHECK(thread_start(&thread, wind_on_thread, &call));
    CHECK(await_shop(&stood.shop, &stood.shop.entered, 1));
    stood.made.importer.api->mark_thread(stood.made.importer.engine, 1);
    release_across(&stood, call.wound);
    stood.made.importer.api->mark_thread(stood.made.importer.engine, 0);
    sleep_milliseconds(50);
    pair_cut(&stood.made);
    thread_join(&thread);
    CHECK(shop_value(&stood.shop, &stood.shop.released) == 0);
    let_out(&stood.shop, 1);
    CHECK(await_shop(&stood.shop, &stood.shop.released, 1));
    CHECK(stood.shop.released_while_wound == 0);
    take_down(&stood);
}

typedef struct releasing_listener {
    standing *stood;
    spool *opened;
} releasing_listener;

static weivel_status release_while_told(void *context, uint64_t value) {
    releasing_listener *own = context;
    (void)value;
    release_across(own->stood, own->opened);
    return WEIVEL_STATUS_OK;
}

/** A callback of a call may release the handle that call was handed: waiting for the call there would never end. */
static void check_a_release_inside_the_call_with_the_handle_returns(void) {
    standing stood;
    listener quiet = quiet_listener();
    listener told = quiet_listener();
    releasing_listener own;
    CHECK(stand(&stood, NULL));
    own.stood = &stood;
    own.opened = opened_spool(&stood, &quiet);
    told.context = &own;
    told.hear = release_while_told;
    CHECK(stood.mirror->wind_telling(stood.mirror->context, own.opened, &told) == WEIVEL_STATUS_OK);
    CHECK(await_shop(&stood.shop, &stood.shop.released, 1));
    CHECK(stood.shop.released_while_wound == 0);
    take_down(&stood);
}

/** The host's pool stopped with the call in its queue: destroying the engine hands that pool nothing more. */
static void check_an_engine_destroyed_with_a_call_never_made_submits_no_release(void) {
    standing stood;
    listener quiet = quiet_listener();
    winding call;
    started_thread thread;
    pair_side *exporter;
    CHECK(stand(&stood, NULL));
    exporter = &stood.made.exporter;
    call.stood = &stood;
    call.way = WIND_IN_AN_ARRAY;
    call.wound = opened_spool(&stood, &quiet);
    weivel_standard_lock_acquire(exporter->lock);
    exporter->drops_runs = 1;
    weivel_standard_lock_release(exporter->lock);
    CHECK(thread_start(&thread, wind_on_thread, &call));
    CHECK(pair_await_dropped(exporter, 1));
    stood.made.importer.api->mark_thread(stood.made.importer.engine, 1);
    release_across(&stood, call.wound);
    stood.made.importer.api->mark_thread(stood.made.importer.engine, 0);
    CHECK(pair_await_held_back(exporter, 1));
    pair_cut(&stood.made);
    thread_join(&thread);
    CHECK(call.status == WEIVEL_STATUS_OUTCOME_UNKNOWN);
    pair_free(&stood.made);
    CHECK(stood.shop.entered == 0 && stood.shop.released == 0 && exporter->dropped_runs == 1);
    CHECK(exporter->calls_while_destroying == 0);
    free(stood.shop.last);
    weivel_standard_lock_destroy(stood.shop.lock);
}

int main(void) {
    RUN_CASE(check_a_release_waits_for_calls_with_the_handle);
    RUN_CASE(check_a_release_waits_for_calls_with_the_handle_in_a_struct);
    RUN_CASE(check_a_release_waits_for_calls_with_the_handle_in_an_array);
    RUN_CASE(check_a_release_waits_for_no_call_with_another_handle);
    RUN_CASE(check_a_call_refused_half_way_holds_no_handle);
    RUN_CASE(check_a_call_without_a_thread_holds_no_handle);
    RUN_CASE(check_a_withdrawn_provider_is_idle_only_after_a_waiting_release);
    RUN_CASE(check_a_drop_releases_once_what_a_call_still_holds);
    RUN_CASE(check_a_release_inside_the_call_with_the_handle_returns);
    RUN_CASE(check_an_engine_destroyed_with_a_call_never_made_submits_no_release);
    return check_summary("wire_served_handles_test");
}
