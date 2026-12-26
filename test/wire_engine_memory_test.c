/**
 * @file
 * A call between two engines with each allocation of it failing in turn, on both sides: the call always comes back,
 * and nothing is left behind. Both engines and the exporter's one pool thread run on the calling thread, each write
 * fed to the other side at once, so an armed failure falls on whichever side allocates next.
 */

#include "allocation.h"
#include "check.h"
#include "test_threads.h"
#include "wire/engine_pair.h"
#include "wire/probe.h"
#include "wire_bytes.h"

#include "weivel/wire_engine.h"

#include <stdlib.h>
#include <string.h>

#define HANDSHAKE_BYTES 65536u
#define MOST_RUNS 16u
#define RECORDS_BYTES 65536u
#define MOST_ALLOCATIONS 10000u
#define WATCH_MILLISECONDS 10000u

typedef struct side {
    const weivel_standard_wire_engine_functions *api;
    weivel_standard_wire_engine *engine;
    uint64_t connection;
    struct side *other;
    /** What the side wrote before both connections were open; once `linked`, a write is fed at once. */
    uint8_t held[HANDSHAKE_BYTES];
    size_t held_length;
    int linked;
    uint64_t runs[MOST_RUNS];
    size_t run_count;
    uint64_t mirror;
    uint32_t answered_count;
    uint64_t answered_call;
    uint32_t answered_status;
} side;

typedef struct couple {
    side exporter;
    side importer;
    probe provider;
    uint32_t provider_calls;
    /** 1 when the armed failure fell before the test disarmed it to drain. */
    int failed;
} couple;

static int queue_run(void *context, uint64_t run, uint32_t blocking) {
    side *own = context;
    (void)blocking;
    if (own->run_count == MOST_RUNS) {
        return 0;
    }
    own->runs[own->run_count++] = run;
    return 1;
}

static void run_queued(side *own) {
    while (own->run_count > 0) {
        own->api->run(own->engine, own->runs[--own->run_count], NULL, NULL);
    }
}

/** Closes the transport as each side's writer would, so an end of one side is heard by the other. */
static void pass_an_end_on(side *one, side *two) {
    uint8_t byte;
    size_t length = 0;
    if (one->api->take(one->engine, one->connection, &byte, 0, &length, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_ENDED) {
        two->api->end(two->engine, two->connection, 0, NULL);
    }
}

static size_t write_across(void *context, const uint8_t *bytes, size_t length) {
    side *own = context;
    if (!own->linked) {
        CHECK(length <= sizeof own->held - own->held_length);
        memcpy(own->held + own->held_length, bytes, length);
        own->held_length += length;
        return length;
    }
    own->other->api->feed(own->other->engine, own->other->connection, bytes, length, NULL, NULL, NULL);
    run_queued(own->other);
    pass_an_end_on(own->other, own);
    return length;
}

static void make_side(side *own, side *other) {
    weivel_standard_wire_engine_options options;
    memset(own, 0, sizeof *own);
    own->api = weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    own->other = other;
    memset(&options, 0, sizeof options);
    options.size = (uint32_t)sizeof options;
    options.version = WEIVEL_STANDARD_WIRE_ENGINE_VERSION;
    options.submit = queue_run;
    options.submit_context = own;
    CHECK(own->api->create(&options, &own->engine) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(own->api->contract(own->engine, "probe", wire_probe_description(), NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
}

static void open_side(side *own, uint32_t role, uint64_t export_id, uint8_t seed) {
    weivel_standard_wire_engine_opening opening;
    uint8_t nonce[WEIVEL_STANDARD_WIRE_ENGINE_NONCE_BYTES];
    memset(nonce, seed, sizeof nonce);
    memset(&opening, 0, sizeof opening);
    opening.size = (uint32_t)sizeof opening;
    opening.role = role;
    opening.export_id = export_id;
    opening.secret = PAIR_SECRET;
    opening.secret_length = sizeof PAIR_SECRET;
    opening.nonce = nonce;
    opening.try_write = write_across;
    opening.try_write_context = own;
    CHECK(own->api->open(own->engine, &opening, &own->connection) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
}

/** Feeds the other side what this one wrote before both were open; 0 when that was nothing. */
static int pass_held(side *own) {
    size_t length = own->held_length;
    uint8_t *bytes = malloc(sizeof own->held);
    memcpy(bytes, own->held, length);
    own->held_length = 0;
    own->other->api->feed(own->other->engine, own->other->connection, bytes, length, NULL, NULL, NULL);
    free(bytes);
    return length > 0;
}

static uint64_t entry_of_mirror(const uint8_t *record, uint64_t *mirror) {
    size_t at = 24;
    int text;
    *mirror = wire_get_u64(record + 16);
    for (text = 0; text < 2; text++) {
        at += 4 + wire_get_u32(record + at);
    }
    return wire_get_u64(record + at + 4);
}

static void act_on(side *own, const uint8_t *record) {
    uint64_t group;
    if (wire_get_u32(record) == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR) {
        own->mirror = entry_of_mirror(record, &group);
        own->api->mirrored(own->engine, group, WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_ACTIVE);
    } else if (wire_get_u32(record) == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ANSWERED) {
        own->answered_count++;
        own->answered_call = wire_get_u64(record + 8);
        own->answered_status = wire_get_u32(record + 16);
    }
}

static void drain(side *own) {
    uint8_t *out = malloc(RECORDS_BYTES);
    weivel_standard_wire_engine_area area;
    uint32_t count = 0;
    uint32_t pending = 0;
    memset(&area, 0, sizeof area);
    area.size = (uint32_t)sizeof area;
    area.out = out;
    area.out_capacity = RECORDS_BYTES;
    while (own->api->records(own->engine, &area, &count, &pending) == WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        size_t at;
        for (at = 0; at < area.out_length; at += wire_get_u32(out + at + 4)) {
            act_on(own, out + at);
        }
    }
    free(out);
}

static weivel_status scalars(void *context, uint32_t flags, uint64_t big, int64_t delta, double ratio, size_t amount,
                             uint32_t *inverted, uint64_t *doubled, int64_t *negated, double *half, size_t *grown) {
    ((couple *)context)->provider_calls++;
    *inverted = ~flags;
    *doubled = big * 2;
    *negated = -delta;
    *half = ratio / 2;
    *grown = amount + 1;
    return WEIVEL_STATUS_OK;
}

static weivel_status find(void *context, const char *key, const char *const *keys, size_t key_count,
                          const uint8_t *bytes, size_t length, const char **found,
                          weivel_standard_service_refusal *refusal) {
    (void)keys;
    (void)key_count;
    (void)bytes;
    (void)length;
    (void)refusal;
    ((couple *)context)->provider_calls++;
    *found = key;
    return WEIVEL_STATUS_OK;
}

static void release_nothing(void *context, void *answer) {
    (void)context;
    (void)answer;
}

static probe provider_of(couple *made) {
    probe provider;
    memset(&provider, 0, sizeof provider);
    provider.size = (uint32_t)sizeof provider;
    provider.context = made;
    provider.scalars = scalars;
    provider.find = find;
    provider.release_reflection = (void (*)(void *, probe_reflection *))release_nothing;
    provider.release_tree = (void (*)(void *, weivel_standard_value_tree *))release_nothing;
    provider.release_outline = (void (*)(void *, probe_outline *))release_nothing;
    provider.release_cursor = (void (*)(void *, probe_cursor *))release_nothing;
    provider.release_refusal = (void (*)(void *, weivel_standard_service_refusal *))release_nothing;
    return provider;
}

static uint64_t export_probe(couple *made) {
    const char *capabilities[1] = {"probe"};
    weivel_standard_host_export planned;
    weivel_standard_wire_engine_provider described;
    uint64_t export_id = 0;
    uint64_t provider_id = 0;
    memset(&planned, 0, sizeof planned);
    planned.capabilities = capabilities;
    planned.capability_count = 1;
    CHECK(made->exporter.api->export_capabilities(made->exporter.engine, &planned, &export_id) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    memset(&described, 0, sizeof described);
    described.size = (uint32_t)sizeof described;
    described.capability = "probe";
    described.import_name = "fixture";
    described.identity = "fixture.identity";
    described.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE;
    described.definition = &made->provider;
    CHECK(made->exporter.api->provide(made->exporter.engine, export_id, &described, &provider_id) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    return export_id;
}

static couple *make_couple(void) {
    couple *made = calloc(1, sizeof *made);
    make_side(&made->exporter, &made->importer);
    make_side(&made->importer, &made->exporter);
    made->provider = provider_of(made);
    open_side(&made->exporter, WEIVEL_STANDARD_WIRE_ENGINE_ROLE_ACCEPTED, export_probe(made), 0x41);
    open_side(&made->importer, WEIVEL_STANDARD_WIRE_ENGINE_ROLE_CONNECTED, 0, 0x42);
    while (pass_held(&made->importer) | pass_held(&made->exporter)) {
    }
    made->exporter.linked = 1;
    made->importer.linked = 1;
    drain(&made->importer);
    CHECK(made->importer.mirror != 0);
    return made;
}

static void free_couple(couple *made) {
    made->importer.api->end(made->importer.engine, made->importer.connection, 0, NULL);
    made->exporter.api->end(made->exporter.engine, made->exporter.connection, 0, NULL);
    drain(&made->importer);
    drain(&made->exporter);
    CHECK(made->importer.api->destroy(made->importer.engine) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(made->exporter.api->destroy(made->exporter.engine) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    free(made);
}

/** Makes one call and answers its status, or a status no call has when it never came back. */
typedef uint32_t (*one_call)(couple *made);

#define NEVER_CAME_BACK UINT32_MAX

static const probe *stand_in_of(couple *made) {
    const void *definition = NULL;
    made->importer.api->stand_in(made->importer.engine, made->importer.mirror, &definition);
    return definition;
}

static uint32_t call_scalars(couple *made) {
    const probe *mirror = stand_in_of(made);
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
    const probe *mirror = stand_in_of(made);
    const char *keys[1] = {"key"};
    const uint8_t bytes[1] = {1};
    const char *found = NULL;
    return mirror == NULL
               ? WEIVEL_STATUS_OUT_OF_MEMORY
               : (uint32_t)mirror->find(mirror->context, "a key", keys, 1, bytes, sizeof bytes, &found, NULL);
}

static size_t scalars_operation(void) {
    const weivel_standard_description *described = wire_probe_description();
    size_t at = 0;
    while (strcmp(described->operations[at].name, "scalars") != 0) {
        at++;
    }
    return at;
}

/** The call of a binding, whose answer is a record. */
static uint32_t call_staged(couple *made) {
    side *importer = &made->importer;
    uint8_t inputs[36] = {0};
    weivel_standard_wire_engine_area area;
    uint64_t call = 0;
    memset(&area, 0, sizeof area);
    area.size = (uint32_t)sizeof area;
    area.in = inputs;
    area.in_capacity = sizeof inputs;
    if (importer->api->call(importer->engine, &area, importer->mirror, (uint32_t)scalars_operation(), 0, &call) !=
        WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    made->failed = weivel_standard_memory_failed();
    weivel_standard_memory_fail_at(0);
    drain(importer);
    return importer->answered_count == 1 && importer->answered_call == call ? importer->answered_status
                                                                            : NEVER_CAME_BACK;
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
    tried.made = make_couple();
    flag_initialise(&tried.returned);
    CHECK(thread_start(&thread, attempt_on_thread, &tried));
    if (!came_back(&tried.returned)) {
        fprintf(stderr, "%s waits for ever once allocation %llu failed\n", name, (unsigned long long)failing);
        exit(1);
    }
    thread_join(&thread);
    flag_destroy(&tried.returned);
    if (tried.status == NEVER_CAME_BACK) {
        fprintf(stderr, "%s was never answered once allocation %llu failed\n", name, (unsigned long long)failing);
    }
    CHECK(tried.status != NEVER_CAME_BACK);
    CHECK(tried.failed || (tried.status == WEIVEL_STATUS_OK && tried.made->provider_calls == 1));
    free_couple(tried.made);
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
