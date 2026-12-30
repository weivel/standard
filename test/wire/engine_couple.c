#include "engine_couple.h"

#include "check.h"
#include "engine_pair.h"
#include "wire_bytes.h"

#include <stdlib.h>
#include <string.h>

#define RECORDS_BYTES 65536u

static int queue_run(void *context, uint64_t run, uint32_t blocking) {
    side *own = context;
    (void)blocking;
    if (own->run_count == COUPLE_MOST_RUNS) {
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
    if (length > own->room) {
        length = own->room;
    }
    if (own->room != SIZE_MAX) {
        own->room -= length;
    }
    if (own->breaks) {
        own->api->end(own->engine, own->connection, WEIVEL_STANDARD_WIRE_ENGINE_WHY_HOST, NULL);
        return length;
    }
    if (own->loses || length == 0) {
        return length;
    }
    own->other->api->feed(own->other->engine, own->other->connection, bytes, length, NULL, NULL, NULL);
    run_queued(own->other);
    pass_an_end_on(own->other, own);
    return length;
}

static void hand_in_once(side *own, const couple_served *served) {
    CHECK(own->api->contract(own->engine, served->capability, served->description, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
}

static void make_side(side *own, side *other, const couple_served *served, couple_hand_in hand_in,
                      const weivel_standard_wire_engine_bounds *bounds) {
    weivel_standard_wire_engine_options options;
    memset(own, 0, sizeof *own);
    own->api = weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    own->other = other;
    own->room = SIZE_MAX;
    memset(&options, 0, sizeof options);
    options.size = (uint32_t)sizeof options;
    options.version = WEIVEL_STANDARD_WIRE_ENGINE_VERSION;
    options.submit = queue_run;
    options.submit_context = own;
    options.bounds = bounds;
    CHECK(own->api->create(&options, &own->engine) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    hand_in(own, served);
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
    if (wire_get_u32(record) == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR) {
        own->mirror = entry_of_mirror(record, &own->mirror_group);
        own->api->mirrored(own->engine, own->mirror_group,
                           own->refuses_mirrors ? WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_REFUSED
                                                : WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_ACTIVE);
    } else if (wire_get_u32(record) == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_PROVIDER_IDLE) {
        own->idle_count++;
    } else if (wire_get_u32(record) == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ANSWERED) {
        CHECK(own->answered_count < COUPLE_MOST_ANSWERS);
        own->answered_calls[own->answered_count] = wire_get_u64(record + 8);
        own->answered_statuses[own->answered_count++] = wire_get_u32(record + 16);
    }
}

void couple_drain(side *own) {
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

static weivel_status open_a_cursor(void *context, const char *label, probe_cursor **cursor,
                                   weivel_standard_service_refusal *refusal) {
    (void)label;
    (void)refusal;
    *cursor = (probe_cursor *)&((couple *)context)->provider_calls;
    ((couple *)context)->provider_calls++;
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
    provider.open = open_a_cursor;
    provider.release_reflection = (void (*)(void *, probe_reflection *))release_nothing;
    provider.release_tree = (void (*)(void *, weivel_standard_value_tree *))release_nothing;
    provider.release_outline = (void (*)(void *, probe_outline *))release_nothing;
    provider.release_cursor = (void (*)(void *, probe_cursor *))release_nothing;
    provider.release_refusal = (void (*)(void *, weivel_standard_service_refusal *))release_nothing;
    return provider;
}

static uint64_t provide(couple *made, const couple_served *served, const char *import_name) {
    weivel_standard_wire_engine_provider described;
    uint64_t provider_id = 0;
    memset(&described, 0, sizeof described);
    described.size = (uint32_t)sizeof described;
    described.capability = served->capability;
    described.import_name = import_name;
    described.identity = import_name;
    described.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE;
    described.definition = served->definition;
    CHECK(made->exporter.api->provide(made->exporter.engine, made->export_id, &described, &provider_id) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    return provider_id;
}

static void export_served(couple *made, const couple_served *served) {
    weivel_standard_host_export planned;
    memset(&planned, 0, sizeof planned);
    planned.capabilities = &served->capability;
    planned.capability_count = 1;
    CHECK(made->exporter.api->export_capabilities(made->exporter.engine, &planned, &made->export_id) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    made->provider_id = provide(made, served, "fixture");
}

static couple_served served_probe(const couple *made) {
    couple_served served;
    served.capability = "probe";
    served.description = wire_probe_description();
    served.definition = &made->provider;
    return served;
}

uint64_t couple_provide_again(couple *made, const char *import_name) {
    couple_served served = served_probe(made);
    return provide(made, &served, import_name);
}

static couple *join(couple *made, const couple_served *served, couple_hand_in hand_in,
                    const weivel_standard_wire_engine_bounds *exporter_bounds,
                    const weivel_standard_wire_engine_bounds *importer_bounds) {
    make_side(&made->exporter, &made->importer, served, hand_in, exporter_bounds);
    make_side(&made->importer, &made->exporter, served, hand_in, importer_bounds);
    export_served(made, served);
    open_side(&made->exporter, WEIVEL_STANDARD_WIRE_ENGINE_ROLE_ACCEPTED, made->export_id, 0x41);
    open_side(&made->importer, WEIVEL_STANDARD_WIRE_ENGINE_ROLE_CONNECTED, 0, 0x42);
    while (pass_held(&made->importer) | pass_held(&made->exporter)) {
    }
    made->exporter.linked = 1;
    made->importer.linked = 1;
    couple_drain(&made->importer);
    CHECK(made->importer.mirror != 0);
    return made;
}

couple *couple_make_serving(const couple_served *served, const weivel_standard_wire_engine_bounds *exporter_bounds,
                            const weivel_standard_wire_engine_bounds *importer_bounds) {
    return join(calloc(1, sizeof(couple)), served, hand_in_once, exporter_bounds, importer_bounds);
}

static couple *join_the_probe(couple_hand_in hand_in, const weivel_standard_wire_engine_bounds *exporter_bounds,
                              const weivel_standard_wire_engine_bounds *importer_bounds) {
    couple *made = calloc(1, sizeof *made);
    couple_served served = served_probe(made);
    made->provider = provider_of(made);
    return join(made, &served, hand_in, exporter_bounds, importer_bounds);
}

couple *couple_make(const weivel_standard_wire_engine_bounds *exporter_bounds,
                    const weivel_standard_wire_engine_bounds *importer_bounds) {
    return join_the_probe(hand_in_once, exporter_bounds, importer_bounds);
}

couple *couple_make_handing_in(couple_hand_in hand_in) {
    return join_the_probe(hand_in, NULL, NULL);
}

void couple_hold(side *own) {
    own->linked = 0;
}

void couple_pass_held(side *own) {
    own->linked = 1;
    pass_held(own);
    run_queued(own->other);
    pass_an_end_on(own->other, own);
}

void couple_unblock(side *own) {
    own->room = SIZE_MAX;
    own->api->writable(own->engine, own->connection);
}

void couple_free(couple *made) {
    made->importer.api->end(made->importer.engine, made->importer.connection, 0, NULL);
    made->exporter.api->end(made->exporter.engine, made->exporter.connection, 0, NULL);
    couple_drain(&made->importer);
    couple_drain(&made->exporter);
    CHECK(made->importer.api->destroy(made->importer.engine) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(made->exporter.api->destroy(made->exporter.engine) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    free(made);
}

const probe *couple_stand_in(couple *made) {
    const void *definition = NULL;
    made->importer.api->stand_in(made->importer.engine, made->importer.mirror, &definition);
    return definition;
}

static uint32_t scalars_operation(void) {
    const weivel_standard_description *described = wire_probe_description();
    uint32_t at = 0;
    while (strcmp(described->operations[at].name, "scalars") != 0) {
        at++;
    }
    return at;
}

weivel_standard_wire_engine_outcome couple_call_scalars(couple *made, uint64_t *call) {
    side *importer = &made->importer;
    uint8_t inputs[36] = {0};
    weivel_standard_wire_engine_area area;
    memset(&area, 0, sizeof area);
    area.size = (uint32_t)sizeof area;
    area.in = inputs;
    area.in_capacity = sizeof inputs;
    return importer->api->call(importer->engine, &area, importer->mirror, scalars_operation(), 0, call);
}

uint32_t couple_status_of(couple *made, uint64_t call) {
    side *importer = &made->importer;
    size_t at;
    couple_drain(importer);
    for (at = 0; at < importer->answered_count; at++) {
        if (importer->answered_calls[at] == call) {
            return importer->answered_statuses[at];
        }
    }
    return COUPLE_NEVER_ANSWERED;
}
