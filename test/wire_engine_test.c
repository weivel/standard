#include "check.h"
#include "test_threads.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "lock.h"
#include "weivel/wire_engine.h"
#include "wire_bytes.h"
#include "wire_engine_internal.h"
#include "wire/engine_pair.h"
#include "wire/kinds.h"
#include "wire/probe.h"

/* The probe's provider, in the exporting program. */

typedef struct probe_cursor {
    double position;
} probe_cursor;

static weivel_standard_lock *counter_lock;
static int live_cursors;

/** Adds to a counter the providers move on pool threads while the test reads it on its own. */
static void count_by(int *counter, int change) {
    weivel_standard_lock_acquire(counter_lock);
    *counter += change;
    weivel_standard_lock_release(counter_lock);
}

static int counted(int *counter) {
    int value;
    weivel_standard_lock_acquire(counter_lock);
    value = *counter;
    weivel_standard_lock_release(counter_lock);
    return value;
}

/** Waits up to ten seconds for a counter a pool thread moves to reach `value`; answers 1 once it did. */
static int await_counter(int *counter, int value) {
    time_t deadline = time(NULL) + 10;
    while (counted(counter) != value) {
        if (time(NULL) > deadline) {
            return 0;
        }
        sleep_milliseconds(1);
    }
    return 1;
}

static weivel_status probe_scalars(void *context, uint32_t flags, uint64_t big, int64_t delta, double ratio,
                                   size_t amount, uint32_t *inverted, uint64_t *doubled, int64_t *negated,
                                   double *half, size_t *grown) {
    (void)context;
    *inverted = ~flags;
    *doubled = big * 2;
    *negated = -delta;
    *half = ratio / 2;
    *grown = amount + 1;
    return WEIVEL_STATUS_OK;
}

static weivel_status probe_find(void *context, const char *key, const char *const *keys, size_t key_count,
                                const uint8_t *bytes, size_t length, const char **found,
                                weivel_standard_service_refusal *refusal) {
    (void)context;
    (void)bytes;
    (void)length;
    if (strcmp(key, "missing") == 0) {
        if (refusal != NULL) {
            refusal->detail = "no such key";
            refusal->fix = "ask for another";
        }
        return WEIVEL_STATUS_REFUSED;
    }
    *found = key_count > 1 ? keys[1] : "none";
    return WEIVEL_STATUS_OK;
}

static weivel_status probe_open(void *context, const char *label, probe_cursor **cursor,
                                weivel_standard_service_refusal *refusal) {
    (void)context;
    (void)label;
    (void)refusal;
    *cursor = calloc(1, sizeof **cursor);
    count_by(&live_cursors, 1);
    return *cursor == NULL ? WEIVEL_STATUS_OUT_OF_MEMORY : WEIVEL_STATUS_OK;
}

static weivel_status probe_step(void *context, probe_cursor *cursor, const probe_point *points, size_t point_count,
                                double *position) {
    size_t at;
    (void)context;
    for (at = 0; at < point_count; at++) {
        cursor->position += points[at].y;
    }
    *position = cursor->position;
    return WEIVEL_STATUS_OK;
}

static void probe_release_cursor(void *context, probe_cursor *cursor) {
    (void)context;
    free(cursor);
    count_by(&live_cursors, -1);
}

static void probe_release_nothing(void *context, void *answer) {
    (void)context;
    (void)answer;
}

static probe probe_provider(void) {
    probe made;
    memset(&made, 0, sizeof made);
    made.size = (uint32_t)sizeof made;
    made.find = probe_find;
    made.scalars = probe_scalars;
    made.open = probe_open;
    made.step = probe_step;
    made.release_reflection = (void (*)(void *, probe_reflection *))probe_release_nothing;
    made.release_tree = (void (*)(void *, weivel_standard_value_tree *))probe_release_nothing;
    made.release_outline = (void (*)(void *, probe_outline *))probe_release_nothing;
    made.release_cursor = probe_release_cursor;
    made.release_refusal = (void (*)(void *, weivel_standard_service_refusal *))probe_release_nothing;
    return made;
}

/* The listener-taking provider, in the exporting program. */

static const listener *subscribed;
static uint64_t heard_back_in_subscribe;
static guarded_flag visited;

static weivel_status takes_subscribe(void *context, uint64_t topic, const listener *heard) {
    (void)context;
    subscribed = heard;
    heard_back_in_subscribe = heard->hear(heard->context, topic) == WEIVEL_STATUS_OK ? topic : 0;
    return WEIVEL_STATUS_OK;
}

static const listener *visitor_kept;

static weivel_status takes_visit(void *context, uint64_t values, const listener *visitor) {
    uint64_t at;
    (void)context;
    visitor_kept = visitor;
    for (at = 0; at < values; at++) {
        if (visitor->hear(visitor->context, at) != WEIVEL_STATUS_OK) {
            return WEIVEL_STATUS_REFUSED;
        }
    }
    flag_set(&visited);
    return WEIVEL_STATUS_OK;
}

/* The importing program's listener. */

typedef struct heard_values {
    uint64_t total;
    uint32_t calls;
} heard_values;

static heard_values heard_by_importer;

static weivel_status listener_hear(void *context, uint64_t value) {
    heard_values *values = context;
    values->total += value;
    values->calls++;
    return WEIVEL_STATUS_OK;
}

static weivel_status listener_wake(void *context) {
    (void)context;
    return WEIVEL_STATUS_OK;
}

/* The exporting program's own listener, answered across and handed back. */

static uint64_t exported_heard;
static int loans_released;

static weivel_status exported_hear(void *context, uint64_t value) {
    (void)context;
    exported_heard += value;
    return WEIVEL_STATUS_OK;
}

static const listener EXPORTED_LISTENER = {(uint32_t)sizeof(listener), NULL, exported_hear, listener_wake};

static weivel_status answers_lend(void *context, const listener **lent) {
    (void)context;
    *lent = &EXPORTED_LISTENER;
    return WEIVEL_STATUS_OK;
}

static weivel_status carries_borrow(void *context, uint64_t amount, loan *answer) {
    (void)context;
    answer->lent = &EXPORTED_LISTENER;
    answer->amount = amount;
    return WEIVEL_STATUS_OK;
}

static void carries_release_loan(void *context, loan *answer) {
    (void)context;
    (void)answer;
    count_by(&loans_released, 1);
}

/* A provider that waits inside a call until the test lets it go. */

static guarded_flag blocked_entered;
static guarded_flag blocked_released;

static weivel_status blocking_subscribe(void *context, uint64_t topic, const listener *heard) {
    (void)context;
    (void)topic;
    (void)heard;
    flag_set(&blocked_entered);
    wait_for(&blocked_released);
    return WEIVEL_STATUS_OK;
}

typedef struct subscribing {
    const takes_definition *mirror;
    const listener *heard;
    weivel_status status;
} subscribing;

static void subscribe_on_thread(void *argument) {
    subscribing *call = argument;
    call->status = call->mirror->subscribe(call->mirror->context, 1, call->heard);
}

/* Setting a pair up. */

/** What a pair's exporter provides. */
typedef struct provided {
    const char *capability;
    const weivel_standard_description *description;
    const void *definition;
    uint64_t id;
} provided;

static void add_providers(pair *made, provided *providers, size_t count) {
    const char *capabilities[4];
    weivel_standard_host_export planned;
    size_t at;
    made->importer.forgets = 1;
    capabilities[0] = NULL;
    for (at = 0; at < count; at++) {
        capabilities[at] = providers[at].capability;
        CHECK(made->exporter.api->contract(made->exporter.engine, providers[at].capability,
                                           providers[at].description, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        CHECK(made->importer.api->contract(made->importer.engine, providers[at].capability,
                                           providers[at].description, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    }
    memset(&planned, 0, sizeof planned);
    planned.capabilities = capabilities;
    planned.capability_count = count;
    CHECK(made->exporter.api->export_capabilities(made->exporter.engine, &planned, &made->exporter.export_id) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    if (count > 0) {
        weivel_standard_wire_engine_provider provider;
        const void *definitions[4];
        uint64_t id = 0;
        for (at = 0; at < count; at++) {
            definitions[at] = providers[at].definition;
        }
        memset(&provider, 0, sizeof provider);
        provider.size = (uint32_t)sizeof provider;
        provider.import_name = "fixture";
        provider.identity = "fixture.identity";
        provider.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE;
        provider.capabilities = capabilities;
        provider.definitions = definitions;
        provider.capability_count = count;
        CHECK(made->exporter.api->provide(made->exporter.engine, made->exporter.export_id, &provider, &id) ==
              WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        for (at = 0; at < count; at++) {
            providers[at].id = id;
        }
    }
}

static int stand_providers(pair *made, provided *providers, size_t count) {
    add_providers(made, providers, count);
    return pair_open(made, PAIR_SECRET, PAIR_SECRET);
}

static int stand_pair(pair *made, const char *capability, const weivel_standard_description *description,
                      const void *definition, uint64_t *provider_id) {
    provided one;
    one.capability = capability;
    one.description = description;
    one.definition = definition;
    one.id = 0;
    if (!pair_make(made, NULL) || !stand_providers(made, &one, 1)) {
        return 0;
    }
    *provider_id = one.id;
    return 1;
}

/** The stand-in for the mirror of `capability`, once the importer stood it. */
static const void *mirror_named(pair *made, const char *capability, uint32_t expected) {
    const void *definition = NULL;
    uint64_t mirror;
    if (!pair_await_records(&made->importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR, expected)) {
        return NULL;
    }
    mirror = pair_mirror_named(&made->importer, capability);
    if (mirror == 0) {
        return NULL;
    }
    made->importer.api->stand_in(made->importer.engine, mirror, &definition);
    return definition;
}

static const void *mirror_definition(pair *made) {
    const void *definition = NULL;
    if (!pair_await_records(&made->importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR, 1)) {
        return NULL;
    }
    made->importer.api->stand_in(made->importer.engine, made->importer.mirrors[0], &definition);
    return definition;
}

/* Tests. */

static void check_scalars_texts_and_handles_cross(void) {
    pair made;
    probe provider = probe_provider();
    uint64_t provider_id = 0;
    const probe *mirror;
    uint32_t inverted = 0;
    uint64_t doubled = 0;
    int64_t negated = 0;
    double half = 0;
    size_t grown = 0;
    const char *keys[2] = {"first", "second"};
    const char *found = NULL;
    weivel_standard_service_refusal refusal;
    probe_cursor *cursor = NULL;
    probe_point points[2] = {{"a", 1, 0.25}, {"b", 2, 0.5}};
    double position = 0;
    CHECK(stand_pair(&made, "probe", wire_probe_description(), &provider, &provider_id));
    mirror = mirror_definition(&made);
    CHECK(mirror != NULL);
    if (mirror != NULL) {
        CHECK(made.importer.api->is_stand_in(made.importer.engine, mirror) == 1);
        CHECK(mirror->scalars(mirror->context, 0x0F, 21, -5, 3.5, 9, &inverted, &doubled, &negated, &half, &grown) ==
              WEIVEL_STATUS_OK);
        CHECK(inverted == ~0x0Fu && doubled == 42 && negated == 5 && half == 1.75 && grown == 10);
        CHECK(mirror->find(mirror->context, "key", keys, 2, NULL, 0, &found, NULL) == WEIVEL_STATUS_OK);
        CHECK(found != NULL && strcmp(found, "second") == 0);
        memset(&refusal, 0, sizeof refusal);
        refusal.size = (uint32_t)sizeof refusal;
        CHECK(mirror->find(mirror->context, "missing", keys, 2, NULL, 0, &found, &refusal) == WEIVEL_STATUS_REFUSED);
        CHECK(refusal.detail != NULL && strcmp(refusal.detail, "no such key") == 0);
        mirror->release_refusal(mirror->context, &refusal);
        CHECK(mirror->open(mirror->context, "walk", &cursor, NULL) == WEIVEL_STATUS_OK && cursor != NULL);
        CHECK(mirror->step(mirror->context, cursor, points, 2, &position) == WEIVEL_STATUS_OK && position == 0.75);
        CHECK(mirror->step(mirror->context, cursor, points, 1, &position) == WEIVEL_STATUS_OK && position == 1.0);
        CHECK(counted(&live_cursors) == 1);
        mirror->release_cursor(mirror->context, cursor);
        CHECK(await_counter(&live_cursors, 0));
    }
    pair_free(&made);
}

static void check_a_listener_is_called_back_across(void) {
    pair made;
    takes_definition provider;
    listener local;
    listener visiting;
    uint64_t provider_id = 0;
    const takes_definition *mirror;
    memset(&provider, 0, sizeof provider);
    provider.size = (uint32_t)sizeof provider;
    provider.subscribe = takes_subscribe;
    provider.visit = takes_visit;
    memset(&local, 0, sizeof local);
    local.size = (uint32_t)sizeof local;
    local.context = &heard_by_importer;
    local.hear = listener_hear;
    local.wake = listener_wake;
    visiting = local;
    memset(&heard_by_importer, 0, sizeof heard_by_importer);
    flag_initialise(&visited);
    CHECK(stand_pair(&made, "takes", wire_takes_definition_description(), &provider, &provider_id));
    mirror = mirror_definition(&made);
    CHECK(mirror != NULL);
    if (mirror != NULL) {
        CHECK(mirror->subscribe(mirror->context, 7, &local) == WEIVEL_STATUS_OK);
        CHECK(heard_back_in_subscribe == 7 && heard_by_importer.total == 7 && heard_by_importer.calls == 1);
        CHECK(made.exporter.api->is_stand_in(made.exporter.engine, subscribed) == 1);
        CHECK(subscribed->hear(subscribed->context, 100) == WEIVEL_STATUS_OK);
        CHECK(heard_by_importer.total == 107 && heard_by_importer.calls == 2);
        CHECK(mirror->visit(mirror->context, 4, &visiting) == WEIVEL_STATUS_OK);
        CHECK(flag_read(&visited));
        CHECK(heard_by_importer.total == 113 && heard_by_importer.calls == 6);
        CHECK(visitor_kept != NULL && visitor_kept->hear(visitor_kept->context, 1) == WEIVEL_STATUS_REFUSED);
        CHECK(heard_by_importer.calls == 6);
    }
    pair_end(&made);
    CHECK(subscribed->hear(subscribed->context, 1) == WEIVEL_STATUS_REFUSED);
    pair_free(&made);
    flag_destroy(&visited);
}

static void check_a_withdrawn_provider_goes_idle_once_released(void) {
    pair made;
    probe provider = probe_provider();
    uint64_t provider_id = 0;
    const probe *mirror;
    probe_cursor *cursor = NULL;
    uint32_t inverted = 0;
    uint64_t doubled = 0;
    int64_t negated = 0;
    double half = 0;
    size_t grown = 0;
    CHECK(stand_pair(&made, "probe", wire_probe_description(), &provider, &provider_id));
    mirror = mirror_definition(&made);
    CHECK(mirror != NULL);
    if (mirror != NULL) {
        CHECK(mirror->open(mirror->context, "walk", &cursor, NULL) == WEIVEL_STATUS_OK);
        CHECK(made.exporter.api->withdraw(made.exporter.engine, provider_id) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        CHECK(pair_await_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_WITHDRAWN, 1));
        CHECK(pair_await_records(&made.exporter, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_PROVIDER_IDLE, 1));
        CHECK(made.exporter.idle_provider == provider_id);
        CHECK(counted(&live_cursors) == 0);
        CHECK(ENGINE_OF(made.importer.engine)->mirror_count == 0);
        CHECK(mirror->scalars(mirror->context, 1, 1, 1, 1, 1, &inverted, &doubled, &negated, &half, &grown) ==
              WEIVEL_STATUS_REFUSED);
    }
    pair_free(&made);
}

/** A side's field, read under its lock. */
static size_t side_count(pair_side *side, const size_t *field) {
    size_t value;
    weivel_standard_lock_acquire(side->lock);
    value = *field;
    weivel_standard_lock_release(side->lock);
    return value;
}

/**
 * A provider of two capabilities stands one mirror carrying both, its list is told read with one provider, and a call
 * through the second capability's stand-in crosses.
 */
static void check_a_provider_of_two_capabilities_stands_one_mirror(void) {
    pair made;
    probe provider = probe_provider();
    provided both[2];
    const probe *again;
    uint32_t inverted = 0;
    uint64_t doubled = 0;
    int64_t negated = 0;
    double half = 0;
    size_t grown = 0;
    both[0].capability = "probe";
    both[0].description = wire_probe_description();
    both[0].definition = &provider;
    both[0].id = 0;
    both[1] = both[0];
    both[1].capability = "probe.again";
    CHECK(pair_make(&made, NULL) && stand_providers(&made, both, 2));
    again = mirror_named(&made, "probe.again", 1);
    CHECK(pair_await_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LISTED, 1));
    CHECK(pair_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR) == 1);
    CHECK(side_count(&made.importer, &made.importer.mirror_group_count) == 1);
    CHECK(side_count(&made.importer, &made.importer.mirror_count) == 2);
    CHECK(made.importer.listed_providers == 1);
    CHECK(again != NULL);
    if (again != NULL) {
        CHECK(again->scalars(again->context, 1, 4, 7, 9.0, 2, &inverted, &doubled, &negated, &half, &grown) ==
              WEIVEL_STATUS_OK);
        CHECK(doubled == 8);
    }
    pair_free(&made);
}

/** An empty list is told read with no provider, so a host waits for that record and never for a time. */
static void check_an_empty_list_is_listed(void) {
    pair made;
    CHECK(pair_make(&made, NULL) && stand_providers(&made, NULL, 0));
    CHECK(pair_await_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LISTED, 1));
    CHECK(pair_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR) == 0);
    CHECK(made.importer.listed_providers == 0);
    pair_free(&made);
}

/** A mirror reported refused is forgotten: a call through its stand-in answers REFUSED at once and never crosses. */
static void check_a_refused_mirror_is_never_called(void) {
    pair made;
    probe provider = probe_provider();
    provided one;
    const probe *refused;
    uint32_t inverted = 0;
    uint64_t doubled = 0;
    int64_t negated = 0;
    double half = 0;
    size_t grown = 0;
    one.capability = "probe";
    one.description = wire_probe_description();
    one.definition = &provider;
    one.id = 0;
    CHECK(pair_make(&made, NULL));
    made.importer.mirror_outcome = WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_REFUSED;
    CHECK(stand_providers(&made, &one, 1));
    CHECK(pair_await_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LISTED, 1));
    weivel_standard_lock_acquire(made.importer.lock);
    refused = made.importer.stand_ins[0];
    weivel_standard_lock_release(made.importer.lock);
    CHECK(refused != NULL);
    if (refused != NULL) {
        CHECK(refused->scalars(refused->context, 1, 4, 7, 9.0, 2, &inverted, &doubled, &negated, &half, &grown) ==
              WEIVEL_STATUS_REFUSED);
        CHECK(doubled == 0);
    }
    pair_free(&made);
}

/** An export takes one provider per import name and identity, so an importer stands one mirror for it. */
static void check_a_second_provider_of_one_name_is_refused(void) {
    pair made;
    probe provider = probe_provider();
    uint64_t provider_id = 0;
    uint64_t second = 0;
    weivel_standard_wire_engine_provider again;
    CHECK(stand_pair(&made, "probe", wire_probe_description(), &provider, &provider_id));
    memset(&again, 0, sizeof again);
    again.size = (uint32_t)sizeof again;
    again.capability = "probe";
    again.import_name = "fixture";
    again.identity = "fixture.identity";
    again.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE;
    again.definition = &provider;
    CHECK(made.exporter.api->provide(made.exporter.engine, made.exporter.export_id, &again, &second) ==
          WEIVEL_STANDARD_WIRE_ENGINE_REFUSED);
    pair_free(&made);
}

static void check_a_wrong_secret_is_refused(void) {
    pair made;
    probe provider = probe_provider();
    uint64_t provider_id = 0;
    uint8_t other[32];
    memset(other, 9, sizeof other);
    if (!pair_make(&made, NULL)) {
        CHECK(0);
        return;
    }
    {
        const char *capabilities[1] = {"probe"};
        weivel_standard_host_export planned;
        weivel_standard_wire_engine_provider described;
        memset(&planned, 0, sizeof planned);
        planned.capabilities = capabilities;
        planned.capability_count = 1;
        made.exporter.api->contract(made.exporter.engine, "probe", wire_probe_description(), NULL);
        made.exporter.api->export_capabilities(made.exporter.engine, &planned, &made.exporter.export_id);
        memset(&described, 0, sizeof described);
        described.size = (uint32_t)sizeof described;
        described.capability = "probe";
        described.import_name = "fixture";
        described.identity = "fixture.identity";
        described.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE;
        described.definition = &provider;
        made.exporter.api->provide(made.exporter.engine, made.exporter.export_id, &described, &provider_id);
    }
    CHECK(pair_open(&made, PAIR_SECRET, other));
    CHECK(pair_await_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ENDED, 1));
    CHECK(pair_await_records(&made.exporter, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ENDED, 1));
    CHECK(pair_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_CONNECTED) == 0);
    CHECK(pair_records(&made.exporter, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_CONNECTED) == 0);
    CHECK(made.importer.ended_why == WEIVEL_STANDARD_WIRE_ENGINE_WHY_HANDSHAKE);
    CHECK(strstr(made.importer.ended_detail, "could not prove the session's secret") != NULL);
    pair_free(&made);
}

static size_t sink(void *context, const uint8_t *bytes, size_t length) {
    (void)context;
    (void)bytes;
    return length;
}

static weivel_standard_wire_engine_outcome open_with_nonce(pair *made, const uint8_t *nonce) {
    weivel_standard_wire_engine_opening opening;
    uint64_t connection = 0;
    memset(&opening, 0, sizeof opening);
    opening.size = (uint32_t)sizeof opening;
    opening.role = WEIVEL_STANDARD_WIRE_ENGINE_ROLE_ACCEPTED;
    opening.secret = PAIR_SECRET;
    opening.secret_length = 32;
    opening.nonce = nonce;
    opening.try_write = sink;
    return made->exporter.api->open(made->exporter.engine, &opening, &connection);
}

static void check_nonces_are_refused_when_zero_or_repeated(void) {
    pair made;
    uint8_t zero[32];
    uint8_t nonce[32];
    if (!pair_make(&made, NULL)) {
        CHECK(0);
        return;
    }
    memset(zero, 0, sizeof zero);
    memset(nonce, 0x5A, sizeof nonce);
    CHECK(open_with_nonce(&made, zero) == WEIVEL_STANDARD_WIRE_ENGINE_REFUSED);
    CHECK(open_with_nonce(&made, nonce) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(open_with_nonce(&made, nonce) == WEIVEL_STANDARD_WIRE_ENGINE_REFUSED);
    made.exporter.api->end(made.exporter.engine, 0, 0, NULL);
    {
        uint64_t connection;
        for (connection = 1; connection < 64; connection++) {
            made.exporter.api->end(made.exporter.engine, connection, 0, NULL);
        }
    }
    pair_free(&made);
    CHECK(weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION + 1) == NULL);
}

static listener local_listener(void) {
    listener local;
    memset(&local, 0, sizeof local);
    local.size = (uint32_t)sizeof local;
    local.context = &heard_by_importer;
    local.hear = listener_hear;
    local.wake = listener_wake;
    return local;
}

static void check_an_answered_definition_is_called_and_handed_back(void) {
    pair made;
    takes_definition takes;
    answers_definition answers;
    provided providers[2];
    const takes_definition *taking;
    const answers_definition *answering;
    const listener *lent = NULL;
    memset(&takes, 0, sizeof takes);
    takes.size = (uint32_t)sizeof takes;
    takes.subscribe = takes_subscribe;
    takes.visit = takes_visit;
    memset(&answers, 0, sizeof answers);
    answers.size = (uint32_t)sizeof answers;
    answers.lend = answers_lend;
    providers[0].capability = "takes";
    providers[0].description = wire_takes_definition_description();
    providers[0].definition = &takes;
    providers[1].capability = "answers";
    providers[1].description = wire_answers_definition_description();
    providers[1].definition = &answers;
    exported_heard = 0;
    subscribed = NULL;
    CHECK(pair_make(&made, NULL) && stand_providers(&made, providers, 2));
    taking = mirror_named(&made, "takes", 1);
    answering = mirror_named(&made, "answers", 1);
    CHECK(taking != NULL && answering != NULL);
    if (taking != NULL && answering != NULL) {
        CHECK(answering->lend(answering->context, &lent) == WEIVEL_STATUS_OK && lent != NULL);
        CHECK(lent != &EXPORTED_LISTENER && made.importer.api->is_stand_in(made.importer.engine, lent) == 1);
        CHECK(lent->hear(lent->context, 5) == WEIVEL_STATUS_OK && exported_heard == 5);
        CHECK(taking->subscribe(taking->context, 2, lent) == WEIVEL_STATUS_OK);
        CHECK(subscribed == &EXPORTED_LISTENER);
        CHECK(exported_heard == 7);
    }
    pair_free(&made);
}

static void check_a_held_answer_releases_its_definition_across(void) {
    pair made;
    carries_definition carries;
    const carries_definition *mirror;
    uint64_t provider_id = 0;
    loan answer;
    memset(&carries, 0, sizeof carries);
    carries.size = (uint32_t)sizeof carries;
    carries.borrow = carries_borrow;
    carries.release_loan = carries_release_loan;
    exported_heard = 0;
    count_by(&loans_released, -counted(&loans_released));
    CHECK(stand_pair(&made, "carries", wire_carries_definition_description(), &carries, &provider_id));
    mirror = mirror_definition(&made);
    CHECK(mirror != NULL);
    if (mirror != NULL) {
        const listener *lent;
        memset(&answer, 0, sizeof answer);
        answer.size = (uint32_t)sizeof answer;
        CHECK(mirror->borrow(mirror->context, 9, &answer) == WEIVEL_STATUS_OK);
        CHECK(answer.amount == 9 && answer.lent != NULL);
        lent = answer.lent;
        CHECK(lent->hear(lent->context, 3) == WEIVEL_STATUS_OK && exported_heard == 3);
        CHECK(counted(&loans_released) == 0);
        mirror->release_loan(mirror->context, &answer);
        CHECK(await_counter(&loans_released, 1));
        CHECK(lent->hear(lent->context, 3) == WEIVEL_STATUS_REFUSED && exported_heard == 3);
    }
    pair_free(&made);
}

/** Holds a served call's thread once its answer left, until the peer released what it answered. */
static void await_the_release_after_the_answer(struct engine *engine, int point) {
    (void)engine;
    if (point == ENGINE_PAUSE_ANSWER_SENT) {
        CHECK(await_counter(&loans_released, 1));
    }
}

/**
 * The peer releases a held answer while the thread that served it is still after sending it: the release frees the
 * held entry, and the serving thread still tells the answer it keeps from one it releases, so the loan is released
 * once, never read through the freed entry.
 */
static void check_a_held_answer_released_while_its_sender_finishes_is_released_once(void) {
    pair made;
    carries_definition carries;
    const carries_definition *mirror;
    uint64_t provider_id = 0;
    loan answer;
    memset(&carries, 0, sizeof carries);
    carries.size = (uint32_t)sizeof carries;
    carries.borrow = carries_borrow;
    carries.release_loan = carries_release_loan;
    count_by(&loans_released, -counted(&loans_released));
    CHECK(stand_pair(&made, "carries", wire_carries_definition_description(), &carries, &provider_id));
    mirror = mirror_definition(&made);
    CHECK(mirror != NULL);
    if (mirror != NULL) {
        memset(&answer, 0, sizeof answer);
        answer.size = (uint32_t)sizeof answer;
        engine_pause_at = await_the_release_after_the_answer;
        CHECK(mirror->borrow(mirror->context, 9, &answer) == WEIVEL_STATUS_OK);
        mirror->release_loan(mirror->context, &answer);
        CHECK(await_counter(&loans_released, 1));
        pair_end(&made);
        engine_pause_at = NULL;
        CHECK(counted(&loans_released) == 1);
    }
    pair_free(&made);
}

static void check_a_drop_fails_the_call_waiting_on_it(void) {
    pair made;
    takes_definition takes;
    listener local = local_listener();
    uint64_t provider_id = 0;
    started_thread caller;
    subscribing call;
    memset(&takes, 0, sizeof takes);
    takes.size = (uint32_t)sizeof takes;
    takes.subscribe = blocking_subscribe;
    takes.visit = takes_visit;
    flag_initialise(&blocked_entered);
    flag_initialise(&blocked_released);
    CHECK(stand_pair(&made, "takes", wire_takes_definition_description(), &takes, &provider_id));
    call.mirror = mirror_definition(&made);
    call.heard = &local;
    call.status = WEIVEL_STATUS_OK;
    CHECK(call.mirror != NULL);
    if (call.mirror != NULL && thread_start(&caller, subscribe_on_thread, &call)) {
        CHECK(wait_for(&blocked_entered));
        pair_cut(&made);
        CHECK(pair_await_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ENDED, 1));
        thread_join(&caller);
        CHECK(call.status == WEIVEL_STATUS_OUTCOME_UNKNOWN);
        CHECK(pair_records(&made.exporter, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ENDED) == 0);
        flag_set(&blocked_released);
        CHECK(pair_await_records(&made.exporter, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ENDED, 1));
    }
    flag_set(&blocked_released);
    pair_free(&made);
    flag_destroy(&blocked_entered);
    flag_destroy(&blocked_released);
}

static void check_a_call_past_the_served_cap_is_refused(void) {
    pair made;
    weivel_standard_wire_engine_bounds narrow;
    takes_definition takes;
    provided one;
    listener local = local_listener();
    started_thread caller;
    subscribing first;
    subscribing second;
    memset(&narrow, 0, sizeof narrow);
    narrow.size = (uint32_t)sizeof narrow;
    narrow.blocking_per_connection = 1;
    memset(&takes, 0, sizeof takes);
    takes.size = (uint32_t)sizeof takes;
    takes.subscribe = blocking_subscribe;
    takes.visit = takes_visit;
    flag_initialise(&blocked_entered);
    flag_initialise(&blocked_released);
    one.capability = "takes";
    one.description = wire_takes_definition_description();
    one.definition = &takes;
    CHECK(pair_make_bounded(&made, &narrow, NULL) && stand_providers(&made, &one, 1));
    first.mirror = mirror_definition(&made);
    first.heard = &local;
    second = first;
    if (first.mirror != NULL && thread_start(&caller, subscribe_on_thread, &first)) {
        CHECK(wait_for(&blocked_entered));
        subscribe_on_thread(&second);
        CHECK(second.status == WEIVEL_STATUS_REFUSED);
        flag_set(&blocked_released);
        thread_join(&caller);
        CHECK(first.status == WEIVEL_STATUS_OK);
    }
    flag_set(&blocked_released);
    pair_free(&made);
    flag_destroy(&blocked_entered);
    flag_destroy(&blocked_released);
}

static void check_a_provider_added_while_connected_is_mirrored(void) {
    pair made;
    probe provider = probe_provider();
    uint64_t provider_id = 0;
    uint64_t added = 0;
    weivel_standard_wire_engine_provider second;
    CHECK(stand_pair(&made, "probe", wire_probe_description(), &provider, &provider_id));
    CHECK(pair_await_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR, 1));
    memset(&second, 0, sizeof second);
    second.size = (uint32_t)sizeof second;
    second.capability = "probe";
    second.import_name = "second";
    second.identity = "second.identity";
    second.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE;
    second.definition = &provider;
    CHECK(made.exporter.api->provide(made.exporter.engine, made.exporter.export_id, &second, &added) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(pair_await_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR, 2));
    pair_free(&made);
}

/** What changes at the exporter while a new connection's first list is gathered and not yet sent. */
static struct {
    pair *made;
    weivel_standard_wire_engine_provider added;
    uint64_t withdrawn;
    int changes;
} at_the_first_list;

static void change_once_at_the_first_list(struct engine *engine, int point) {
    const weivel_standard_wire_engine_functions *api = at_the_first_list.made->exporter.api;
    weivel_standard_wire_engine *exporter = at_the_first_list.made->exporter.engine;
    uint64_t id = 0;
    (void)engine;
    if (point != ENGINE_PAUSE_LIST_GATHERED || at_the_first_list.changes == 0) {
        return;
    }
    at_the_first_list.changes = 0;
    if (at_the_first_list.withdrawn != 0) {
        CHECK(api->withdraw(exporter, at_the_first_list.withdrawn) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        return;
    }
    CHECK(api->provide(exporter, at_the_first_list.made->exporter.export_id, &at_the_first_list.added, &id) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
}

/** Stands a pair of one provider with the change made while its connection's first list is on its way. */
static void change_at_the_first_list(pair *made, const probe *provider, uint64_t *provider_id, int withdraws) {
    provided one;
    memset(&at_the_first_list, 0, sizeof at_the_first_list);
    at_the_first_list.made = made;
    at_the_first_list.changes = 1;
    at_the_first_list.added.size = (uint32_t)sizeof at_the_first_list.added;
    at_the_first_list.added.capability = "probe";
    at_the_first_list.added.import_name = "second";
    at_the_first_list.added.identity = "second.identity";
    at_the_first_list.added.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE;
    at_the_first_list.added.definition = provider;
    one.capability = "probe";
    one.description = wire_probe_description();
    one.definition = provider;
    one.id = 0;
    CHECK(pair_make(made, NULL));
    add_providers(made, &one, 1);
    *provider_id = one.id;
    at_the_first_list.withdrawn = withdraws ? one.id : 0;
    engine_pause_at = change_once_at_the_first_list;
    CHECK(pair_open(made, PAIR_SECRET, PAIR_SECRET));
    CHECK(pair_await_records(&made->importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LISTED, 1));
    engine_pause_at = NULL;
}

/** Its update never overtakes the list, which would end the connection, and it is never left out of both. */
static void check_a_provider_added_before_the_first_list_is_sent_is_mirrored(void) {
    pair made;
    probe provider = probe_provider();
    uint64_t provider_id = 0;
    change_at_the_first_list(&made, &provider, &provider_id, 0);
    CHECK(pair_await_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR, 2));
    CHECK(pair_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ENDED) == 0);
    pair_free(&made);
}

/** Listed all the same, it would stand at the importer for good: its withdrawal was told before it was listed. */
static void check_a_provider_withdrawn_before_the_first_list_is_sent_is_not_listed(void) {
    pair made;
    probe provider = probe_provider();
    uint64_t provider_id = 0;
    change_at_the_first_list(&made, &provider, &provider_id, 1);
    CHECK(made.importer.listed_providers == 0);
    CHECK(pair_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR) == 0);
    CHECK(pair_await_records(&made.exporter, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_PROVIDER_IDLE, 1));
    CHECK(made.exporter.idle_provider == provider_id);
    pair_free(&made);
}

/** The engine keeps every withdrawn provider until it is destroyed, so they must take no room in a list. */
static void check_withdrawn_providers_take_no_room_in_the_first_list(void) {
    enum { MORE_THAN_A_LIST_HOLDS = 1025 };
    const weivel_standard_wire_engine_functions *api;
    pair made;
    probe provider = probe_provider();
    weivel_standard_wire_engine_provider brief = {0};
    provided one = {0};
    int at;
    one.capability = "probe";
    one.description = wire_probe_description();
    one.definition = &provider;
    CHECK(pair_make(&made, NULL));
    api = made.exporter.api;
    add_providers(&made, &one, 1);
    CHECK(api->withdraw(made.exporter.engine, one.id) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    brief.size = (uint32_t)sizeof brief;
    brief.capability = "probe";
    brief.import_name = "second";
    brief.identity = "second.identity";
    brief.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE;
    brief.definition = &provider;
    for (at = 0; at < MORE_THAN_A_LIST_HOLDS; at++) {
        uint64_t id = 0;
        CHECK(api->provide(made.exporter.engine, made.exporter.export_id, &brief, &id) ==
              WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        if (at + 1 < MORE_THAN_A_LIST_HOLDS) {
            CHECK(api->withdraw(made.exporter.engine, id) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        }
    }
    CHECK(pair_open(&made, PAIR_SECRET, PAIR_SECRET));
    CHECK(pair_await_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LISTED, 1));
    CHECK(made.importer.listed_providers == 1);
    pair_free(&made);
}

static void check_a_withdrawal_past_its_deadline_ends_the_holder(void) {
    pair made;
    probe provider = probe_provider();
    uint64_t provider_id = 0;
    CHECK(stand_pair(&made, "probe", wire_probe_description(), &provider, &provider_id));
    made.importer.forgets = 0;
    CHECK(pair_await_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR, 1));
    CHECK(made.exporter.api->withdraw(made.exporter.engine, provider_id) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(pair_await_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_WITHDRAWN, 1));
    made.exporter.api->advance(made.exporter.engine, 29999, NULL);
    CHECK(pair_records(&made.exporter, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_PROVIDER_IDLE) == 0);
    made.exporter.api->advance(made.exporter.engine, 30000, NULL);
    CHECK(pair_await_records(&made.exporter, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ENDED, 1));
    CHECK(made.exporter.ended_why == WEIVEL_STANDARD_WIRE_ENGINE_WHY_DEADLINE);
    CHECK(pair_await_records(&made.exporter, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_PROVIDER_IDLE, 1));
    pair_free(&made);
}

/** Bytes one engine wrote, which the test hands the other itself, so nothing drains its records meanwhile. */
typedef struct held_bytes {
    uint8_t bytes[65536];
    size_t length;
} held_bytes;

static size_t hold_bytes(void *context, const uint8_t *bytes, size_t length) {
    held_bytes *held = context;
    if (length > sizeof held->bytes - held->length) {
        return 0;
    }
    memcpy(held->bytes + held->length, bytes, length);
    held->length += length;
    return length;
}

static int refuse_runs(void *context, uint64_t run, uint32_t blocking) {
    (void)context;
    (void)run;
    (void)blocking;
    return 0;
}

static weivel_standard_wire_engine *bare_engine(const weivel_standard_wire_engine_functions *api,
                                                const weivel_standard_wire_engine_bounds *bounds) {
    weivel_standard_wire_engine_options options;
    weivel_standard_wire_engine *engine = NULL;
    memset(&options, 0, sizeof options);
    options.size = (uint32_t)sizeof options;
    options.version = WEIVEL_STANDARD_WIRE_ENGINE_VERSION;
    options.bounds = bounds;
    options.submit = refuse_runs;
    api->create(&options, &engine);
    return engine;
}

/**
 * Entering no SERVE, or one that was never handed out or is answered, leaves the thread's cause as it was, and leaving
 * hands back the cause it had before.
 */
static void check_entering_no_serve_leaves_the_thread_its_cause(void) {
    const weivel_standard_wire_engine_functions *api =
        weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    weivel_standard_wire_engine *engine = bare_engine(api, NULL);
    uint64_t previous = 0;
    engine_set_thread_cause(77);
    CHECK(api->enter_serve(engine, 0, &previous) == WEIVEL_STANDARD_WIRE_ENGINE_NONE && previous == 77);
    CHECK(engine_thread_cause() == 77);
    CHECK(api->enter_serve(engine, 12345, &previous) == WEIVEL_STANDARD_WIRE_ENGINE_NONE && previous == 77);
    CHECK(engine_thread_cause() == 77);
    CHECK(api->leave_serve(engine, previous) == WEIVEL_STANDARD_WIRE_ENGINE_DONE && engine_thread_cause() == 77);
    CHECK(api->enter_serve(engine, 0, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED);
    CHECK(api->leave_serve(NULL, 0) == WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED);
    engine_set_thread_cause(0);
    api->destroy(engine);
}

/** The version that reshaped the staged `call`, the oldest a binding may be built at. */
#define CALL_RESHAPED_VERSION 11u

/** A binding built before the staged `call` took the SERVE it is made within is served no table and no engine. */
static void check_a_binding_older_than_the_staged_call_is_refused(void) {
    const weivel_standard_wire_engine_functions *api =
        weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    weivel_standard_wire_engine_options options;
    weivel_standard_wire_engine *engine = NULL;
    CHECK(weivel_standard_wire_engine_api(CALL_RESHAPED_VERSION - 1) == NULL);
    CHECK(weivel_standard_wire_engine_api(CALL_RESHAPED_VERSION) != NULL);
    memset(&options, 0, sizeof options);
    options.size = (uint32_t)sizeof options;
    options.version = CALL_RESHAPED_VERSION - 1;
    options.submit = refuse_runs;
    CHECK(api->create(&options, &engine) == WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED && engine == NULL);
}

static uint64_t open_bare(const weivel_standard_wire_engine_functions *api, weivel_standard_wire_engine *engine,
                          uint32_t role, uint64_t export_id, uint8_t seed, held_bytes *written) {
    weivel_standard_wire_engine_opening opening;
    uint8_t nonce[32];
    uint64_t connection = 0;
    memset(nonce, seed, sizeof nonce);
    memset(&opening, 0, sizeof opening);
    opening.size = (uint32_t)sizeof opening;
    opening.role = role;
    opening.export_id = export_id;
    opening.secret = PAIR_SECRET;
    opening.secret_length = 32;
    opening.nonce = nonce;
    opening.try_write = hold_bytes;
    opening.try_write_context = written;
    api->open(engine, &opening, &connection);
    return connection;
}

static weivel_standard_wire_engine_outcome hand_over(const weivel_standard_wire_engine_functions *api,
                                                     weivel_standard_wire_engine *engine, uint64_t connection,
                                                     held_bytes *written) {
    weivel_standard_wire_engine_outcome outcome =
        api->feed(engine, connection, written->bytes, written->length, NULL, NULL, NULL);
    written->length = 0;
    return outcome;
}

/** Drains every record, answering how many of `kind` came out and handing each of them to `take`, NULL for none. */
static uint32_t drain_taking(const weivel_standard_wire_engine_functions *api, weivel_standard_wire_engine *engine,
                             uint32_t kind, void (*take)(void *context, const uint8_t *record), void *context) {
    uint8_t out[16384];
    weivel_standard_wire_engine_area area;
    uint32_t count = 0;
    uint32_t pending = 0;
    uint32_t seen = 0;
    memset(&area, 0, sizeof area);
    area.size = (uint32_t)sizeof area;
    area.out = out;
    area.out_capacity = sizeof out;
    while (api->records(engine, &area, &count, &pending) == WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        size_t at = 0;
        while (at < area.out_length) {
            uint32_t record_kind;
            uint32_t length;
            memcpy(&record_kind, out + at, 4);
            memcpy(&length, out + at + 4, 4);
            seen += record_kind == kind;
            if (record_kind == kind && take != NULL) {
                take(context, out + at);
            }
            at += length;
        }
    }
    return seen;
}

static uint32_t drain_counting(const weivel_standard_wire_engine_functions *api, weivel_standard_wire_engine *engine,
                               uint32_t kind) {
    return drain_taking(api, engine, kind, NULL, NULL);
}

/* Another wire version. */

/** The last version whose programs read OUTCOME_UNKNOWN as REFUSED, so none may be talked to. */
#define LAST_VERSION_WITHOUT_AN_UNKNOWN_OUTCOME 4u

/** The ENDED records of both sides of a refused handshake that name each version. */
typedef struct named_versions {
    uint32_t naming_both;
} named_versions;

static void count_naming_both(void *context, const uint8_t *record) {
    named_versions *named = context;
    char detail[256] = "";
    char own[32];
    char other[32];
    uint32_t length = wire_get_u32(record + 20);
    memcpy(detail, record + 24, length < sizeof detail ? length : sizeof detail - 1);
    snprintf(own, sizeof own, "this program %u", (unsigned)WEIVEL_STANDARD_WIRE_VERSION);
    snprintf(other, sizeof other, "wire version %u", (unsigned)LAST_VERSION_WITHOUT_AN_UNKNOWN_OUTCOME);
    named->naming_both += wire_get_u32(record + 16) == WEIVEL_STANDARD_WIRE_ENGINE_WHY_HANDSHAKE &&
                          strstr(detail, own) != NULL && strstr(detail, other) != NULL;
}

#define STEP_AT WEIVEL_STANDARD_WIRE_HEADER_SIZE
#define STEP_CHALLENGE 1u
#define STEP_MISMATCH 5u
#define MISMATCH_OF_VERSION 1u

static uint32_t number_at(const held_bytes *held, size_t at) {
    CHECK(held->length >= at + 4);
    return wire_get_u32(held->bytes + at);
}

static void check_a_program_without_the_unknown_outcome_is_refused_at_the_first_frame(void) {
    const weivel_standard_wire_engine_functions *api =
        weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    weivel_standard_wire_engine *engine = bare_engine(api, NULL);
    named_versions named = {0};
    held_bytes *challenge = calloc(1, sizeof *challenge);
    held_bytes *answer = calloc(1, sizeof *answer);
    uint64_t connecting = open_bare(api, engine, WEIVEL_STANDARD_WIRE_ENGINE_ROLE_CONNECTED, 0, 0x33, challenge);
    uint64_t listening = open_bare(api, engine, WEIVEL_STANDARD_WIRE_ENGINE_ROLE_ACCEPTED, 0, 0x34, answer);
    CHECK(number_at(challenge, STEP_AT) == STEP_CHALLENGE);
    CHECK(number_at(challenge, STEP_AT + 4) == WEIVEL_STANDARD_WIRE_VERSION);
    wire_put_u32(challenge->bytes + STEP_AT + 4, LAST_VERSION_WITHOUT_AN_UNKNOWN_OUTCOME);
    CHECK(hand_over(api, engine, listening, challenge) == WEIVEL_STANDARD_WIRE_ENGINE_ENDED);
    CHECK(number_at(answer, STEP_AT) == STEP_MISMATCH && number_at(answer, STEP_AT + 4) == MISMATCH_OF_VERSION);
    CHECK(number_at(answer, STEP_AT + 8) == WEIVEL_STANDARD_WIRE_VERSION);
    wire_put_u32(answer->bytes + STEP_AT + 8, LAST_VERSION_WITHOUT_AN_UNKNOWN_OUTCOME);
    CHECK(hand_over(api, engine, connecting, answer) == WEIVEL_STANDARD_WIRE_ENGINE_ENDED);
    CHECK(drain_taking(api, engine, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ENDED, count_naming_both, &named) == 2);
    CHECK(named.naming_both == 2);
    api->destroy(engine);
    free(challenge);
    free(answer);
}

static void check_records_past_their_high_water_pause_and_resume(void) {
    const weivel_standard_wire_engine_functions *api =
        weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    weivel_standard_wire_engine_bounds low;
    weivel_standard_wire_engine *exporter;
    weivel_standard_wire_engine *importer;
    const char *capabilities[2] = {"probe", "probe2"};
    weivel_standard_host_export planned;
    weivel_standard_wire_engine_provider provider;
    probe definition = probe_provider();
    held_bytes *to_importer = calloc(1, sizeof *to_importer);
    held_bytes *to_exporter = calloc(1, sizeof *to_exporter);
    uint64_t export_id = 0;
    uint64_t provider_id = 0;
    uint64_t exporting;
    uint64_t importing;
    size_t at;
    memset(&low, 0, sizeof low);
    low.size = (uint32_t)sizeof low;
    low.records_high = 1;
    exporter = bare_engine(api, NULL);
    importer = bare_engine(api, &low);
    memset(&planned, 0, sizeof planned);
    planned.capabilities = capabilities;
    planned.capability_count = 2;
    for (at = 0; at < 2; at++) {
        api->contract(exporter, capabilities[at], wire_probe_description(), NULL);
        api->contract(importer, capabilities[at], wire_probe_description(), NULL);
    }
    api->export_capabilities(exporter, &planned, &export_id);
    for (at = 0; at < 2; at++) {
        memset(&provider, 0, sizeof provider);
        provider.size = (uint32_t)sizeof provider;
        provider.capability = capabilities[at];
        provider.import_name = "fixture";
        provider.identity = "fixture.identity";
        provider.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE;
        provider.definition = &definition;
        api->provide(exporter, export_id, &provider, &provider_id);
    }
    exporting = open_bare(api, exporter, WEIVEL_STANDARD_WIRE_ENGINE_ROLE_ACCEPTED, export_id, 0x31, to_importer);
    importing = open_bare(api, importer, WEIVEL_STANDARD_WIRE_ENGINE_ROLE_CONNECTED, 0, 0x32, to_exporter);
    hand_over(api, exporter, exporting, to_exporter);
    hand_over(api, importer, importing, to_importer);
    hand_over(api, exporter, exporting, to_exporter);
    CHECK(hand_over(api, importer, importing, to_importer) == WEIVEL_STANDARD_WIRE_ENGINE_PAUSE);
    CHECK(drain_counting(api, importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RESUME) == 1);
    api->end(importer, importing, 0, NULL);
    api->end(exporter, exporting, 0, NULL);
    api->destroy(importer);
    api->destroy(exporter);
    free(to_importer);
    free(to_exporter);
}

/* A connection's signal. */

/** What a connection's `signal` saw; `written` first, as `hold_bytes` takes the context the two share. */
typedef struct signalled {
    held_bytes written;
    weivel_standard_lock *lock;
    int outgoing;
    int resumes;
    int ended_drained;
    int after_ended;
    int holds_resume;
    int resume_entered;
} signalled;

static int signalled_read(signalled *seen, const int *field) {
    int value;
    weivel_standard_lock_acquire(seen->lock);
    value = *field;
    weivel_standard_lock_release(seen->lock);
    return value;
}

static void signalled_set(signalled *seen, int *field, int value) {
    weivel_standard_lock_acquire(seen->lock);
    *field = value;
    weivel_standard_lock_release(seen->lock);
}

/** Counts each signal, and holds a RESUME while `holds_resume` is set. */
static void count_signal(void *context, uint32_t kind) {
    signalled *seen = context;
    weivel_standard_lock_acquire(seen->lock);
    seen->outgoing += kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_OUTGOING;
    seen->resumes += kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RESUME;
    seen->after_ended += seen->ended_drained;
    if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RESUME) {
        seen->resume_entered = 1;
        while (seen->holds_resume) {
            weivel_standard_lock_release(seen->lock);
            sleep_milliseconds(1);
            weivel_standard_lock_acquire(seen->lock);
        }
    }
    weivel_standard_lock_release(seen->lock);
}

static uint64_t open_signalled(const weivel_standard_wire_engine_functions *api, weivel_standard_wire_engine *engine,
                               signalled *seen) {
    weivel_standard_wire_engine_opening opening;
    uint8_t nonce[32];
    uint64_t connection = 0;
    memset(nonce, 0x41, sizeof nonce);
    memset(&opening, 0, sizeof opening);
    opening.size = (uint32_t)sizeof opening;
    opening.role = WEIVEL_STANDARD_WIRE_ENGINE_ROLE_CONNECTED;
    opening.secret = PAIR_SECRET;
    opening.secret_length = 32;
    opening.nonce = nonce;
    opening.try_write = hold_bytes;
    opening.try_write_context = seen;
    opening.signal = count_signal;
    CHECK(api->open(engine, &opening, &connection) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    return connection;
}

static signalled *make_signalled(void) {
    signalled *seen = calloc(1, sizeof *seen);
    CHECK(seen != NULL);
    seen->lock = weivel_standard_lock_create();
    CHECK(seen->lock != NULL);
    return seen;
}

static void free_signalled(signalled *seen) {
    weivel_standard_lock_destroy(seen->lock);
    free(seen);
}

/**
 * The end signals OUTGOING once, and once its ENDED record was drained no signal reaches the host, whatever the engine
 * still tries to tell it, so the host may free what the signal's context names on ENDED.
 */
static void check_a_signal_never_follows_the_ended_record(void) {
    const weivel_standard_wire_engine_functions *api =
        weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    weivel_standard_wire_engine *engine = bare_engine(api, NULL);
    signalled *seen = make_signalled();
    uint64_t id = open_signalled(api, engine, seen);
    engine_connection *connection = engine_find_connection(ENGINE_OF(engine), id);
    CHECK(connection != NULL);
    CHECK(api->end(engine, id, 0, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(seen->outgoing == 1);
    CHECK(drain_counting(api, engine, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ENDED) == 1);
    signalled_set(seen, &seen->ended_drained, 1);
    engine_signal(ENGINE_OF(engine), connection, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RESUME);
    engine_signal(ENGINE_OF(engine), connection, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_OUTGOING);
    CHECK(seen->after_ended == 0 && seen->outgoing == 1 && seen->resumes == 0);
    CHECK(drain_counting(api, engine, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_OUTGOING) == 0);
    engine_connection_release(connection);
    api->destroy(engine);
    free_signalled(seen);
}

typedef struct resuming {
    weivel_standard_wire_engine *engine;
    engine_connection *connection;
} resuming;

static void signal_resume(void *argument) {
    resuming *signalling = argument;
    engine_signal(ENGINE_OF(signalling->engine), signalling->connection, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RESUME);
}

static int await_resume_entered(signalled *seen) {
    unsigned long long began = milliseconds_now();
    while (!signalled_read(seen, &seen->resume_entered) && milliseconds_now() - began < 10000u) {
        sleep_milliseconds(1);
    }
    return signalled_read(seen, &seen->resume_entered);
}

/**
 * A RESUME already running when the connection ends holds its ENDED record back until it returns; the end's own
 * OUTGOING still comes at once, so a RESUME may reach the host after it.
 */
static void check_the_ended_record_waits_for_a_running_signal(void) {
    const weivel_standard_wire_engine_functions *api =
        weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    weivel_standard_wire_engine *engine = bare_engine(api, NULL);
    signalled *seen = make_signalled();
    uint64_t id = open_signalled(api, engine, seen);
    resuming signalling;
    started_thread resumer;
    signalling.engine = engine;
    signalling.connection = engine_find_connection(ENGINE_OF(engine), id);
    CHECK(signalling.connection != NULL);
    seen->holds_resume = 1;
    CHECK(thread_start(&resumer, signal_resume, &signalling));
    CHECK(await_resume_entered(seen));
    CHECK(api->end(engine, id, 0, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(signalled_read(seen, &seen->outgoing) == 1);
    CHECK(drain_counting(api, engine, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ENDED) == 0);
    signalled_set(seen, &seen->holds_resume, 0);
    thread_join(&resumer);
    CHECK(drain_counting(api, engine, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ENDED) == 1);
    engine_connection_release(signalling.connection);
    api->destroy(engine);
    free_signalled(seen);
}

static void check_stand_ins_past_their_bound_refuse_the_part(void) {
    pair made;
    weivel_standard_wire_engine_bounds narrow;
    takes_definition takes;
    provided one;
    listener first = local_listener();
    listener second = local_listener();
    const takes_definition *mirror;
    memset(&narrow, 0, sizeof narrow);
    narrow.size = (uint32_t)sizeof narrow;
    narrow.stand_ins = 1;
    memset(&takes, 0, sizeof takes);
    takes.size = (uint32_t)sizeof takes;
    takes.subscribe = takes_subscribe;
    takes.visit = takes_visit;
    one.capability = "takes";
    one.description = wire_takes_definition_description();
    one.definition = &takes;
    CHECK(pair_make_bounded(&made, &narrow, NULL) && stand_providers(&made, &one, 1));
    mirror = mirror_definition(&made);
    CHECK(mirror != NULL);
    if (mirror != NULL) {
        CHECK(mirror->subscribe(mirror->context, 1, &first) == WEIVEL_STATUS_OK);
        CHECK(mirror->subscribe(mirror->context, 1, &second) != WEIVEL_STATUS_OK);
        CHECK(mirror->subscribe(mirror->context, 1, &first) == WEIVEL_STATUS_OK);
    }
    pair_free(&made);
}

static void check_entries_past_their_bound_refuse_the_call_locally(void) {
    pair made;
    weivel_standard_wire_engine_bounds narrow;
    takes_definition takes;
    provided one;
    listener first = local_listener();
    listener second = local_listener();
    const takes_definition *mirror;
    memset(&narrow, 0, sizeof narrow);
    narrow.size = (uint32_t)sizeof narrow;
    narrow.entries = 1;
    memset(&takes, 0, sizeof takes);
    takes.size = (uint32_t)sizeof takes;
    takes.subscribe = takes_subscribe;
    takes.visit = takes_visit;
    one.capability = "takes";
    one.description = wire_takes_definition_description();
    one.definition = &takes;
    CHECK(pair_make_bounded(&made, NULL, &narrow) && stand_providers(&made, &one, 1));
    mirror = mirror_definition(&made);
    CHECK(mirror != NULL);
    if (mirror != NULL) {
        CHECK(mirror->subscribe(mirror->context, 1, &first) == WEIVEL_STATUS_OK);
        CHECK(mirror->subscribe(mirror->context, 1, &second) == WEIVEL_STATUS_REFUSED);
    }
    pair_free(&made);
}

/* A provider holding a listener for as long as the subscription it answered. */

struct subscription {
    const listener *heard;
};

static int subscriptions_released;

static weivel_status subscriptions_subscribe(void *context, const listener *heard, subscription **answered) {
    (void)context;
    *answered = calloc(1, sizeof **answered);
    if (*answered == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    (*answered)->heard = heard;
    return WEIVEL_STATUS_OK;
}

static void subscriptions_release(void *context, subscription *answered) {
    (void)context;
    sleep_milliseconds(50);
    free(answered);
    count_by(&subscriptions_released, 1);
}

static void check_a_release_returns_once_what_its_call_lent_is_released(void) {
    pair made;
    subscriptions provider;
    listener local = local_listener();
    uint64_t provider_id = 0;
    const subscriptions *mirror;
    subscription *answered = NULL;
    memset(&provider, 0, sizeof provider);
    provider.size = (uint32_t)sizeof provider;
    provider.subscribe = subscriptions_subscribe;
    provider.release_subscription = subscriptions_release;
    count_by(&subscriptions_released, -counted(&subscriptions_released));
    CHECK(stand_pair(&made, "subscriptions", wire_subscriptions_description(), &provider, &provider_id));
    mirror = mirror_definition(&made);
    CHECK(mirror != NULL);
    if (mirror != NULL) {
        CHECK(mirror->subscribe(mirror->context, &local, &answered) == WEIVEL_STATUS_OK && answered != NULL);
        mirror->release_subscription(mirror->context, answered);
        CHECK(counted(&subscriptions_released) == 1);
    }
    pair_free(&made);
}

/* What the engine keeps of what ended. */

static size_t swallow(void *context, const uint8_t *bytes, size_t length) {
    (void)context;
    (void)bytes;
    return length;
}

static uint64_t open_stranger(pair_side *side, uint32_t serial) {
    weivel_standard_wire_engine_opening opening;
    uint8_t nonce[32];
    uint64_t id = 0;
    memset(nonce, 0xA5, sizeof nonce);
    memcpy(nonce, &serial, sizeof serial);
    memset(&opening, 0, sizeof opening);
    opening.size = (uint32_t)sizeof opening;
    opening.role = WEIVEL_STANDARD_WIRE_ENGINE_ROLE_ACCEPTED;
    opening.export_id = side->export_id;
    opening.secret = PAIR_SECRET;
    opening.secret_length = 32;
    opening.nonce = nonce;
    opening.try_write = swallow;
    side->api->open(side->engine, &opening, &id);
    return id;
}

static size_t live_connections(pair_side *side) {
    engine *engine = ENGINE_OF(side->engine);
    engine_connection *connection;
    size_t count = 0;
    weivel_standard_lock_acquire(engine->registry);
    for (connection = engine->connections; connection != NULL; connection = connection->next) {
        count++;
    }
    weivel_standard_lock_release(engine->registry);
    return count;
}

static void check_ended_connections_hide_no_live_one(void) {
    pair made;
    probe provider = probe_provider();
    uint64_t provider_id = 0;
    const probe *mirror;
    probe_cursor *cursor = NULL;
    uint64_t stranger;
    uint32_t at;
    CHECK(stand_pair(&made, "probe", wire_probe_description(), &provider, &provider_id));
    mirror = mirror_definition(&made);
    CHECK(mirror != NULL);
    if (mirror == NULL) {
        pair_free(&made);
        return;
    }
    CHECK(mirror->open(mirror->context, "walk", &cursor, NULL) == WEIVEL_STATUS_OK);
    stranger = open_stranger(&made.exporter, 1000000);
    for (at = 0; at < 300; at++) {
        made.exporter.api->end(made.exporter.engine, open_stranger(&made.exporter, 2000000 + at), 0, NULL);
    }
    CHECK(live_connections(&made.exporter) == 2);
    made.exporter.api->advance(made.exporter.engine, 1000000, NULL);
    CHECK(made.exporter.api->end(made.exporter.engine, stranger, 0, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_ENDED);
    CHECK(made.exporter.api->withdraw(made.exporter.engine, provider_id) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(pair_await_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_WITHDRAWN, 1));
    CHECK(pair_await_records(&made.exporter, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_PROVIDER_IDLE, 1));
    CHECK(counted(&live_cursors) == 0);
    pair_free(&made);
}

static weivel_status visit_once(void *context, uint64_t values, const listener *visitor) {
    (void)context;
    (void)values;
    return visitor->hear(visitor->context, 1);
}

static void check_a_borrowed_stand_in_is_retired_once_its_call_answers(void) {
    pair made;
    weivel_standard_wire_engine_bounds narrow;
    takes_definition takes;
    provided one;
    listener local = local_listener();
    const takes_definition *mirror;
    int at;
    memset(&narrow, 0, sizeof narrow);
    narrow.size = (uint32_t)sizeof narrow;
    narrow.kept_stand_ins = 8;
    memset(&takes, 0, sizeof takes);
    takes.size = (uint32_t)sizeof takes;
    takes.subscribe = takes_subscribe;
    takes.visit = visit_once;
    one.capability = "takes";
    one.description = wire_takes_definition_description();
    one.definition = &takes;
    CHECK(pair_make_bounded(&made, &narrow, NULL) && stand_providers(&made, &one, 1));
    mirror = mirror_definition(&made);
    CHECK(mirror != NULL);
    for (at = 0; mirror != NULL && at < 20; at++) {
        CHECK(mirror->visit(mirror->context, 1, &local) == WEIVEL_STATUS_OK);
    }
    CHECK(ENGINE_OF(made.exporter.engine)->kept_stand_in_count == 0);
    pair_free(&made);
}

/* A listener whose last holding ends while a call into its stand-in runs. */

static const listener *kept_heard;
static guarded_flag hear_entered;
static guarded_flag hear_go;
static int hear_blocks;

static weivel_status blocking_hear(void *context, uint64_t value) {
    (void)context;
    (void)value;
    if (hear_blocks) {
        flag_set(&hear_entered);
        wait_for(&hear_go);
    }
    return WEIVEL_STATUS_OK;
}

static weivel_status keep_subscribe(void *context, const listener *heard, subscription **answered) {
    (void)context;
    *answered = calloc(1, sizeof **answered);
    if (*answered == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    (*answered)->heard = heard;
    kept_heard = heard;
    return WEIVEL_STATUS_OK;
}

static void keep_release(void *context, subscription *answered) {
    (void)context;
    free(answered);
}

typedef struct hearing {
    weivel_status status;
} hearing;

static void hear_on_thread(void *argument) {
    hearing *call = argument;
    call->status = kept_heard->hear(kept_heard->context, 5);
}

typedef struct releasing {
    const subscriptions *mirror;
    subscription *answered;
} releasing;

static void release_on_thread(void *argument) {
    releasing *release = argument;
    release->mirror->release_subscription(release->mirror->context, release->answered);
}

static size_t stand_ins_of(pair_side *side) {
    engine_connection *connection = engine_find_connection(ENGINE_OF(side->engine), side->connection);
    size_t count;
    if (connection == NULL) {
        return 0;
    }
    weivel_standard_lock_acquire(connection->lock);
    count = connection->stand_in_count;
    weivel_standard_lock_release(connection->lock);
    engine_connection_release(connection);
    return count;
}

static void check_a_stand_in_emptied_during_a_call_is_retired_when_it_returns(void) {
    pair made;
    subscriptions provider;
    listener local = local_listener();
    uint64_t provider_id = 0;
    const subscriptions *mirror;
    subscription *answered = NULL;
    started_thread caller;
    started_thread releaser;
    hearing call;
    releasing release;
    memset(&provider, 0, sizeof provider);
    provider.size = (uint32_t)sizeof provider;
    provider.subscribe = keep_subscribe;
    provider.release_subscription = keep_release;
    local.hear = blocking_hear;
    flag_initialise(&hear_entered);
    flag_initialise(&hear_go);
    CHECK(stand_pair(&made, "subscriptions", wire_subscriptions_description(), &provider, &provider_id));
    mirror = mirror_definition(&made);
    CHECK(mirror != NULL);
    if (mirror != NULL && mirror->subscribe(mirror->context, &local, &answered) == WEIVEL_STATUS_OK) {
        hear_blocks = 1;
        thread_start(&caller, hear_on_thread, &call);
        CHECK(wait_for(&hear_entered));
        release.mirror = mirror;
        release.answered = answered;
        thread_start(&releaser, release_on_thread, &release);
        sleep_milliseconds(200);
        CHECK(stand_ins_of(&made.exporter) == 1);
        flag_set(&hear_go);
        thread_join(&caller);
        thread_join(&releaser);
        hear_blocks = 0;
        CHECK(call.status == WEIVEL_STATUS_OK);
        CHECK(stand_ins_of(&made.exporter) == 0);
        CHECK(ENGINE_OF(made.exporter.engine)->kept_stand_in_count == 0);
        CHECK(kept_heard->hear(kept_heard->context, 1) == WEIVEL_STATUS_REFUSED);
    }
    pair_free(&made);
    flag_destroy(&hear_entered);
    flag_destroy(&hear_go);
}

/* A RELEASE names its call exactly, whichever side numbered it. */

/** Opens a bare exporter and importer and passes their handshake and list, nothing draining their records. */
static void open_bare_pair(const weivel_standard_wire_engine_functions *api, weivel_standard_wire_engine *exporter,
                           weivel_standard_wire_engine *importer, uint64_t export_id, uint64_t *exporting,
                           uint64_t *importing, held_bytes *to_importer, held_bytes *to_exporter) {
    *exporting = open_bare(api, exporter, WEIVEL_STANDARD_WIRE_ENGINE_ROLE_ACCEPTED, export_id, 0x41, to_importer);
    *importing = open_bare(api, importer, WEIVEL_STANDARD_WIRE_ENGINE_ROLE_CONNECTED, 0, 0x42, to_exporter);
    hand_over(api, exporter, *exporting, to_exporter);
    hand_over(api, importer, *importing, to_importer);
    hand_over(api, exporter, *exporting, to_exporter);
    hand_over(api, importer, *importing, to_importer);
}

/** Gives an entry of the connection two holdings of call 1: one of this side's numbering, one of the other side's. */
static void hold_twice(engine_connection *connection, uint64_t id) {
    engine_entry *entry = calloc(1, sizeof *entry);
    engine_holding *own = calloc(1, sizeof *own);
    engine_holding *theirs = calloc(1, sizeof *theirs);
    entry->id = id;
    entry->thing = THING_DEFINITION;
    entry->count = 2;
    own->call = 1 | ENGINE_OWN_CALL;
    own->count = 1;
    theirs->call = 1;
    theirs->count = 1;
    own->next = theirs;
    entry->holdings = own;
    weivel_standard_lock_acquire(connection->lock);
    entry->next = connection->entries;
    connection->entries = entry;
    connection->entry_count++;
    weivel_standard_lock_release(connection->lock);
}

/** The holdings of call 1 the entry still holds, of this side's numbering when `own`. */
static uint32_t held_of(engine_connection *connection, uint64_t id, int own) {
    engine_entry *entry;
    engine_holding *holding;
    uint32_t count = 0;
    weivel_standard_lock_acquire(connection->lock);
    for (entry = connection->entries; entry != NULL && entry->id != id; entry = entry->next) {
    }
    for (holding = entry == NULL ? NULL : entry->holdings; holding != NULL; holding = holding->next) {
        if (holding->call == (own ? (1 | ENGINE_OWN_CALL) : 1)) {
            count += holding->count;
        }
    }
    weivel_standard_lock_release(connection->lock);
    return count;
}

static void put_release(held_bytes *into, uint64_t id, uint8_t numbered) {
    uint8_t frame[45];
    uint32_t length = 41;
    uint32_t kind = WEIVEL_STANDARD_WIRE_RELEASE;
    uint64_t call = 1;
    uint32_t count = 1;
    memset(frame, 0, sizeof frame);
    memcpy(frame, &length, 4);
    memcpy(frame + 4, &kind, 4);
    memcpy(frame + 24, &id, 8);
    memcpy(frame + 32, &call, 8);
    frame[40] = numbered;
    memcpy(frame + 41, &count, 4);
    hold_bytes(into, frame, sizeof frame);
}

static void check_a_release_ends_the_holding_of_the_side_that_numbered_its_call(void) {
    const weivel_standard_wire_engine_functions *api =
        weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    weivel_standard_wire_engine *exporter = bare_engine(api, NULL);
    weivel_standard_wire_engine *importer = bare_engine(api, NULL);
    held_bytes *to_importer = calloc(1, sizeof *to_importer);
    held_bytes *to_exporter = calloc(1, sizeof *to_exporter);
    weivel_standard_host_export planned;
    uint64_t export_id = 0;
    uint64_t exporting;
    uint64_t importing;
    engine_connection *connection;
    memset(&planned, 0, sizeof planned);
    api->export_capabilities(exporter, &planned, &export_id);
    open_bare_pair(api, exporter, importer, export_id, &exporting, &importing, to_importer, to_exporter);
    connection = engine_find_connection(ENGINE_OF(exporter), exporting);
    hold_twice(connection, 9);
    put_release(to_exporter, 9, 2);
    CHECK(hand_over(api, exporter, exporting, to_exporter) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(held_of(connection, 9, 0) == 0 && held_of(connection, 9, 1) == 1);
    put_release(to_exporter, 9, 1);
    CHECK(hand_over(api, exporter, exporting, to_exporter) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(held_of(connection, 9, 1) == 0);
    hold_twice(connection, 10);
    put_release(to_exporter, 10, 3);
    CHECK(hand_over(api, exporter, exporting, to_exporter) == WEIVEL_STANDARD_WIRE_ENGINE_ENDED);
    engine_connection_release(connection);
    api->end(importer, importing, 0, NULL);
    api->end(exporter, exporting, 0, NULL);
    api->destroy(importer);
    api->destroy(exporter);
    free(to_importer);
    free(to_exporter);
}

/* A release made from inside a call into another definition still waits for what its own call lent. */

static subscription *first_subscription;
static const subscriptions *subscribed_mirror;
static int released_when_hear_returned;

static weivel_status release_first_while_heard(void *context, uint64_t value) {
    (void)context;
    (void)value;
    subscribed_mirror->release_subscription(subscribed_mirror->context, first_subscription);
    released_when_hear_returned = counted(&subscriptions_released);
    return WEIVEL_STATUS_OK;
}

static void check_a_release_inside_another_definitions_call_still_waits(void) {
    pair made;
    subscriptions provider;
    listener first = local_listener();
    listener second = local_listener();
    uint64_t provider_id = 0;
    subscription *second_subscription = NULL;
    memset(&provider, 0, sizeof provider);
    provider.size = (uint32_t)sizeof provider;
    provider.subscribe = keep_subscribe;
    provider.release_subscription = subscriptions_release;
    second.hear = release_first_while_heard;
    count_by(&subscriptions_released, -counted(&subscriptions_released));
    released_when_hear_returned = -1;
    CHECK(stand_pair(&made, "subscriptions", wire_subscriptions_description(), &provider, &provider_id));
    subscribed_mirror = mirror_definition(&made);
    CHECK(subscribed_mirror != NULL);
    if (subscribed_mirror != NULL) {
        CHECK(subscribed_mirror->subscribe(subscribed_mirror->context, &first, &first_subscription) ==
              WEIVEL_STATUS_OK);
        CHECK(subscribed_mirror->subscribe(subscribed_mirror->context, &second, &second_subscription) ==
              WEIVEL_STATUS_OK);
        CHECK(kept_heard->hear(kept_heard->context, 1) == WEIVEL_STATUS_OK);
        CHECK(released_when_hear_returned == 1);
        subscribed_mirror->release_subscription(subscribed_mirror->context, second_subscription);
    }
    pair_free(&made);
}

/* A peer that calls and never reads. */

typedef struct queued_runs {
    uint64_t runs[4096];
    size_t count;
} queued_runs;

static int queue_run(void *context, uint64_t run, uint32_t blocking) {
    queued_runs *queued = context;
    (void)blocking;
    if (queued->count == 4096) {
        return 0;
    }
    queued->runs[queued->count++] = run;
    return 1;
}

static size_t refuse_bytes(void *context, const uint8_t *bytes, size_t length) {
    (void)context;
    (void)bytes;
    (void)length;
    return 0;
}

static size_t outgoing_of(engine_connection *connection) {
    engine_frame *frame;
    size_t count = 0;
    weivel_standard_lock_acquire(connection->lock);
    for (frame = connection->outgoing; frame != NULL; frame = frame->next) {
        count++;
    }
    weivel_standard_lock_release(connection->lock);
    return count;
}

/** A CALL of the probe's `scalars` on list entry 0, its call id `call`. */
static void put_scalars_call(held_bytes *into, uint64_t call) {
    weivel_standard_wire_contract *contract = NULL;
    weivel_standard_wire_buffer part;
    uint32_t flags = 7;
    uint64_t big = 9;
    int64_t delta = -3;
    double ratio = 0.5;
    size_t amount = 4;
    void *arguments[10] = {&flags, &big, &delta, &ratio, &amount, NULL, NULL, NULL, NULL, NULL};
    uint8_t header[36];
    uint32_t kind = WEIVEL_STANDARD_WIRE_CALL;
    uint32_t operation = 3;
    uint64_t cause = 77;
    uint32_t length;
    memset(&part, 0, sizeof part);
    part.size = (uint32_t)sizeof part;
    weivel_standard_wire_contract_make(wire_probe_description(), &contract, NULL);
    weivel_standard_wire_encode(contract, 3, WEIVEL_STANDARD_WIRE_INPUTS, arguments, NULL, NULL, &part, NULL);
    length = (uint32_t)(32 + part.length);
    memset(header, 0, sizeof header);
    memcpy(header, &length, 4);
    memcpy(header + 4, &kind, 4);
    memcpy(header + 8, &call, 8);
    memcpy(header + 16, &operation, 4);
    memcpy(header + 28, &cause, 8);
    hold_bytes(into, header, sizeof header);
    hold_bytes(into, part.bytes, part.length);
    weivel_standard_wire_buffer_release(&part);
    weivel_standard_wire_contract_release(contract);
}

#define CALLS_OF_ONE_READ 80u

/**
 * A read brings every call a peer keeping to its caps may have in flight while the writer waits, and every one is
 * refused, for want of a thread, as the provider was withdrawn or as other connections fill the export
 * (`export_cap`, 0 for the default): each refusal waits to be written and the connection lives, since the peer sent
 * nothing it should not have. Once all are written, the served counts are back at 0.
 */
static void refuse_every_call_of_one_read(int withdrawn, uint32_t export_cap) {
    const weivel_standard_wire_engine_functions *api =
        weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    weivel_standard_wire_engine_bounds caps;
    weivel_standard_wire_engine *exporter;
    weivel_standard_wire_engine *importer = bare_engine(api, NULL);
    held_bytes *to_importer = calloc(1, sizeof *to_importer);
    held_bytes *to_exporter = calloc(1, sizeof *to_exporter);
    const char *capabilities[1] = {"probe"};
    weivel_standard_host_export planned;
    weivel_standard_wire_engine_provider described;
    probe provider = probe_provider();
    uint64_t export_id = 0;
    uint64_t provider_id = 0;
    uint64_t exporting;
    uint64_t importing;
    uint64_t call;
    uint8_t written[1024];
    size_t length = 0;
    size_t before;
    engine_connection *connection;
    memset(&caps, 0, sizeof caps);
    caps.size = (uint32_t)sizeof caps;
    caps.nonblocking_per_connection = CALLS_OF_ONE_READ;
    caps.nonblocking_per_export = export_cap;
    exporter = bare_engine(api, &caps);
    api->contract(exporter, "probe", wire_probe_description(), NULL);
    api->contract(importer, "probe", wire_probe_description(), NULL);
    memset(&planned, 0, sizeof planned);
    planned.capabilities = capabilities;
    planned.capability_count = 1;
    api->export_capabilities(exporter, &planned, &export_id);
    memset(&described, 0, sizeof described);
    described.size = (uint32_t)sizeof described;
    described.capability = "probe";
    described.import_name = "fixture";
    described.identity = "fixture.identity";
    described.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE;
    described.definition = &provider;
    api->provide(exporter, export_id, &described, &provider_id);
    open_bare_pair(api, exporter, importer, export_id, &exporting, &importing, to_importer, to_exporter);
    connection = engine_find_connection(ENGINE_OF(exporter), exporting);
    connection->try_write = refuse_bytes;
    for (call = 1; call <= CALLS_OF_ONE_READ; call++) {
        put_scalars_call(to_exporter, call);
    }
    if (withdrawn) {
        CHECK(api->withdraw(exporter, provider_id) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    }
    before = outgoing_of(connection);
    CHECK(hand_over(api, exporter, exporting, to_exporter) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(outgoing_of(connection) == before + CALLS_OF_ONE_READ);
    CHECK(engine_state_of(connection) == STATE_OPEN);
    while (api->take(exporter, exporting, written, sizeof written, &length, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
    }
    CHECK(connection->served_nonblocking == 0 && connection->export->served_nonblocking == 0);
    engine_connection_release(connection);
    api->end(importer, importing, 0, NULL);
    api->end(exporter, exporting, 0, NULL);
    api->destroy(importer);
    api->destroy(exporter);
    free(to_importer);
    free(to_exporter);
}

static void check_refusals_within_the_caps_end_no_connection(void) {
    refuse_every_call_of_one_read(0, 0);
    refuse_every_call_of_one_read(1, 0);
    refuse_every_call_of_one_read(0, 10);
}

static void check_answers_to_a_peer_that_never_reads_are_bounded(void) {
    const weivel_standard_wire_engine_functions *api =
        weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    weivel_standard_wire_engine_options options;
    weivel_standard_wire_engine *exporter = NULL;
    weivel_standard_wire_engine *importer = bare_engine(api, NULL);
    queued_runs *queued = calloc(1, sizeof *queued);
    held_bytes *to_importer = calloc(1, sizeof *to_importer);
    held_bytes *to_exporter = calloc(1, sizeof *to_exporter);
    const char *capabilities[1] = {"probe"};
    weivel_standard_host_export planned;
    weivel_standard_wire_engine_provider described;
    probe provider = probe_provider();
    uint64_t export_id = 0;
    uint64_t provider_id = 0;
    uint64_t exporting;
    uint64_t importing;
    uint64_t call;
    size_t most = 0;
    weivel_standard_wire_engine_outcome outcome = WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    engine_connection *connection;
    memset(&options, 0, sizeof options);
    options.size = (uint32_t)sizeof options;
    options.version = WEIVEL_STANDARD_WIRE_ENGINE_VERSION;
    options.submit = queue_run;
    options.submit_context = queued;
    api->create(&options, &exporter);
    api->contract(exporter, "probe", wire_probe_description(), NULL);
    api->contract(importer, "probe", wire_probe_description(), NULL);
    memset(&planned, 0, sizeof planned);
    planned.capabilities = capabilities;
    planned.capability_count = 1;
    api->export_capabilities(exporter, &planned, &export_id);
    memset(&described, 0, sizeof described);
    described.size = (uint32_t)sizeof described;
    described.capability = "probe";
    described.import_name = "fixture";
    described.identity = "fixture.identity";
    described.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE;
    described.definition = &provider;
    api->provide(exporter, export_id, &described, &provider_id);
    open_bare_pair(api, exporter, importer, export_id, &exporting, &importing, to_importer, to_exporter);
    connection = engine_find_connection(ENGINE_OF(exporter), exporting);
    connection->try_write = refuse_bytes;
    for (call = 1; call <= 20000 && outcome != WEIVEL_STANDARD_WIRE_ENGINE_ENDED; call++) {
        size_t at;
        size_t outgoing;
        put_scalars_call(to_exporter, call);
        outcome = hand_over(api, exporter, exporting, to_exporter);
        for (at = 0; at < queued->count; at++) {
            api->run(exporter, queued->runs[at], NULL, NULL);
        }
        queued->count = 0;
        outgoing = outgoing_of(connection);
        most = outgoing > most ? outgoing : most;
    }
    CHECK(outcome == WEIVEL_STANDARD_WIRE_ENGINE_ENDED);
    CHECK(most <= 257);
    engine_connection_release(connection);
    api->end(importer, importing, 0, NULL);
    api->end(exporter, exporting, 0, NULL);
    api->destroy(importer);
    api->destroy(exporter);
    free(queued);
    free(to_importer);
    free(to_exporter);
}

/* An export adding list entries without end. */

static void put_unknown_entry_added(held_bytes *into, uint32_t index) {
    static const char capability[] = "not-a-capability-here";
    static const char name[] = "flood";
    uint8_t payload[256];
    uint8_t header[24];
    size_t at = 0;
    uint32_t value;
    uint32_t length;
    uint32_t kind = WEIVEL_STANDARD_WIRE_LIST_UPDATE;
    value = 0;
    memcpy(payload + at, &value, 4);
    at += 4;
    value = 1;
    memcpy(payload + at, &value, 4);
    at += 4;
    memcpy(payload + at, &index, 4);
    at += 4;
    value = (uint32_t)(sizeof capability - 1);
    memcpy(payload + at, &value, 4);
    memcpy(payload + at + 4, capability, value);
    at += 4 + value;
    value = (uint32_t)(sizeof name - 1);
    memcpy(payload + at, &value, 4);
    memcpy(payload + at + 4, name, value);
    at += 4 + value;
    memcpy(payload + at, &value, 4);
    memcpy(payload + at + 4, name, value);
    at += 4 + value;
    memset(payload + at, 7, 32);
    at += 32;
    value = 1;
    memcpy(payload + at, &value, 4);
    at += 4;
    payload[at++] = 1;
    length = (uint32_t)(20 + at);
    memset(header, 0, sizeof header);
    memcpy(header, &length, 4);
    memcpy(header + 4, &kind, 4);
    hold_bytes(into, header, sizeof header);
    hold_bytes(into, payload, at);
}

static void check_list_updates_are_bounded_and_log_within_their_rate(void) {
    const weivel_standard_wire_engine_functions *api =
        weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    weivel_standard_wire_engine *exporter = bare_engine(api, NULL);
    weivel_standard_wire_engine *importer = bare_engine(api, NULL);
    held_bytes *to_importer = calloc(1, sizeof *to_importer);
    held_bytes *to_exporter = calloc(1, sizeof *to_exporter);
    weivel_standard_host_export planned;
    uint64_t export_id = 0;
    uint64_t exporting;
    uint64_t importing;
    uint32_t index;
    uint32_t logs = 0;
    weivel_standard_wire_engine_outcome outcome = WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    memset(&planned, 0, sizeof planned);
    api->export_capabilities(exporter, &planned, &export_id);
    open_bare_pair(api, exporter, importer, export_id, &exporting, &importing, to_importer, to_exporter);
    for (index = 0; index < 20000 && outcome != WEIVEL_STANDARD_WIRE_ENGINE_ENDED; index++) {
        put_unknown_entry_added(to_importer, index);
        outcome = hand_over(api, importer, importing, to_importer);
        logs += drain_counting(api, importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LOG);
    }
    CHECK(outcome == WEIVEL_STANDARD_WIRE_ENGINE_ENDED);
    CHECK(index <= 1025);
    CHECK(logs <= 16);
    api->end(importer, importing, 0, NULL);
    api->end(exporter, exporting, 0, NULL);
    api->destroy(importer);
    api->destroy(exporter);
    free(to_importer);
    free(to_exporter);
}

static void check_kept_answers_are_held_to_their_bytes(void) {
    pair made;
    weivel_standard_wire_engine_bounds narrow;
    probe provider = probe_provider();
    provided one;
    const probe *mirror;
    const char *keys[2] = {"first", "a second key long enough to fill the bound"};
    const char *found = NULL;
    memset(&narrow, 0, sizeof narrow);
    narrow.size = (uint32_t)sizeof narrow;
    narrow.kept_answer_bytes = 100;
    one.capability = "probe";
    one.description = wire_probe_description();
    one.definition = &provider;
    CHECK(pair_make_bounded(&made, NULL, &narrow) && stand_providers(&made, &one, 1));
    mirror = mirror_definition(&made);
    CHECK(mirror != NULL);
    if (mirror != NULL) {
        CHECK(mirror->find(mirror->context, "key", keys, 2, NULL, 0, &found, NULL) == WEIVEL_STATUS_OK);
        CHECK(mirror->find(mirror->context, "key", keys, 2, NULL, 0, &found, NULL) == WEIVEL_STATUS_OK);
        CHECK(mirror->find(mirror->context, "key", keys, 2, NULL, 0, &found, NULL) == WEIVEL_STATUS_OUTCOME_UNKNOWN);
    }
    pair_free(&made);
}

/* Descriptions received at run time; a refused answer part ends its connection. */

static takes_definition served_takes = {(uint32_t)sizeof(takes_definition), NULL, NULL, NULL};
static answers_definition served_answers = {(uint32_t)sizeof(answers_definition), NULL, NULL};
static ninefold served_ninefold;

static weivel_status offer_by_amount(void *context, uint64_t amount, offered *answer) {
    (void)context;
    if (amount == 0) {
        answer->served = &served_takes;
        answer->served_description = wire_takes_definition_description();
    } else if (amount == 1) {
        answer->served = &served_answers;
        answer->served_description = wire_answers_definition_description();
    } else {
        served_ninefold.size = (uint32_t)sizeof served_ninefold;
        answer->served = &served_ninefold;
        answer->served_description = wire_ninefold_description();
    }
    return WEIVEL_STATUS_OK;
}

static void release_offered_nothing(void *context, offered *answer) {
    (void)context;
    (void)answer;
}

static void check_received_descriptions_are_bounded_and_let_go(const weivel_standard_wire_engine_bounds *bounds) {
    pair made;
    carries_description provider;
    provided one;
    const carries_description *mirror;
    offered answers[3];
    size_t at;
    memset(&provider, 0, sizeof provider);
    provider.size = (uint32_t)sizeof provider;
    provider.offer = offer_by_amount;
    provider.release_offered = release_offered_nothing;
    provider.release_offered_first = (void (*)(void *, offered_first *))release_offered_nothing;
    provider.release_offer_list = (void (*)(void *, offer_list *))release_offered_nothing;
    one.capability = "carries";
    one.description = wire_carries_description_description();
    one.definition = &provider;
    CHECK(pair_make_bounded(&made, NULL, bounds) && stand_providers(&made, &one, 1));
    mirror = mirror_definition(&made);
    CHECK(mirror != NULL);
    for (at = 0; mirror != NULL && at < 3; at++) {
        memset(&answers[at], 0, sizeof answers[at]);
        answers[at].size = (uint32_t)sizeof answers[at];
    }
    if (mirror != NULL) {
        CHECK(mirror->offer(mirror->context, 0, &answers[0]) == WEIVEL_STATUS_OK);
        CHECK(mirror->offer(mirror->context, 1, &answers[1]) == WEIVEL_STATUS_OK);
        mirror->release_offered(mirror->context, &answers[0]);
        CHECK(mirror->offer(mirror->context, 2, &answers[2]) == WEIVEL_STATUS_OK);
        memset(&answers[0], 0, sizeof answers[0]);
        answers[0].size = (uint32_t)sizeof answers[0];
        CHECK(mirror->offer(mirror->context, 0, &answers[0]) != WEIVEL_STATUS_OK);
    }
    pair_free(&made);
}

static void check_received_descriptions_are_bounded_per_connection(void) {
    weivel_standard_wire_engine_bounds narrow;
    memset(&narrow, 0, sizeof narrow);
    narrow.size = (uint32_t)sizeof narrow;
    narrow.descriptions = 2;
    check_received_descriptions_are_bounded_and_let_go(&narrow);
}

static void check_received_descriptions_are_bounded_per_program(void) {
    weivel_standard_wire_engine_bounds narrow;
    memset(&narrow, 0, sizeof narrow);
    narrow.size = (uint32_t)sizeof narrow;
    narrow.program_descriptions = 2;
    check_received_descriptions_are_bounded_and_let_go(&narrow);
}

/* A list or update the importer must refuse whole, and withdrawals per provider. */

/** A bare exporter providing "fixture" with one or two capabilities, and an importer that has not read its list. */
typedef struct list_pair {
    const weivel_standard_wire_engine_functions *api;
    weivel_standard_wire_engine *exporter;
    weivel_standard_wire_engine *importer;
    probe provider;
    uint64_t provider_id;
    uint64_t exporting;
    uint64_t importing;
    held_bytes *to_importer;
    held_bytes *to_exporter;
} list_pair;

static void list_pair_open(list_pair *made, size_t capability_count) {
    static const char *const capabilities[2] = {"probe", "probe.again"};
    weivel_standard_host_export planned;
    weivel_standard_wire_engine_provider provider;
    const void *definitions[2];
    uint64_t export_id = 0;
    size_t at;
    memset(made, 0, sizeof *made);
    made->api = weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    made->exporter = bare_engine(made->api, NULL);
    made->importer = bare_engine(made->api, NULL);
    made->provider = probe_provider();
    made->to_importer = calloc(1, sizeof *made->to_importer);
    made->to_exporter = calloc(1, sizeof *made->to_exporter);
    for (at = 0; at < capability_count; at++) {
        CHECK(made->api->contract(made->exporter, capabilities[at], wire_probe_description(), NULL) ==
              WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        CHECK(made->api->contract(made->importer, capabilities[at], wire_probe_description(), NULL) ==
              WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        definitions[at] = &made->provider;
    }
    memset(&planned, 0, sizeof planned);
    planned.capabilities = (const char **)capabilities;
    planned.capability_count = capability_count;
    CHECK(made->api->export_capabilities(made->exporter, &planned, &export_id) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    memset(&provider, 0, sizeof provider);
    provider.size = (uint32_t)sizeof provider;
    provider.import_name = "fixture";
    provider.identity = "fixture.identity";
    provider.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE;
    provider.capabilities = (const char **)capabilities;
    provider.definitions = definitions;
    provider.capability_count = capability_count;
    CHECK(made->api->provide(made->exporter, export_id, &provider, &made->provider_id) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    made->exporting = open_bare(made->api, made->exporter, WEIVEL_STANDARD_WIRE_ENGINE_ROLE_ACCEPTED, export_id, 0x41,
                                made->to_importer);
    made->importing = open_bare(made->api, made->importer, WEIVEL_STANDARD_WIRE_ENGINE_ROLE_CONNECTED, 0, 0x42,
                                made->to_exporter);
    hand_over(made->api, made->exporter, made->exporting, made->to_exporter);
    hand_over(made->api, made->importer, made->importing, made->to_importer);
    hand_over(made->api, made->exporter, made->exporting, made->to_exporter);
}

static void list_pair_close(list_pair *made) {
    made->api->end(made->importer, made->importing, 0, NULL);
    made->api->end(made->exporter, made->exporting, 0, NULL);
    drain_counting(made->api, made->importer, 0);
    drain_counting(made->api, made->exporter, 0);
    made->api->destroy(made->importer);
    made->api->destroy(made->exporter);
    free(made->to_importer);
    free(made->to_exporter);
}

static uint32_t u32_at(const uint8_t *at) {
    uint32_t value;
    memcpy(&value, at, 4);
    return value;
}

static void put_u32_at(uint8_t *at, uint32_t value) {
    memcpy(at, &value, 4);
}

/** The LIST frame waiting last in `held`: where it starts, 0 when it is not there. */
static size_t list_frame_of(const held_bytes *held) {
    size_t at = 0;
    while (at + 24 <= held->length) {
        size_t next = at + 4 + u32_at(held->bytes + at);
        if (next == held->length) {
            return u32_at(held->bytes + at + 4) == (uint32_t)WEIVEL_STANDARD_WIRE_LIST ? at + 1 : 0;
        }
        at = next;
    }
    return 0;
}

/** Appends `extra` as one more entry of the LIST frame waiting last in `held`. */
static int grow_list(held_bytes *held, const uint8_t *extra, size_t extra_length) {
    size_t frame = list_frame_of(held);
    if (frame == 0) {
        return 0;
    }
    frame--;
    put_u32_at(held->bytes + frame + 28, u32_at(held->bytes + frame + 28) + 1);
    put_u32_at(held->bytes + frame, u32_at(held->bytes + frame) + (uint32_t)extra_length);
    return hold_bytes(held, extra, extra_length) == extra_length;
}

/** The first entry of the LIST frame waiting last in `held`, copied into `entry`; its length. */
static size_t first_entry(const held_bytes *held, uint8_t *entry, size_t capacity) {
    size_t frame = list_frame_of(held);
    size_t at;
    size_t length;
    int text;
    if (frame == 0) {
        return 0;
    }
    at = frame - 1 + 32;
    length = 0;
    for (text = 0; text < 3; text++) {
        length += 4 + u32_at(held->bytes + at + length);
    }
    length += 32;
    length += 4 + (u32_at(held->bytes + at + length) + 7u) / 8u;
    if (length > capacity) {
        return 0;
    }
    memcpy(entry, held->bytes + at, length);
    return length;
}

static void put_list_update(held_bytes *into, const uint32_t *withdrawn, uint32_t withdrawn_count,
                            const uint8_t *added, size_t added_length, uint32_t added_count) {
    uint8_t header[24];
    uint8_t value[4];
    uint32_t at;
    memset(header, 0, sizeof header);
    put_u32_at(header, (uint32_t)(20 + 4 + 4 * withdrawn_count + 4 + added_length));
    put_u32_at(header + 4, WEIVEL_STANDARD_WIRE_LIST_UPDATE);
    hold_bytes(into, header, sizeof header);
    put_u32_at(value, withdrawn_count);
    hold_bytes(into, value, 4);
    for (at = 0; at < withdrawn_count; at++) {
        put_u32_at(value, withdrawn[at]);
        hold_bytes(into, value, 4);
    }
    put_u32_at(value, added_count);
    hold_bytes(into, value, 4);
    if (added_length > 0) {
        hold_bytes(into, added, added_length);
    }
}

static size_t importer_mirrors(list_pair *made) {
    size_t count;
    engine *importer = ENGINE_OF(made->importer);
    weivel_standard_lock_acquire(importer->registry);
    count = importer->mirror_count;
    weivel_standard_lock_release(importer->registry);
    return count;
}

/** A list whose second entry cannot be read ends the connection with nothing of it indexed, and ends cleanly. */
static void check_a_list_broken_past_a_good_entry_indexes_nothing(void) {
    static const uint8_t broken[4] = {0xff, 0xff, 0xff, 0x7f};
    list_pair made;
    list_pair_open(&made, 1);
    CHECK(grow_list(made.to_importer, broken, sizeof broken));
    CHECK(hand_over(made.api, made.importer, made.importing, made.to_importer) == WEIVEL_STANDARD_WIRE_ENGINE_ENDED);
    CHECK(importer_mirrors(&made) == 0);
    CHECK(drain_counting(made.api, made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR) == 0);
    list_pair_close(&made);
}

/** A list naming one capability twice for a provider ends the connection, as the export side refuses to list it. */
static void check_a_list_naming_a_capability_twice_ends_the_connection(void) {
    uint8_t entry[512];
    size_t length;
    list_pair made;
    list_pair_open(&made, 1);
    length = first_entry(made.to_importer, entry, sizeof entry);
    CHECK(length > 0 && grow_list(made.to_importer, entry, length));
    CHECK(hand_over(made.api, made.importer, made.importing, made.to_importer) == WEIVEL_STANDARD_WIRE_ENGINE_ENDED);
    CHECK(importer_mirrors(&made) == 0);
    CHECK(drain_counting(made.api, made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR) == 0);
    list_pair_close(&made);
}

/** A list naming one import name for two identities ends the connection: a provider is its import name alone. */
static void check_a_list_naming_one_import_name_twice_ends_the_connection(void) {
    uint8_t entry[512];
    size_t length;
    size_t identity;
    list_pair made;
    list_pair_open(&made, 1);
    length = first_entry(made.to_importer, entry, sizeof entry);
    CHECK(length > 0);
    identity = 4 + u32_at(entry);
    identity += 4 + u32_at(entry + identity);
    entry[identity + 4] = 'g';
    entry[0 + 4] = 'q';
    CHECK(grow_list(made.to_importer, entry, length));
    CHECK(hand_over(made.api, made.importer, made.importing, made.to_importer) == WEIVEL_STANDARD_WIRE_ENGINE_ENDED);
    CHECK(importer_mirrors(&made) == 0);
    list_pair_close(&made);
}

/** An update adding to a provider the connection mirrors ends it, and ends cleanly with nothing of it indexed. */
static void check_an_update_adding_to_a_listed_provider_ends_cleanly(void) {
    uint8_t entry[512];
    uint8_t added[516];
    size_t length;
    list_pair made;
    list_pair_open(&made, 1);
    length = first_entry(made.to_importer, entry, sizeof entry);
    CHECK(length > 0);
    CHECK(hand_over(made.api, made.importer, made.importing, made.to_importer) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(drain_counting(made.api, made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR) == 1);
    put_u32_at(added, 1);
    memcpy(added + 4, entry, length);
    put_list_update(made.to_importer, NULL, 0, added, length + 4, 1);
    CHECK(hand_over(made.api, made.importer, made.importing, made.to_importer) == WEIVEL_STANDARD_WIRE_ENGINE_ENDED);
    CHECK(importer_mirrors(&made) == 1);
    list_pair_close(&made);
}

/** A list read once its connection has begun ending indexes nothing, queues nothing and never reopens it. */
static void check_a_list_after_an_end_indexes_nothing(void) {
    list_pair made;
    engine_connection *connection;
    size_t frame;
    list_pair_open(&made, 1);
    frame = list_frame_of(made.to_importer);
    connection = engine_find_connection(ENGINE_OF(made.importer), made.importing);
    CHECK(frame != 0 && connection != NULL);
    if (connection != NULL && frame != 0) {
        const uint8_t *payload = made.to_importer->bytes + frame - 1 + 24;
        size_t length = u32_at(made.to_importer->bytes + frame - 1) - 20u;
        CHECK(made.api->end(made.importer, made.importing, 0, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        drain_counting(made.api, made.importer, 0);
        CHECK(engine_read_list(connection, payload, length) == WEIVEL_STANDARD_WIRE_ENGINE_ENDED);
        CHECK(engine_state_of(connection) == STATE_ENDED);
        CHECK(drain_counting(made.api, made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR) == 0);
        CHECK(importer_mirrors(&made) == 0);
        engine_connection_release(connection);
    }
    made.to_importer->length = 0;
    list_pair_close(&made);
}

/** An exporter withdraws a provider whole in one LIST_UPDATE, which the importer takes as one withdrawal. */
static void check_a_provider_is_withdrawn_in_one_update(void) {
    list_pair made;
    list_pair_open(&made, 2);
    CHECK(hand_over(made.api, made.importer, made.importing, made.to_importer) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(drain_counting(made.api, made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR) == 1);
    CHECK(made.api->withdraw(made.exporter, made.provider_id) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(made.to_importer->length == 24 + 4 + 8 + 4);
    CHECK(u32_at(made.to_importer->bytes + 4) == (uint32_t)WEIVEL_STANDARD_WIRE_LIST_UPDATE);
    CHECK(u32_at(made.to_importer->bytes + 24) == 2);
    CHECK(hand_over(made.api, made.importer, made.importing, made.to_importer) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(drain_counting(made.api, made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_WITHDRAWN) == 1);
    list_pair_close(&made);
}

/** An update withdrawing only some capabilities of a provider ends the connection: withdrawals are per provider. */
static void check_a_withdrawal_of_part_of_a_provider_ends_the_connection(void) {
    static const uint32_t first[1] = {0};
    list_pair made;
    list_pair_open(&made, 2);
    CHECK(hand_over(made.api, made.importer, made.importing, made.to_importer) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    drain_counting(made.api, made.importer, 0);
    put_list_update(made.to_importer, first, 1, NULL, 0, 0);
    CHECK(hand_over(made.api, made.importer, made.importing, made.to_importer) == WEIVEL_STANDARD_WIRE_ENGINE_ENDED);
    list_pair_close(&made);
}

/** An export refuses a second provider of an import name it serves, whatever the second one's identity. */
static void check_a_second_provider_of_one_import_name_is_refused_whatever_its_identity(void) {
    list_pair made;
    weivel_standard_wire_engine_provider again;
    uint64_t second = 0;
    list_pair_open(&made, 1);
    memset(&again, 0, sizeof again);
    again.size = (uint32_t)sizeof again;
    again.capability = "probe";
    again.import_name = "fixture";
    again.identity = "another.identity";
    again.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE;
    again.definition = &made.provider;
    CHECK(made.api->provide(made.exporter, ENGINE_OF(made.exporter)->exports->id, &again, &second) ==
          WEIVEL_STANDARD_WIRE_ENGINE_REFUSED);
    list_pair_close(&made);
}

typedef struct racing_withdrawal {
    const weivel_standard_wire_engine_functions *api;
    weivel_standard_wire_engine *engine;
    uint64_t provider;
    guarded_flag *go;
    weivel_standard_wire_engine_outcome outcome;
} racing_withdrawal;

static void withdraw_when_told(void *argument) {
    racing_withdrawal *racing = argument;
    while (!flag_read(racing->go)) {
    }
    racing->outcome = racing->api->withdraw(racing->engine, racing->provider);
}

/** Of two withdrawals of one provider at once, exactly one is DONE and the other answers ENDED. */
static void check_two_withdrawals_at_once_withdraw_once(void) {
    int round;
    int both = 0;
    for (round = 0; round < 200; round++) {
        list_pair made;
        guarded_flag go;
        racing_withdrawal one;
        racing_withdrawal two;
        started_thread first;
        started_thread second;
        list_pair_open(&made, 2);
        flag_initialise(&go);
        one.api = made.api;
        one.engine = made.exporter;
        one.provider = made.provider_id;
        one.go = &go;
        two = one;
        CHECK(thread_start(&first, withdraw_when_told, &one));
        CHECK(thread_start(&second, withdraw_when_told, &two));
        flag_set(&go);
        thread_join(&first);
        thread_join(&second);
        both += one.outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE && two.outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE;
        CHECK(one.outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE || two.outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        flag_destroy(&go);
        list_pair_close(&made);
    }
    CHECK(both == 0);
}

/** Runs one test, naming it first, so a test that hangs is named by the last line printed. */
#define RUN(test)                \
    do {                         \
        printf("%s\n", #test);   \
        fflush(stdout);          \
        test();                  \
    } while (0)

int main(void) {
    counter_lock = weivel_standard_lock_create();
    RUN(check_scalars_texts_and_handles_cross);
    RUN(check_a_listener_is_called_back_across);
    RUN(check_a_withdrawn_provider_goes_idle_once_released);
    RUN(check_a_provider_of_two_capabilities_stands_one_mirror);
    RUN(check_an_empty_list_is_listed);
    RUN(check_a_refused_mirror_is_never_called);
    RUN(check_a_second_provider_of_one_name_is_refused);
    RUN(check_a_wrong_secret_is_refused);
    RUN(check_nonces_are_refused_when_zero_or_repeated);
    RUN(check_a_binding_older_than_the_staged_call_is_refused);
    RUN(check_an_answered_definition_is_called_and_handed_back);
    RUN(check_a_held_answer_releases_its_definition_across);
    RUN(check_entering_no_serve_leaves_the_thread_its_cause);
    RUN(check_a_held_answer_released_while_its_sender_finishes_is_released_once);
    RUN(check_a_drop_fails_the_call_waiting_on_it);
    RUN(check_a_call_past_the_served_cap_is_refused);
    RUN(check_a_provider_added_while_connected_is_mirrored);
    RUN(check_a_provider_added_before_the_first_list_is_sent_is_mirrored);
    RUN(check_a_provider_withdrawn_before_the_first_list_is_sent_is_not_listed);
    RUN(check_withdrawn_providers_take_no_room_in_the_first_list);
    RUN(check_a_withdrawal_past_its_deadline_ends_the_holder);
    RUN(check_a_program_without_the_unknown_outcome_is_refused_at_the_first_frame);
    RUN(check_records_past_their_high_water_pause_and_resume);
    RUN(check_a_signal_never_follows_the_ended_record);
    RUN(check_the_ended_record_waits_for_a_running_signal);
    RUN(check_stand_ins_past_their_bound_refuse_the_part);
    RUN(check_entries_past_their_bound_refuse_the_call_locally);
    RUN(check_a_release_returns_once_what_its_call_lent_is_released);
    RUN(check_ended_connections_hide_no_live_one);
    RUN(check_a_borrowed_stand_in_is_retired_once_its_call_answers);
    RUN(check_a_stand_in_emptied_during_a_call_is_retired_when_it_returns);
    RUN(check_a_release_ends_the_holding_of_the_side_that_numbered_its_call);
    RUN(check_a_release_inside_another_definitions_call_still_waits);
    RUN(check_refusals_within_the_caps_end_no_connection);
    RUN(check_answers_to_a_peer_that_never_reads_are_bounded);
    RUN(check_list_updates_are_bounded_and_log_within_their_rate);
    RUN(check_kept_answers_are_held_to_their_bytes);
    RUN(check_received_descriptions_are_bounded_per_connection);
    RUN(check_received_descriptions_are_bounded_per_program);
    RUN(check_a_list_broken_past_a_good_entry_indexes_nothing);
    RUN(check_a_list_naming_a_capability_twice_ends_the_connection);
    RUN(check_a_list_naming_one_import_name_twice_ends_the_connection);
    RUN(check_an_update_adding_to_a_listed_provider_ends_cleanly);
    RUN(check_a_list_after_an_end_indexes_nothing);
    RUN(check_a_provider_is_withdrawn_in_one_update);
    RUN(check_a_withdrawal_of_part_of_a_provider_ends_the_connection);
    RUN(check_a_second_provider_of_one_import_name_is_refused_whatever_its_identity);
    RUN(check_two_withdrawals_at_once_withdraw_once);
    weivel_standard_lock_destroy(counter_lock);
    return check_summary("wire_engine_test");
}
