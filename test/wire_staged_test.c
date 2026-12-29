#include "check.h"
#include "test_threads.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "lock.h"
#include "weivel/wire_engine.h"
#include "weivel/wire_staged.h"
#include "wire_bytes.h"
#include "wire_engine_internal.h"
#include "wire/engine_pair.h"
#include "wire/kinds.h"
#include "wire/probe.h"
#include "wire/samples.h"

/* Staged bytes, written the way a binding writes them. */

typedef struct staged_bytes {
    uint8_t bytes[512];
    size_t length;
} staged_bytes;

static void put_u32(staged_bytes *staged, uint32_t value) {
    wire_put_u32(staged->bytes + staged->length, value);
    staged->length += 4;
}

static void put_u64(staged_bytes *staged, uint64_t value) {
    wire_put_u64(staged->bytes + staged->length, value);
    staged->length += 8;
}

static void put_f64(staged_bytes *staged, double value) {
    uint64_t bits;
    memcpy(&bits, &value, sizeof bits);
    put_u64(staged, bits);
}

static void put_text(staged_bytes *staged, const char *text) {
    if (text == NULL) {
        put_u32(staged, WEIVEL_STANDARD_WIRE_STAGED_NULL);
        return;
    }
    put_u32(staged, (uint32_t)strlen(text));
    memcpy(staged->bytes + staged->length, text, strlen(text));
    staged->length += strlen(text);
}

static double get_f64(const uint8_t *at) {
    uint64_t bits = wire_get_u64(at);
    double value;
    memcpy(&value, &bits, sizeof value);
    return value;
}

static staged_bytes scalars_inputs(uint32_t flags, uint64_t big, int64_t delta, double ratio, uint64_t amount) {
    staged_bytes staged;
    staged.length = 0;
    put_u32(&staged, flags);
    put_u64(&staged, big);
    put_u64(&staged, (uint64_t)delta);
    put_f64(&staged, ratio);
    put_u64(&staged, amount);
    return staged;
}

/* The codec, on the probe's contract. */

typedef struct staged_codec {
    weivel_standard_wire_contract *contract;
    engine_staging staging;
    engine *engine;
} staged_codec;

static int codec_make(staged_codec *codec, weivel_standard_wire_engine **handle,
                      const weivel_standard_wire_engine_functions *api) {
    weivel_standard_wire_engine_options options;
    memset(&options, 0, sizeof options);
    options.size = (uint32_t)sizeof options;
    options.version = WEIVEL_STANDARD_WIRE_ENGINE_VERSION;
    options.submit = (weivel_standard_wire_engine_submit)(void (*)(void))abort;
    options.seed = 7;
    if (api->create(&options, handle) != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        return 0;
    }
    codec->engine = ENGINE_OF(*handle);
    codec->contract = contract_of(wire_probe_description());
    engine_staging_begin(&codec->staging, codec->engine, NULL);
    return codec->contract != NULL;
}

static weivel_status stage(staged_codec *codec, size_t operation, weivel_standard_wire_part part, void *const *arguments,
                           weivel_standard_wire_buffer *buffer) {
    memset(buffer, 0, sizeof *buffer);
    buffer->size = (uint32_t)sizeof *buffer;
    return wire_staged_encode(codec->contract, operation, part, arguments, &codec->staging.handles,
                              &codec->staging.staged, NULL, buffer, NULL);
}

static weivel_status unstage(staged_codec *codec, size_t operation, weivel_standard_wire_part part,
                             const uint8_t *bytes, size_t length, void *const *arguments, void **storages) {
    return wire_staged_decode(codec->contract, operation, part, bytes, length, arguments, &codec->staging.handles,
                              &codec->staging.staged, NULL, storages, NULL);
}

static void release_storages(void **storages, size_t count) {
    size_t at;
    for (at = 0; at < count; at++) {
        weivel_standard_wire_storage_release(storages[at]);
    }
}

static void check_scalars_stage_as_the_form_says(void) {
    const weivel_standard_wire_engine_functions *api = weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    weivel_standard_wire_engine *handle = NULL;
    staged_codec codec;
    uint32_t flags = 0x0F;
    uint64_t big = 21;
    int64_t delta = -5;
    double ratio = 3.5;
    size_t amount = 9;
    void *arguments[10] = {&flags, &big, &delta, &ratio, &amount, NULL, NULL, NULL, NULL, NULL};
    staged_bytes expected = scalars_inputs(0x0F, 21, -5, 3.5, 9);
    weivel_standard_wire_buffer buffer;
    uint32_t read_flags = 0;
    uint64_t read_big = 0;
    int64_t read_delta = 0;
    double read_ratio = 0;
    size_t read_amount = 0;
    void *read[10] = {&read_flags, &read_big, &read_delta, &read_ratio, &read_amount, NULL, NULL, NULL, NULL, NULL};
    void *storages[10];
    CHECK(codec_make(&codec, &handle, api));
    CHECK(stage(&codec, PROBE_SCALARS, WEIVEL_STANDARD_WIRE_INPUTS, arguments, &buffer) == WEIVEL_STATUS_OK);
    CHECK(buffer.length == expected.length && memcmp(buffer.bytes, expected.bytes, expected.length) == 0);
    CHECK(unstage(&codec, PROBE_SCALARS, WEIVEL_STANDARD_WIRE_INPUTS, expected.bytes, expected.length, read,
                  storages) == WEIVEL_STATUS_OK);
    CHECK(read_flags == 0x0F && read_big == 21 && read_delta == -5 && read_ratio == 3.5 && read_amount == 9);
    release_storages(storages, 10);
    CHECK(unstage(&codec, PROBE_SCALARS, WEIVEL_STANDARD_WIRE_INPUTS, expected.bytes, expected.length - 1, read,
                  storages) == WEIVEL_STATUS_MALFORMED);
    weivel_standard_wire_buffer_release(&buffer);
    weivel_standard_wire_contract_release(codec.contract);
    engine_staging_end(&codec.staging);
    api->destroy(handle);
}

static void check_texts_stage_null_apart_from_empty(void) {
    const weivel_standard_wire_engine_functions *api = weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    weivel_standard_wire_engine *handle = NULL;
    staged_codec codec;
    const char *key = NULL;
    const char *keys[2] = {"first", ""};
    const char *const *key_list = keys;
    size_t key_count = 2;
    const uint8_t *bytes = NULL;
    size_t length = 0;
    void *arguments[7] = {&key, &key_list, &key_count, &bytes, &length, NULL, NULL};
    staged_bytes expected;
    weivel_standard_wire_buffer buffer;
    const char *read_key = "unset";
    const char *const *read_keys = NULL;
    size_t read_count = 0;
    const uint8_t *read_bytes = (const uint8_t *)"unset";
    size_t read_length = 7;
    void *read[7] = {&read_key, &read_keys, &read_count, &read_bytes, &read_length, NULL, NULL};
    void *storages[7];
    expected.length = 0;
    put_text(&expected, NULL);
    put_u32(&expected, 2);
    put_text(&expected, "first");
    put_text(&expected, "");
    put_u32(&expected, WEIVEL_STANDARD_WIRE_STAGED_NULL);
    CHECK(codec_make(&codec, &handle, api));
    CHECK(stage(&codec, PROBE_FIND, WEIVEL_STANDARD_WIRE_INPUTS, arguments, &buffer) == WEIVEL_STATUS_OK);
    CHECK(buffer.length == expected.length && memcmp(buffer.bytes, expected.bytes, expected.length) == 0);
    CHECK(unstage(&codec, PROBE_FIND, WEIVEL_STANDARD_WIRE_INPUTS, expected.bytes, expected.length, read, storages) ==
          WEIVEL_STATUS_OK);
    CHECK(read_key == NULL && read_count == 2 && strcmp(read_keys[0], "first") == 0 && read_keys[1][0] == 0);
    CHECK(read_bytes == NULL && read_length == 0);
    release_storages(storages, 7);
    expected.bytes[4 + 4 + 4] = 0xC0;
    CHECK(unstage(&codec, PROBE_FIND, WEIVEL_STANDARD_WIRE_INPUTS, expected.bytes, expected.length, read, storages) ==
          WEIVEL_STATUS_MALFORMED);
    wire_put_u32(expected.bytes + 4, 1000);
    CHECK(unstage(&codec, PROBE_FIND, WEIVEL_STANDARD_WIRE_INPUTS, expected.bytes, expected.length, read, storages) ==
          WEIVEL_STATUS_MALFORMED);
    weivel_standard_wire_buffer_release(&buffer);
    weivel_standard_wire_contract_release(codec.contract);
    engine_staging_end(&codec.staging);
    api->destroy(handle);
}

static void check_a_whole_sample_round_trips(void) {
    const weivel_standard_wire_engine_functions *api = weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    weivel_standard_wire_engine *handle = NULL;
    staged_codec codec;
    probe_sample samples[2];
    size_t at;
    CHECK(codec_make(&codec, &handle, api));
    samples[0] = full_sample();
    samples[1] = empty_sample();
    for (at = 0; at < 2; at++) {
        const probe_sample *sample = &samples[at];
        probe_sample read;
        void *arguments[3] = {&sample, NULL, NULL};
        const probe_sample *read_pointer = &read;
        void *read_arguments[3] = {&read_pointer, NULL, NULL};
        void *storages[3];
        weivel_standard_wire_buffer buffer;
        memset(&read, 0, sizeof read);
        read.size = (uint32_t)sizeof read;
        CHECK(stage(&codec, PROBE_REFLECT, WEIVEL_STANDARD_WIRE_INPUTS, arguments, &buffer) == WEIVEL_STATUS_OK);
        CHECK(unstage(&codec, PROBE_REFLECT, WEIVEL_STANDARD_WIRE_INPUTS, buffer.bytes, buffer.length,
                      read_arguments, storages) == WEIVEL_STATUS_OK);
        CHECK(samples_equal(sample, read_pointer));
        release_storages(storages, 3);
        weivel_standard_wire_buffer_release(&buffer);
    }
    weivel_standard_wire_contract_release(codec.contract);
    engine_staging_end(&codec.staging);
    api->destroy(handle);
}

/* HOST and HOST_NATIVE serving, over an engine pair. */

/** What the exporter's binding saw and answers with, guarded by the side's lock where the drain writes it. */
typedef struct host_binding {
    uint32_t serving;
    uint64_t adopted_reference;
    uint64_t adopted_generation;
    uint64_t stepped_cursor;
    uint64_t released_token;
    uint64_t released_connection;
    uint32_t released_capability;
    uint32_t released_operation;
    uint64_t let_go_token;
    uint64_t let_go_reference;
    uint8_t answered[512];
    size_t answered_length;
    uint32_t adopted_served;
    /** A bit per capability index a SERVE of HOST_TOKEN named. */
    uint32_t capabilities_served;
    guarded_flag gated_seen;
    guarded_flag gate;
    /** 1 to leave each step unanswered, its call kept in `held_step`. */
    int holds_steps;
    uint64_t held_step;
} host_binding;

#define HOST_TOKEN 77u
#define CURSOR_TOKEN 900u
#define SERVE_INPUTS 44u
#define ADOPTED_TOKEN 55u
#define GATED_TOKEN 56u

static void answer_staged(pair_side *side, uint64_t call, uint32_t status, const staged_bytes *staged) {
    weivel_standard_wire_engine_area area;
    memset(&area, 0, sizeof area);
    area.size = (uint32_t)sizeof area;
    area.in = staged->bytes;
    area.in_capacity = staged->length;
    CHECK(side->api->answer(side->engine, &area, call, status) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
}

/** Answers `scalars`, its `grown` 10 higher per capability index, so a caller sees which capability answered. */
static void serve_scalars_staged(pair_side *side, uint64_t call, uint32_t capability, const uint8_t *inputs) {
    staged_bytes answers;
    answers.length = 0;
    put_u32(&answers, ~wire_get_u32(inputs));
    put_u64(&answers, wire_get_u64(inputs + 4) * 2);
    put_u64(&answers, (uint64_t)(-(int64_t)wire_get_u64(inputs + 12)));
    put_f64(&answers, get_f64(inputs + 20) / 2);
    put_u64(&answers, wire_get_u64(inputs + 28) + 1 + 10u * capability);
    answer_staged(side, call, WEIVEL_STATUS_OK, &answers);
}

static void serve_scalars_natively(pair_side *side, uint64_t call, void **arguments) {
    void *at;
    memcpy(&at, arguments[5], sizeof at);
    *(uint32_t *)at = ~*(const uint32_t *)arguments[0];
    memcpy(&at, arguments[6], sizeof at);
    *(uint64_t *)at = *(const uint64_t *)arguments[1] * 2;
    memcpy(&at, arguments[7], sizeof at);
    *(int64_t *)at = -*(const int64_t *)arguments[2];
    memcpy(&at, arguments[8], sizeof at);
    *(double *)at = *(const double *)arguments[3] / 2;
    memcpy(&at, arguments[9], sizeof at);
    *(size_t *)at = *(const size_t *)arguments[4] + 1;
    CHECK(side->api->answer(side->engine, NULL, call, WEIVEL_STATUS_OK) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
}

static void serve_open(pair_side *side, host_binding *binding, uint64_t call) {
    weivel_standard_wire_engine_adoption adoption;
    staged_bytes answers;
    memset(&adoption, 0, sizeof adoption);
    adoption.size = (uint32_t)sizeof adoption;
    adoption.kind = WEIVEL_STANDARD_WIRE_ENGINE_ADOPT_HANDLE;
    adoption.token = CURSOR_TOKEN;
    adoption.handle_type = "probe_cursor";
    CHECK(side->api->adopt(side->engine, &adoption, &binding->adopted_reference, &binding->adopted_generation) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    answers.length = 0;
    put_u64(&answers, binding->adopted_reference);
    answer_staged(side, call, WEIVEL_STATUS_OK, &answers);
}

static void serve_step(pair_side *side, host_binding *binding, uint64_t call, const uint8_t *inputs) {
    staged_bytes answers;
    uint32_t count = wire_get_u32(inputs + 8);
    const uint8_t *point = inputs + 12;
    double position = 0;
    uint32_t at;
    binding->stepped_cursor = wire_get_u64(inputs);
    for (at = 0; at < count; at++) {
        point += 4 + wire_get_u32(point);
        position += get_f64(point + 8);
        point += 16;
    }
    answers.length = 0;
    put_f64(&answers, position);
    answer_staged(side, call, WEIVEL_STATUS_OK, &answers);
}

/** Answers the sample it was handed: its staged POINTER less the presence byte is the reflection's staged struct. */
static void serve_reflect(pair_side *side, uint64_t call, const uint8_t *record) {
    staged_bytes answers;
    size_t length = wire_get_u32(record + 4) - (SERVE_INPUTS + 1);
    CHECK(record[SERVE_INPUTS] == 1 && length <= sizeof answers.bytes);
    memcpy(answers.bytes, record + SERVE_INPUTS + 1, length);
    answers.length = length;
    answer_staged(side, call, WEIVEL_STATUS_OK, &answers);
}

static void act_as_host(pair_side *side, const uint8_t *record) {
    host_binding *binding = side->user;
    uint32_t kind = wire_get_u32(record);
    if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_SERVE && wire_get_u64(record + 16) == ADOPTED_TOKEN) {
        staged_bytes nothing;
        nothing.length = 0;
        CHECK(wire_get_u32(record + 24) == 0 && wire_get_u32(record + 28) == 0);
        CHECK(wire_get_u64(record + SERVE_INPUTS) == 3);
        weivel_standard_lock_acquire(side->lock);
        binding->adopted_served++;
        weivel_standard_lock_release(side->lock);
        answer_staged(side, wire_get_u64(record + 8), WEIVEL_STATUS_OK, &nothing);
    } else if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_SERVE && wire_get_u64(record + 16) == GATED_TOKEN) {
        staged_bytes nothing;
        nothing.length = 0;
        weivel_standard_lock_acquire(side->lock);
        binding->adopted_served++;
        weivel_standard_lock_release(side->lock);
        flag_set(&binding->gated_seen);
        wait_for(&binding->gate);
        answer_staged(side, wire_get_u64(record + 8), WEIVEL_STATUS_OK, &nothing);
    } else if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_SERVE) {
        uint64_t call = wire_get_u64(record + 8);
        uint32_t capability = wire_get_u32(record + 24);
        uint32_t operation = wire_get_u32(record + 28);
        uint64_t native = wire_get_u64(record + 36);
        CHECK(wire_get_u64(record + 16) == HOST_TOKEN && capability < 32);
        weivel_standard_lock_acquire(side->lock);
        binding->capabilities_served |= 1u << (capability % 32);
        weivel_standard_lock_release(side->lock);
        CHECK((native != 0) == (binding->serving == WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST_NATIVE));
        if (operation == PROBE_SCALARS && native != 0) {
            serve_scalars_natively(side, call, (void **)(uintptr_t)native);
        } else if (operation == PROBE_SCALARS) {
            serve_scalars_staged(side, call, capability, record + SERVE_INPUTS);
        } else if (operation == PROBE_OPEN) {
            serve_open(side, binding, call);
        } else if (operation == PROBE_STEP && binding->holds_steps) {
            binding->held_step = call;
            flag_set(&binding->gated_seen);
        } else if (operation == PROBE_STEP) {
            serve_step(side, binding, call, record + SERVE_INPUTS);
        } else if (operation == PROBE_REFLECT) {
            serve_reflect(side, call, record);
        }
    } else if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RELEASE) {
        weivel_standard_lock_acquire(side->lock);
        binding->released_connection = wire_get_u64(record + 16);
        binding->released_capability = wire_get_u32(record + 24);
        binding->released_operation = wire_get_u32(record + 28);
        binding->released_token = wire_get_u64(record + 32);
        weivel_standard_lock_release(side->lock);
    } else if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LET_GO) {
        weivel_standard_lock_acquire(side->lock);
        binding->let_go_token = wire_get_u64(record + 8);
        binding->let_go_reference = wire_get_u64(record + 16);
        weivel_standard_lock_release(side->lock);
    } else if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ANSWERED) {
        size_t length = wire_get_u32(record + 4);
        weivel_standard_lock_acquire(side->lock);
        if (length <= sizeof binding->answered) {
            memcpy(binding->answered, record, length);
            binding->answered_length = length;
        }
        weivel_standard_lock_release(side->lock);
    }
}

/**
 * Stands `count` capabilities, each described by `description`, as one provider of the exporter served `serving`;
 * the importer holds their contracts too.
 */
static int stand_served_list(pair *made, const char *const *capabilities, const void *const *definitions,
                             size_t count, const weivel_standard_description *description, uint32_t serving) {
    weivel_standard_host_export planned;
    weivel_standard_wire_engine_provider provider;
    uint64_t id = 0;
    size_t at;
    made->importer.forgets = 1;
    for (at = 0; at < count; at++) {
        CHECK(made->exporter.api->contract(made->exporter.engine, capabilities[at], description, NULL) ==
              WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        CHECK(made->importer.api->contract(made->importer.engine, capabilities[at], description, NULL) ==
              WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    }
    memset(&planned, 0, sizeof planned);
    planned.capabilities = capabilities;
    planned.capability_count = count;
    CHECK(made->exporter.api->export_capabilities(made->exporter.engine, &planned, &made->exporter.export_id) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    memset(&provider, 0, sizeof provider);
    provider.size = (uint32_t)sizeof provider;
    provider.import_name = "fixture";
    provider.identity = "fixture.identity";
    provider.serving = serving;
    provider.token = HOST_TOKEN;
    provider.capabilities = capabilities;
    provider.definitions = definitions;
    provider.capability_count = count;
    CHECK(made->exporter.api->provide(made->exporter.engine, made->exporter.export_id, &provider, &id) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    return pair_open(made, PAIR_SECRET, PAIR_SECRET) &&
           pair_await_records(&made->importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR, 1);
}

/** Stands `capability` as one provider of the exporter, served `serving`; the importer holds its contract too. */
static int stand_served_as(pair *made, const char *capability, const weivel_standard_description *description,
                           uint32_t serving, const void *definition) {
    const char *capabilities[1];
    const void *definitions[1];
    capabilities[0] = capability;
    definitions[0] = definition;
    return stand_served_list(made, capabilities, definitions, 1, description, serving);
}

static int stand_served(pair *made, uint32_t serving, const void *definition) {
    return stand_served_as(made, "probe", wire_probe_description(), serving, definition);
}

static const probe *mirror_of(pair *made) {
    const void *definition = NULL;
    made->importer.api->stand_in(made->importer.engine, made->importer.mirrors[0], &definition);
    return definition;
}

static void check_scalars_cross(const probe *mirror) {
    uint32_t inverted = 0;
    uint64_t doubled = 0;
    int64_t negated = 0;
    double half = 0;
    size_t grown = 0;
    CHECK(mirror->scalars(mirror->context, 0x0F, 21, -5, 3.5, 9, &inverted, &doubled, &negated, &half, &grown) ==
          WEIVEL_STATUS_OK);
    CHECK(inverted == ~0x0Fu && doubled == 42 && negated == 5 && half == 1.75 && grown == 10);
}

static void check_a_host_provider_answers_staged(void) {
    pair made;
    host_binding binding;
    const probe *mirror;
    probe_cursor *cursor = NULL;
    probe_point points[2] = {{"a", 1, 0.25}, {"b", 2, 0.5}};
    double position = 0;
    memset(&binding, 0, sizeof binding);
    binding.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST;
    CHECK(pair_make(&made, NULL));
    made.exporter.user = &binding;
    made.exporter.on_record = act_as_host;
    CHECK(stand_served(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST, NULL));
    mirror = mirror_of(&made);
    CHECK(mirror != NULL);
    if (mirror != NULL) {
        check_scalars_cross(mirror);
        CHECK(mirror->open(mirror->context, "walk", &cursor, NULL) == WEIVEL_STATUS_OK && cursor != NULL);
        CHECK(mirror->step(mirror->context, cursor, points, 2, &position) == WEIVEL_STATUS_OK && position == 0.75);
        CHECK(binding.stepped_cursor == binding.adopted_reference && binding.adopted_reference != 0);
        mirror->release_cursor(mirror->context, cursor);
        CHECK(pair_await_records(&made.exporter, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LET_GO, 1));
        weivel_standard_lock_acquire(made.exporter.lock);
        CHECK(binding.released_token == CURSOR_TOKEN && binding.released_operation == PROBE_RELEASE_CURSOR &&
              binding.released_capability == 0 && binding.released_connection == made.exporter.connection &&
              binding.released_connection != 0);
        CHECK(binding.let_go_token == CURSOR_TOKEN && binding.let_go_reference == binding.adopted_reference);
        weivel_standard_lock_release(made.exporter.lock);
    }
    pair_free(&made);
}

static void check_a_native_provider_answers_in_c_memory(void) {
    pair made;
    host_binding binding;
    const probe *mirror;
    memset(&binding, 0, sizeof binding);
    binding.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST_NATIVE;
    CHECK(pair_make(&made, NULL));
    made.exporter.user = &binding;
    made.exporter.on_record = act_as_host;
    CHECK(stand_served(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST_NATIVE, NULL));
    mirror = mirror_of(&made);
    CHECK(mirror != NULL);
    if (mirror != NULL) {
        check_scalars_cross(mirror);
        CHECK(pair_records(&made.exporter, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_SERVE) == 1);
    }
    pair_free(&made);
}

/** Calls `scalars` on the importer's stand-in for `capability`, answering the `grown` it was answered. */
static size_t scalars_grown_through(pair *made, const char *capability) {
    const void *definition = NULL;
    const probe *mirror;
    uint32_t inverted = 0;
    uint64_t doubled = 0;
    int64_t negated = 0;
    double half = 0;
    size_t grown = 0;
    CHECK(made->importer.api->stand_in(made->importer.engine, pair_mirror_named(&made->importer, capability),
                                       &definition) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    mirror = definition;
    if (mirror == NULL) {
        return 0;
    }
    CHECK(mirror->scalars(mirror->context, 0x0F, 21, -5, 3.5, 9, &inverted, &doubled, &negated, &half, &grown) ==
          WEIVEL_STATUS_OK);
    return grown;
}

/**
 * A HOST provider of two capabilities under one token: each SERVE names the index of the capability called in the
 * provider's list, so the binding answers each caller as the capability it called.
 */
static void check_a_host_provider_of_two_capabilities_names_each(void) {
    static const char *const capabilities[2] = {"probe", "twin"};
    static const void *const definitions[2] = {NULL, NULL};
    pair made;
    host_binding binding;
    memset(&binding, 0, sizeof binding);
    binding.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST;
    CHECK(pair_make(&made, NULL));
    made.exporter.user = &binding;
    made.exporter.on_record = act_as_host;
    CHECK(stand_served_list(&made, capabilities, definitions, 2, wire_probe_description(),
                            WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST));
    CHECK(scalars_grown_through(&made, "twin") == 20);
    CHECK(scalars_grown_through(&made, "probe") == 10);
    weivel_standard_lock_acquire(made.exporter.lock);
    CHECK(binding.capabilities_served == 3u);
    weivel_standard_lock_release(made.exporter.lock);
    pair_free(&made);
}

/**
 * A HOST provider of two capabilities under one token: the RELEASE of a handle the second capability answered names
 * that capability's index, so the binding runs that capability's release.
 */
static void check_a_release_names_the_capability_that_answered(void) {
    static const char *const capabilities[2] = {"probe", "twin"};
    static const void *const definitions[2] = {NULL, NULL};
    pair made;
    host_binding binding;
    const void *definition = NULL;
    const probe *twin;
    probe_cursor *cursor = NULL;
    memset(&binding, 0, sizeof binding);
    binding.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST;
    CHECK(pair_make(&made, NULL));
    made.exporter.user = &binding;
    made.exporter.on_record = act_as_host;
    CHECK(stand_served_list(&made, capabilities, definitions, 2, wire_probe_description(),
                            WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST));
    CHECK(made.importer.api->stand_in(made.importer.engine, pair_mirror_named(&made.importer, "twin"), &definition) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    twin = definition;
    if (twin != NULL) {
        CHECK(twin->open(twin->context, "walk", &cursor, NULL) == WEIVEL_STATUS_OK && cursor != NULL);
    }
    if (cursor != NULL) {
        twin->release_cursor(twin->context, cursor);
        CHECK(pair_await_records(&made.exporter, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LET_GO, 1));
        weivel_standard_lock_acquire(made.exporter.lock);
        CHECK(binding.released_connection == made.exporter.connection && binding.released_connection != 0);
        CHECK(binding.released_capability == 1 && binding.released_operation == PROBE_RELEASE_CURSOR &&
              binding.released_token == CURSOR_TOKEN);
        weivel_standard_lock_release(made.exporter.lock);
    }
    pair_free(&made);
}

/**
 * A HOST provider's staged reflection, decoded into a block the engine encodes from and then frees; LeakSanitizer
 * reports the block when it is kept.
 */
static void check_a_host_reflection_leaves_no_block(void) {
    pair made;
    host_binding binding;
    const probe *mirror;
    probe_sample sample = full_sample();
    probe_reflection reflection;
    memset(&binding, 0, sizeof binding);
    binding.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST;
    memset(&reflection, 0, sizeof reflection);
    reflection.size = (uint32_t)sizeof reflection;
    CHECK(pair_make(&made, NULL));
    made.exporter.user = &binding;
    made.exporter.on_record = act_as_host;
    CHECK(stand_served(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST, NULL));
    mirror = mirror_of(&made);
    CHECK(mirror != NULL);
    if (mirror != NULL) {
        CHECK(mirror->reflect(mirror->context, &sample, &reflection, NULL) == WEIVEL_STATUS_OK);
        CHECK(samples_equal(&sample, &reflection.sample));
        mirror->release_reflection(mirror->context, &reflection);
    }
    pair_free(&made);
}

/* A binding's own calls. */

static weivel_status scalars_in_c(void *context, uint32_t flags, uint64_t big, int64_t delta, double ratio,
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

static weivel_status reflect_in_c(void *context, const probe_sample *sample, probe_reflection *reflection,
                                  weivel_standard_service_refusal *refusal) {
    (void)context;
    (void)refusal;
    reflection->sample = *sample;
    return WEIVEL_STATUS_OK;
}

static void release_in_c(void *context, void *answer) {
    (void)context;
    (void)answer;
}

static probe c_probe(void) {
    probe made;
    memset(&made, 0, sizeof made);
    made.size = (uint32_t)sizeof made;
    made.scalars = scalars_in_c;
    made.reflect = reflect_in_c;
    made.release_reflection = (void (*)(void *, probe_reflection *))release_in_c;
    made.release_tree = (void (*)(void *, weivel_standard_value_tree *))release_in_c;
    made.release_outline = (void (*)(void *, probe_outline *))release_in_c;
    made.release_cursor = (void (*)(void *, probe_cursor *))release_in_c;
    made.release_refusal = (void (*)(void *, weivel_standard_service_refusal *))release_in_c;
    return made;
}

/** The scalars' ANSWERED record of `call`, staged as the form says. */
static void check_scalars_answered(const host_binding *binding, uint64_t call) {
    const uint8_t *record = binding->answered;
    CHECK(binding->answered_length == 8 + 12 + 36);
    CHECK(wire_get_u64(record + 8) == call && wire_get_u32(record + 16) == WEIVEL_STATUS_OK);
    CHECK(wire_get_u32(record + 20) == ~0x0Fu && wire_get_u64(record + 24) == 42);
    CHECK((int64_t)wire_get_u64(record + 32) == 5 && get_f64(record + 40) == 1.75 && wire_get_u64(record + 48) == 10);
}

static weivel_standard_wire_engine_area area_of(staged_bytes *staged) {
    weivel_standard_wire_engine_area area;
    memset(&area, 0, sizeof area);
    area.size = (uint32_t)sizeof area;
    area.in = staged->bytes;
    area.in_capacity = staged->length;
    return area;
}

static void check_a_binding_calls_a_mirror_and_invokes_c(void) {
    pair made;
    host_binding binding;
    probe provider = c_probe();
    staged_bytes inputs = scalars_inputs(0x0F, 21, -5, 3.5, 9);
    weivel_standard_wire_engine_area area = area_of(&inputs);
    uint64_t call = 0;
    memset(&binding, 0, sizeof binding);
    CHECK(pair_make(&made, NULL));
    made.importer.user = &binding;
    made.importer.on_record = act_as_host;
    CHECK(stand_served(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE, &provider));
    CHECK(made.importer.api->call(made.importer.engine, &area, made.importer.mirrors[0], PROBE_SCALARS, 0, &call) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(pair_await_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ANSWERED, 1));
    weivel_standard_lock_acquire(made.importer.lock);
    check_scalars_answered(&binding, call);
    weivel_standard_lock_release(made.importer.lock);
    CHECK(made.importer.api->invoke(made.importer.engine, &area, &provider, wire_probe_description(), PROBE_SCALARS,
                                    &call) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(pair_await_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ANSWERED, 2));
    weivel_standard_lock_acquire(made.importer.lock);
    check_scalars_answered(&binding, call);
    weivel_standard_lock_release(made.importer.lock);
    inputs.length--;
    area = area_of(&inputs);
    CHECK(made.importer.api->call(made.importer.engine, &area, made.importer.mirrors[0], PROBE_SCALARS, 0, &call) ==
          WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED);
    CHECK(made.importer.api->call(made.importer.engine, &area, made.importer.mirrors[0], PROBE_RELEASE_CURSOR, 0,
                                  &call) == WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED);
    pair_free(&made);
}

/**
 * A binding's call answered a reflection, which the importer decodes into a block, stages into the ANSWERED record and
 * then frees; LeakSanitizer reports the block when it is kept.
 */
static void check_a_staged_reflection_leaves_no_block(void) {
    const weivel_standard_wire_engine_functions *api = weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    weivel_standard_wire_engine *handle = NULL;
    staged_codec codec;
    pair made;
    host_binding binding;
    probe provider = c_probe();
    probe_sample sample = full_sample();
    const probe_sample *sample_pointer = &sample;
    void *arguments[3] = {&sample_pointer, NULL, NULL};
    weivel_standard_wire_buffer staged;
    weivel_standard_wire_engine_area area;
    uint64_t call = 0;
    CHECK(codec_make(&codec, &handle, api));
    CHECK(stage(&codec, PROBE_REFLECT, WEIVEL_STANDARD_WIRE_INPUTS, arguments, &staged) == WEIVEL_STATUS_OK);
    memset(&area, 0, sizeof area);
    area.size = (uint32_t)sizeof area;
    area.in = staged.bytes;
    area.in_capacity = staged.length;
    memset(&binding, 0, sizeof binding);
    CHECK(pair_make(&made, NULL));
    made.importer.user = &binding;
    made.importer.on_record = act_as_host;
    CHECK(stand_served(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE, &provider));
    CHECK(made.importer.api->call(made.importer.engine, &area, made.importer.mirrors[0], PROBE_REFLECT, 0, &call) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(pair_await_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ANSWERED, 1));
    weivel_standard_lock_acquire(made.importer.lock);
    CHECK(wire_get_u64(binding.answered + 8) == call && wire_get_u32(binding.answered + 16) == WEIVEL_STATUS_OK);
    weivel_standard_lock_release(made.importer.lock);
    pair_free(&made);
    weivel_standard_wire_buffer_release(&staged);
    weivel_standard_wire_contract_release(codec.contract);
    engine_staging_end(&codec.staging);
    api->destroy(handle);
}

/* Held answers and received definitions, as a binding holds them. */

static guarded_flag listener_heard;
static guarded_flag loan_released;

static weivel_status lent_hear(void *context, uint64_t value) {
    (void)context;
    if (value == 3) {
        flag_set(&listener_heard);
    }
    return WEIVEL_STATUS_OK;
}

static weivel_status lent_wake(void *context) {
    (void)context;
    return WEIVEL_STATUS_OK;
}

static const listener LENT_LISTENER = {(uint32_t)sizeof(listener), NULL, lent_hear, lent_wake};

static weivel_status lend_on_loan(void *context, uint64_t amount, loan *answer) {
    (void)context;
    answer->lent = &LENT_LISTENER;
    answer->amount = amount;
    return WEIVEL_STATUS_OK;
}

static void release_lent_loan(void *context, loan *answer) {
    (void)context;
    (void)answer;
    flag_set(&loan_released);
}

/** Waits up to ten seconds of the clock for `flag`, where wait_for's millisecond sleeps can last far longer. */
static int await_flag(guarded_flag *flag) {
    time_t deadline = time(NULL) + 10;
    while (!flag_read(flag)) {
        if (time(NULL) > deadline) {
            return 0;
        }
        sleep_milliseconds(1);
    }
    return 1;
}

typedef struct stepping {
    const probe *mirror;
    probe_cursor *cursor;
    weivel_status status;
} stepping;

static void step_on_thread(void *argument) {
    stepping *call = argument;
    double position = 0;
    call->status = call->mirror->step(call->mirror->context, call->cursor, NULL, 0, &position);
}

/** The binding holds a step unanswered: the RELEASE of its cursor is queued once it answered, never beside it. */
static void check_a_host_is_told_of_a_release_after_its_call_with_the_handle(void) {
    pair made;
    host_binding binding;
    stepping call;
    started_thread thread;
    staged_bytes answers;
    memset(&binding, 0, sizeof binding);
    memset(&call, 0, sizeof call);
    binding.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST;
    binding.holds_steps = 1;
    CHECK(pair_make(&made, NULL));
    made.exporter.user = &binding;
    made.exporter.on_record = act_as_host;
    CHECK(stand_served(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST, NULL));
    call.mirror = mirror_of(&made);
    CHECK(call.mirror != NULL && call.mirror->open(call.mirror->context, "walk", &call.cursor, NULL) ==
                                     WEIVEL_STATUS_OK && call.cursor != NULL);
    CHECK(thread_start(&thread, step_on_thread, &call));
    CHECK(await_flag(&binding.gated_seen));
    call.mirror->release_cursor(call.mirror->context, call.cursor);
    sleep_milliseconds(50);
    CHECK(pair_records(&made.exporter, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RELEASE) == 0);
    answers.length = 0;
    put_f64(&answers, 1);
    answer_staged(&made.exporter, binding.held_step, WEIVEL_STATUS_OK, &answers);
    CHECK(pair_await_records(&made.exporter, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RELEASE, 1));
    CHECK(pair_await_records(&made.exporter, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LET_GO, 1));
    thread_join(&thread);
    CHECK(call.status == WEIVEL_STATUS_OK);
    pair_free(&made);
    CHECK(made.exporter.record_counts[WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RELEASE] == 1);
}

/** A binding that closes leaves its step unanswered: nobody is told of the release the step held back. */
static void check_an_engine_destroyed_under_a_call_makes_no_release_it_held_back(void) {
    pair made;
    host_binding binding;
    stepping call;
    started_thread thread;
    memset(&binding, 0, sizeof binding);
    memset(&call, 0, sizeof call);
    binding.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST;
    binding.holds_steps = 1;
    CHECK(pair_make(&made, NULL));
    made.exporter.user = &binding;
    made.exporter.on_record = act_as_host;
    CHECK(stand_served(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST, NULL));
    call.mirror = mirror_of(&made);
    CHECK(call.mirror != NULL && call.mirror->open(call.mirror->context, "walk", &call.cursor, NULL) ==
                                     WEIVEL_STATUS_OK && call.cursor != NULL);
    CHECK(thread_start(&thread, step_on_thread, &call));
    CHECK(await_flag(&binding.gated_seen));
    call.mirror->release_cursor(call.mirror->context, call.cursor);
    CHECK(pair_await_held_back(&made.exporter, 1));
    pair_cut(&made);
    thread_join(&thread);
    CHECK(call.status == WEIVEL_STATUS_OUTCOME_UNKNOWN);
    pair_free(&made);
    CHECK(made.exporter.record_counts[WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RELEASE] == 0);
    CHECK(made.exporter.record_counts[WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ENDED] == 0);
    CHECK(made.exporter.calls_while_destroying == 0);
}

/** Calls `target`'s `operation` with one staged `u64`, answering the call's outcome. */
static uint32_t call_with_u64(pair_side *side, uint64_t target, uint32_t operation, uint64_t value, uint64_t *call) {
    staged_bytes inputs;
    weivel_standard_wire_engine_area area;
    inputs.length = 0;
    put_u64(&inputs, value);
    area = area_of(&inputs);
    return side->api->call(side->engine, &area, target, operation, 0, call);
}

/** The ANSWERED record of a borrow: its held answer's reference and the lent definition's reference. */
static void read_borrowed(pair_side *side, const host_binding *binding, uint64_t call, uint64_t *held,
                          uint64_t *lent) {
    const uint8_t *record = binding->answered;
    weivel_standard_lock_acquire(side->lock);
    CHECK(binding->answered_length == 8 + 12 + 8 + 8 + 4 + 1 + 8);
    CHECK(wire_get_u64(record + 8) == call && wire_get_u32(record + 16) == WEIVEL_STATUS_OK);
    *held = wire_get_u64(record + 20);
    *lent = wire_get_u64(record + 28);
    CHECK(wire_get_u32(record + 36) == 2 && record[40] == 3 && wire_get_u64(record + 41) == 9);
    weivel_standard_lock_release(side->lock);
}

static uint32_t answered_status(pair_side *side, const host_binding *binding) {
    uint32_t status;
    weivel_standard_lock_acquire(side->lock);
    status = wire_get_u32(binding->answered + 16);
    weivel_standard_lock_release(side->lock);
    return status;
}

static void check_a_held_answer_is_released_by_its_reference(void) {
    pair made;
    host_binding binding;
    carries_definition carries;
    uint64_t call = 0;
    uint64_t held = 0;
    uint64_t lent = 0;
    memset(&carries, 0, sizeof carries);
    carries.size = (uint32_t)sizeof carries;
    carries.borrow = lend_on_loan;
    carries.release_loan = release_lent_loan;
    flag_initialise(&listener_heard);
    flag_initialise(&loan_released);
    memset(&binding, 0, sizeof binding);
    CHECK(pair_make(&made, NULL));
    made.importer.user = &binding;
    made.importer.on_record = act_as_host;
    CHECK(stand_served_as(&made, "carries", wire_carries_definition_description(),
                          WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE, &carries));
    CHECK(call_with_u64(&made.importer, made.importer.mirrors[0], 0, 9, &call) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(pair_await_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ANSWERED, 1));
    read_borrowed(&made.importer, &binding, call, &held, &lent);
    CHECK(held != 0 && lent != 0 && held != lent);
    CHECK(call_with_u64(&made.importer, lent, 0, 3, &call) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(pair_await_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ANSWERED, 2));
    CHECK(answered_status(&made.importer, &binding) == WEIVEL_STATUS_OK && flag_read(&listener_heard));
    CHECK(made.importer.api->release(made.importer.engine, lent, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(!flag_read(&loan_released));
    CHECK(made.importer.api->release(made.importer.engine, held, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_flag(&loan_released));
    CHECK(made.importer.api->release(made.importer.engine, held, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_ENDED);
    if (call_with_u64(&made.importer, lent, 0, 3, &call) == WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        CHECK(pair_await_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ANSWERED, 3));
        CHECK(answered_status(&made.importer, &binding) != WEIVEL_STATUS_OK);
    }
    pair_free(&made);
    flag_destroy(&listener_heard);
    flag_destroy(&loan_released);
}

/* A definition the binding adopted and lends. */

static weivel_status visit_values(void *context, uint64_t values, const listener *visitor) {
    uint64_t at;
    weivel_status status = WEIVEL_STATUS_OK;
    (void)context;
    for (at = 0; at < values && status == WEIVEL_STATUS_OK; at++) {
        status = visitor->hear(visitor->context, 3);
    }
    return status;
}

static weivel_status subscribe_never(void *context, uint64_t topic, const listener *heard) {
    (void)context;
    (void)topic;
    (void)heard;
    return WEIVEL_STATUS_REFUSED;
}

/** The binding's listener, adopted: its reference, and the takes provider the exporter stands to visit it. */
static uint64_t stand_and_adopt(pair *made, host_binding *binding, takes_definition *takes) {
    weivel_standard_wire_engine_adoption adoption;
    const weivel_standard_description *takes_description = wire_takes_definition_description();
    uint64_t reference = 0;
    uint64_t generation = 0;
    memset(takes, 0, sizeof *takes);
    takes->size = (uint32_t)sizeof *takes;
    takes->subscribe = subscribe_never;
    takes->visit = visit_values;
    memset(binding, 0, sizeof *binding);
    CHECK(pair_make(made, NULL));
    made->importer.user = binding;
    made->importer.on_record = act_as_host;
    CHECK(stand_served_as(made, "takes", takes_description, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE, takes));
    memset(&adoption, 0, sizeof adoption);
    adoption.size = (uint32_t)sizeof adoption;
    adoption.kind = WEIVEL_STANDARD_WIRE_ENGINE_ADOPT_DEFINITION;
    adoption.token = ADOPTED_TOKEN;
    adoption.description = takes_description->definitions[0];
    CHECK(made->importer.api->adopt(made->importer.engine, &adoption, &reference, &generation) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(reference != 0);
    return reference;
}

/** Visits the binding's adopted listener twice through a staged call, answering the ANSWERED record's status. */
static uint32_t visit_adopted(pair *made, host_binding *binding, uint64_t reference, uint32_t answered) {
    staged_bytes inputs;
    weivel_standard_wire_engine_area area;
    uint64_t call = 0;
    inputs.length = 0;
    put_u64(&inputs, 2);
    put_u64(&inputs, reference);
    put_u32(&inputs, 2);
    inputs.bytes[inputs.length++] = 3;
    area = area_of(&inputs);
    CHECK(made->importer.api->call(made->importer.engine, &area, made->importer.mirrors[0], 1, 0, &call) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(pair_await_records(&made->importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ANSWERED, answered));
    return answered_status(&made->importer, binding);
}

static void check_an_adopted_definition_is_served_as_serve_records(void) {
    pair made;
    host_binding binding;
    takes_definition takes;
    uint64_t reference = stand_and_adopt(&made, &binding, &takes);
    CHECK(visit_adopted(&made, &binding, reference, 1) == WEIVEL_STATUS_OK);
    weivel_standard_lock_acquire(made.importer.lock);
    CHECK(binding.adopted_served == 2);
    weivel_standard_lock_release(made.importer.lock);
    CHECK(made.importer.api->release(made.importer.engine, reference, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(pair_await_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LET_GO, 1));
    weivel_standard_lock_acquire(made.importer.lock);
    CHECK(binding.let_go_token == ADOPTED_TOKEN && binding.let_go_reference == reference);
    weivel_standard_lock_release(made.importer.lock);
    CHECK(visit_adopted(&made, &binding, reference, 2) == WEIVEL_STATUS_REFUSED);
    weivel_standard_lock_acquire(made.importer.lock);
    CHECK(binding.adopted_served == 2);
    weivel_standard_lock_release(made.importer.lock);
    pair_free(&made);
}

/**
 * A C call from a marked loop thread lends the adopted listener, and the provider calls it back inside that call:
 * only the waiting loop could serve that SERVE, so it is refused at once rather than handed to the binding.
 */
static void check_a_nested_serve_into_an_adopted_definition_is_refused_while_the_loop_waits(void) {
    pair made;
    host_binding binding;
    takes_definition takes;
    uint64_t reference = stand_and_adopt(&made, &binding, &takes);
    const void *lent = NULL;
    const takes_definition *mirror = NULL;
    made.importer.api->stand_in(made.importer.engine, made.importer.mirrors[0], (const void **)&mirror);
    CHECK(made.importer.api->stand_in(made.importer.engine, reference, &lent) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(mirror != NULL && lent != NULL);
    if (mirror != NULL && lent != NULL) {
        CHECK(made.importer.api->mark_thread(made.importer.engine, 1) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        CHECK(mirror->visit(mirror->context, 1, lent) == WEIVEL_STATUS_REFUSED);
        CHECK(made.importer.api->mark_thread(made.importer.engine, 0) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        CHECK(pair_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_SERVE) == 0);
        CHECK(mirror->visit(mirror->context, 1, lent) == WEIVEL_STATUS_OK);
        CHECK(pair_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_SERVE) == 1);
    }
    pair_free(&made);
}

/* A TypeScript host's B2: the loop waits in C on a peer whose JavaScript provider calls back. */

#define HEAR_OPERATION 0u
#define VISIT_OPERATION 1u

/**
 * The exporter's host, a JavaScript provider of `takes`: a SERVE of `visit` calls the visitor it was handed back with
 * a staged call made within that SERVE, and answers the SERVE with that call's status once its ANSWERED arrives. The
 * importer's host is the loop, which while it waits in C leaves every SERVE it is handed unanswered, as a busy loop
 * does.
 */
typedef struct calling_back {
    uint64_t serve;
    uint64_t nested;
    uint32_t nested_status;
    int answered;
    /** The importer's loop is inside its C call, and the SERVE it was handed meanwhile, left for later. */
    int loop_busy;
    uint64_t deferred;
    guarded_flag returned;
    uint32_t returned_status;
    pair *made;
    /** The provider calls the visitor through its C stand-in, as a JavaScript handler's synchronous C call does. */
    int through_c;
    /** And brackets that C call with `enter_serve` and `leave_serve`. */
    int enters_serve;
} calling_back;

static calling_back the_calling_back;

/** Calls the visitor through its C stand-in on the handler's thread, carrying the SERVE's cause while it enters it. */
static void call_the_visitor_back_through_c(pair_side *side, uint64_t serve, uint64_t visitor) {
    const listener *stand_in = NULL;
    staged_bytes nothing;
    uint64_t previous = 0;
    weivel_status status = WEIVEL_STATUS_REFUSED;
    nothing.length = 0;
    CHECK(side->api->stand_in(side->engine, visitor, (const void **)&stand_in) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    if (stand_in != NULL) {
        if (the_calling_back.enters_serve) {
            CHECK(side->api->enter_serve(side->engine, serve, &previous) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        }
        status = stand_in->hear(stand_in->context, 3);
        if (the_calling_back.enters_serve) {
            CHECK(side->api->leave_serve(side->engine, previous) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        }
    }
    answer_staged(side, serve, (uint32_t)status, &nothing);
}

static void call_the_visitor_back(pair_side *side, const uint8_t *record) {
    calling_back *back = &the_calling_back;
    staged_bytes inputs;
    weivel_standard_wire_engine_area area;
    uint64_t serve = wire_get_u64(record + 8);
    uint64_t visitor = wire_get_u64(record + SERVE_INPUTS + 8);
    uint64_t nested = 0;
    if (back->through_c) {
        call_the_visitor_back_through_c(side, serve, visitor);
        return;
    }
    inputs.length = 0;
    put_u64(&inputs, 3);
    area = area_of(&inputs);
    weivel_standard_lock_acquire(side->lock);
    back->serve = serve;
    weivel_standard_lock_release(side->lock);
    CHECK(side->api->call(side->engine, &area, visitor, HEAR_OPERATION, serve, &nested) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    weivel_standard_lock_acquire(side->lock);
    back->nested = nested;
    weivel_standard_lock_release(side->lock);
}

static void act_as_calling_back(pair_side *side, const uint8_t *record) {
    calling_back *back = &the_calling_back;
    uint32_t kind = wire_get_u32(record);
    if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_SERVE && wire_get_u32(record + 28) == VISIT_OPERATION) {
        call_the_visitor_back(side, record);
    } else if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ANSWERED) {
        staged_bytes nothing;
        uint64_t serve;
        uint32_t status = wire_get_u32(record + 16);
        nothing.length = 0;
        weivel_standard_lock_acquire(side->lock);
        serve = wire_get_u64(record + 8) == back->nested ? back->serve : 0;
        back->nested_status = status;
        weivel_standard_lock_release(side->lock);
        if (serve != 0) {
            answer_staged(side, serve, status, &nothing);
        }
    }
}

static void act_as_busy_loop(pair_side *side, const uint8_t *record) {
    calling_back *back = &the_calling_back;
    if (wire_get_u32(record) == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_SERVE) {
        uint64_t call = wire_get_u64(record + 8);
        int busy;
        staged_bytes nothing;
        nothing.length = 0;
        weivel_standard_lock_acquire(side->lock);
        busy = back->loop_busy;
        if (busy) {
            back->deferred = call;
        }
        weivel_standard_lock_release(side->lock);
        if (!busy) {
            answer_staged(side, call, WEIVEL_STATUS_OK, &nothing);
        }
    }
}

typedef struct loop_call {
    pair *made;
    const takes_definition *mirror;
    const void *lent;
} loop_call;

/** The importer's marked loop, calling the peer's `visit` in C and lending its own adopted listener. */
static void call_from_the_loop(void *argument) {
    loop_call *calling = argument;
    pair_side *side = &calling->made->importer;
    weivel_status status;
    CHECK(side->api->mark_thread(side->engine, 1) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    status = calling->mirror->visit(calling->mirror->context, 1, calling->lent);
    CHECK(side->api->mark_thread(side->engine, 0) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    weivel_standard_lock_acquire(side->lock);
    the_calling_back.returned_status = (uint32_t)status;
    the_calling_back.loop_busy = 0;
    weivel_standard_lock_release(side->lock);
    flag_set(&the_calling_back.returned);
}

#define LOOP_WATCH_MILLISECONDS 5000u

static int await_returned(void) {
    unsigned long long began = milliseconds_now();
    while (!flag_read(&the_calling_back.returned) && milliseconds_now() - began < LOOP_WATCH_MILLISECONDS) {
        sleep_milliseconds(1);
    }
    return flag_read(&the_calling_back.returned);
}

/** Answers a SERVE the busy loop left, so a run that failed to return still ends. */
static void answer_what_the_loop_left(pair *made) {
    staged_bytes nothing;
    uint64_t deferred;
    nothing.length = 0;
    weivel_standard_lock_acquire(made->importer.lock);
    deferred = the_calling_back.deferred;
    the_calling_back.deferred = 0;
    weivel_standard_lock_release(made->importer.lock);
    if (deferred != 0) {
        answer_staged(&made->importer, deferred, WEIVEL_STATUS_OK, &nothing);
    }
}

/** B2 over an engine pair: the exporter's provider calls the importer's lent listener back, staged or through C. */
static void run_a_call_back_while_the_loop_waits(int through_c) {
    pair made;
    host_binding binding;
    const weivel_standard_description *takes_description = wire_takes_definition_description();
    weivel_standard_wire_engine_adoption adoption;
    uint64_t reference = 0;
    uint64_t generation = 0;
    loop_call calling;
    started_thread loop;
    memset(&the_calling_back, 0, sizeof the_calling_back);
    the_calling_back.through_c = through_c;
    the_calling_back.enters_serve = through_c;
    flag_initialise(&the_calling_back.returned);
    memset(&binding, 0, sizeof binding);
    CHECK(pair_make(&made, NULL));
    made.importer.user = &binding;
    made.importer.on_record = act_as_busy_loop;
    made.exporter.on_record = act_as_calling_back;
    CHECK(stand_served_as(&made, "takes", takes_description, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST, NULL));
    memset(&adoption, 0, sizeof adoption);
    adoption.size = (uint32_t)sizeof adoption;
    adoption.kind = WEIVEL_STANDARD_WIRE_ENGINE_ADOPT_DEFINITION;
    adoption.token = ADOPTED_TOKEN;
    adoption.description = takes_description->definitions[0];
    CHECK(made.importer.api->adopt(made.importer.engine, &adoption, &reference, &generation) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    calling.made = &made;
    calling.mirror = NULL;
    calling.lent = NULL;
    made.importer.api->stand_in(made.importer.engine, made.importer.mirrors[0], (const void **)&calling.mirror);
    made.importer.api->stand_in(made.importer.engine, reference, &calling.lent);
    CHECK(calling.mirror != NULL && calling.lent != NULL);
    if (calling.mirror != NULL && calling.lent != NULL) {
        weivel_standard_lock_acquire(made.importer.lock);
        the_calling_back.loop_busy = 1;
        weivel_standard_lock_release(made.importer.lock);
        CHECK(thread_start(&loop, call_from_the_loop, &calling));
        CHECK(await_returned());
        answer_what_the_loop_left(&made);
        thread_join(&loop);
        CHECK(the_calling_back.returned_status == WEIVEL_STATUS_REFUSED);
        CHECK(pair_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_SERVE) == 0);
    }
    pair_free(&made);
    flag_destroy(&the_calling_back.returned);
}

/**
 * Spec 10.7's B2 with a TypeScript host on each side: the importer's marked loop calls the exporter's JavaScript
 * provider in C, lending its own adopted listener, and that provider calls the listener back with a staged call made
 * within its SERVE. The call back carries the cause of the loop's call, so the importer refuses its SERVE at once
 * rather than queueing it for the waiting loop, and the loop's call returns that refusal instead of waiting for ever.
 */
static void check_a_call_back_within_a_serve_is_refused_while_the_loop_waits(void) {
    run_a_call_back_while_the_loop_waits(0);
}

/**
 * Spec 10.7's B2 through C (rev 65): the exporter's JavaScript handler calls C synchronously, which calls the visitor
 * back through its stand-in. Entered into its SERVE, the handler's thread carries the loop's cause into that call, so
 * the importer refuses the call back at once rather than queueing it for the waiting loop.
 */
static void check_a_call_back_through_c_within_an_entered_serve_is_refused_while_the_loop_waits(void) {
    run_a_call_back_while_the_loop_waits(1);
}

/* A binding releasing the handle of a call that lent its own definition. */

static const listener *kept_listener;
static guarded_flag subscription_released;
static char the_subscription;

static weivel_status keep_listener(void *context, const listener *heard, subscription **answered) {
    (void)context;
    kept_listener = heard;
    *answered = (subscription *)(void *)&the_subscription;
    return WEIVEL_STATUS_OK;
}

/** A release no test waits on, so a fixture that never made `subscription_released` sets nothing. */
static void release_unnoted(void *context, subscription *answered) {
    (void)context;
    (void)answered;
}

static void note_subscription_released(void *context, subscription *answered) {
    (void)context;
    (void)answered;
    flag_set(&subscription_released);
}

typedef struct hearing {
    weivel_status status;
    guarded_flag returned;
} hearing;

static void hear_once(void *argument) {
    hearing *heard = argument;
    heard->status = kept_listener->hear(kept_listener->context, 3);
    flag_set(&heard->returned);
}

typedef struct releasing {
    pair_side *side;
    uint64_t reference;
} releasing;

static void release_reference(void *argument) {
    releasing *release = argument;
    CHECK(release->side->api->release(release->side->engine, release->reference, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
}

/** Subscribes the binding's adopted listener through a staged call, answering the subscription handle's reference. */
static uint64_t subscribe_adopted(pair *made, host_binding *binding, uint64_t adopted) {
    staged_bytes inputs;
    weivel_standard_wire_engine_area area;
    uint64_t call = 0;
    uint64_t handle = 0;
    inputs.length = 0;
    put_u64(&inputs, adopted);
    put_u32(&inputs, 2);
    inputs.bytes[inputs.length++] = 3;
    area = area_of(&inputs);
    CHECK(made->importer.api->call(made->importer.engine, &area, made->importer.mirrors[0], 0, 0, &call) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(pair_await_records(&made->importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ANSWERED, 1));
    weivel_standard_lock_acquire(made->importer.lock);
    CHECK(binding->answered_length == 8 + 12 + 8 && wire_get_u32(binding->answered + 16) == WEIVEL_STATUS_OK);
    handle = wire_get_u64(binding->answered + 20);
    weivel_standard_lock_release(made->importer.lock);
    return handle;
}

static int await_queued(pair_side *side) {
    time_t deadline = time(NULL) + 10;
    while (engine_pending((engine *)(void *)side->engine) == 0) {
        if (time(NULL) > deadline) {
            return 0;
        }
        sleep_milliseconds(1);
    }
    return 1;
}

/**
 * The binding holds one call into its lent listener and a second waits queued behind it: releasing the subscription
 * refuses the queued one at once and hands it to the binding never, while the call it holds still answers.
 */
static void check_releasing_a_handle_refuses_serves_queued_for_what_its_call_lent(void) {
    pair made;
    host_binding binding;
    subscriptions provider;
    weivel_standard_wire_engine_adoption adoption;
    hearing held;
    hearing queued;
    releasing release;
    started_thread holding_thread;
    started_thread queued_thread;
    started_thread releasing_thread;
    uint64_t adopted = 0;
    uint64_t generation = 0;
    memset(&binding, 0, sizeof binding);
    flag_initialise(&binding.gated_seen);
    flag_initialise(&binding.gate);
    flag_initialise(&subscription_released);
    flag_initialise(&held.returned);
    flag_initialise(&queued.returned);
    memset(&provider, 0, sizeof provider);
    provider.size = (uint32_t)sizeof provider;
    provider.subscribe = keep_listener;
    provider.release_subscription = note_subscription_released;
    kept_listener = NULL;
    CHECK(pair_make(&made, NULL));
    made.importer.user = &binding;
    made.importer.on_record = act_as_host;
    CHECK(stand_served_as(&made, "subscriptions", wire_subscriptions_description(),
                          WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE, &provider));
    memset(&adoption, 0, sizeof adoption);
    adoption.size = (uint32_t)sizeof adoption;
    adoption.kind = WEIVEL_STANDARD_WIRE_ENGINE_ADOPT_DEFINITION;
    adoption.token = GATED_TOKEN;
    adoption.description = wire_subscriptions_description()->definitions[0];
    CHECK(made.importer.api->adopt(made.importer.engine, &adoption, &adopted, &generation) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    release.side = &made.importer;
    release.reference = subscribe_adopted(&made, &binding, adopted);
    CHECK(release.reference != 0 && kept_listener != NULL);
    if (release.reference != 0 && kept_listener != NULL) {
        CHECK(thread_start(&holding_thread, hear_once, &held));
        CHECK(await_flag(&binding.gated_seen));
        CHECK(thread_start(&queued_thread, hear_once, &queued));
        CHECK(await_queued(&made.importer));
        CHECK(thread_start(&releasing_thread, release_reference, &release));
        CHECK(await_flag(&queued.returned));
        CHECK(queued.status == WEIVEL_STATUS_REFUSED);
        flag_set(&binding.gate);
        thread_join(&holding_thread);
        thread_join(&queued_thread);
        thread_join(&releasing_thread);
        CHECK(held.status == WEIVEL_STATUS_OK);
        CHECK(await_flag(&subscription_released));
        weivel_standard_lock_acquire(made.importer.lock);
        CHECK(binding.adopted_served == 1);
        weivel_standard_lock_release(made.importer.lock);
    }
    CHECK(made.importer.api->release(made.importer.engine, adopted, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    pair_free(&made);
    flag_destroy(&binding.gated_seen);
    flag_destroy(&binding.gate);
    flag_destroy(&subscription_released);
    flag_destroy(&held.returned);
    flag_destroy(&queued.returned);
}


/* A drop's cancel queued for a lent definition whose lending handle is then released. */

static const stoppable_listener *kept_stoppable;

static weivel_status keep_stoppable(void *context, const stoppable_listener *heard, subscription **answered) {
    (void)context;
    kept_stoppable = heard;
    *answered = (subscription *)(void *)&the_subscription;
    return WEIVEL_STATUS_OK;
}

static void hear_stoppable(void *argument) {
    hearing *heard = argument;
    heard->status = kept_stoppable->hear(kept_stoppable->context, 3);
    flag_set(&heard->returned);
}

/** 1 once a SERVE of the gated token's operation `operation` waits in the record queue. */
static int serve_queued_of(pair_side *side, uint32_t operation) {
    engine *queued = (engine *)(void *)side->engine;
    time_t deadline = time(NULL) + 10;
    for (;;) {
        const engine_record *record;
        int found = 0;
        weivel_standard_lock_acquire(queued->queue);
        for (record = queued->records; record != NULL && !found; record = record->next) {
            found = record->length >= 32 && wire_get_u32(record->bytes) == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_SERVE &&
                    wire_get_u64(record->bytes + 16) == GATED_TOKEN && wire_get_u32(record->bytes + 28) == operation;
        }
        weivel_standard_lock_release(queued->queue);
        if (found) {
            return 1;
        }
        if (time(NULL) > deadline) {
            return 0;
        }
        sleep_milliseconds(1);
    }
}

/**
 * The binding holds a `hear` into its lent listener when the connection ends, so the drop's `stop` waits queued behind
 * it; releasing the subscription then takes that queued cancel back, which lets it go and counts no served call out.
 */
static void check_a_queued_cancel_taken_back_by_a_release_counts_no_served_call_out(void) {
    pair made;
    host_binding binding;
    stoppable_subscriptions provider;
    weivel_standard_wire_engine_adoption adoption;
    hearing held;
    releasing release;
    started_thread holding_thread;
    started_thread releasing_thread;
    engine *importer;
    uint64_t adopted = 0;
    uint64_t generation = 0;
    uint32_t served = 0;
    memset(&binding, 0, sizeof binding);
    flag_initialise(&binding.gated_seen);
    flag_initialise(&binding.gate);
    flag_initialise(&held.returned);
    memset(&provider, 0, sizeof provider);
    provider.size = (uint32_t)sizeof provider;
    provider.subscribe = keep_stoppable;
    provider.release_subscription = release_unnoted;
    kept_stoppable = NULL;
    CHECK(pair_make(&made, NULL));
    importer = (engine *)(void *)made.importer.engine;
    made.importer.user = &binding;
    made.importer.on_record = act_as_host;
    CHECK(stand_served_as(&made, "stoppable_subscriptions", wire_stoppable_subscriptions_description(),
                          WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE, &provider));
    memset(&adoption, 0, sizeof adoption);
    adoption.size = (uint32_t)sizeof adoption;
    adoption.kind = WEIVEL_STANDARD_WIRE_ENGINE_ADOPT_DEFINITION;
    adoption.token = GATED_TOKEN;
    adoption.description = wire_stoppable_subscriptions_description()->definitions[0];
    CHECK(made.importer.api->adopt(made.importer.engine, &adoption, &adopted, &generation) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    release.side = &made.importer;
    release.reference = subscribe_adopted(&made, &binding, adopted);
    CHECK(release.reference != 0 && kept_stoppable != NULL);
    if (release.reference != 0 && kept_stoppable != NULL) {
        CHECK(thread_start(&holding_thread, hear_stoppable, &held));
        CHECK(await_flag(&binding.gated_seen));
        CHECK(made.importer.api->end(made.importer.engine, made.importer.connection, 0, NULL) ==
              WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        CHECK(serve_queued_of(&made.importer, 1));
        CHECK(thread_start(&releasing_thread, release_reference, &release));
        thread_join(&releasing_thread);
        flag_set(&binding.gate);
        thread_join(&holding_thread);
        sleep_milliseconds(200);
        weivel_standard_lock_acquire(importer->counts);
        served = importer->import_served_nonblocking;
        weivel_standard_lock_release(importer->counts);
        CHECK(served == 0);
        if (served != 0) {
            fprintf(stderr, "import_served_nonblocking is %u\n", (unsigned)served);
        }
    }
    made.importer.api->release(made.importer.engine, adopted, NULL);
    pair_free(&made);
    flag_destroy(&binding.gated_seen);
    flag_destroy(&binding.gate);
    flag_destroy(&held.returned);
}

/* What a binding holds stays sound while the engine frees, refuses and counts around it. */

/** Stands the subscriptions provider and adopts the binding's gated listener, answering the adopted reference. */
static uint64_t stand_subscriptions(pair *made, host_binding *binding, subscriptions *provider) {
    weivel_standard_wire_engine_adoption adoption;
    uint64_t adopted = 0;
    uint64_t generation = 0;
    memset(binding, 0, sizeof *binding);
    flag_initialise(&binding->gated_seen);
    flag_initialise(&binding->gate);
    flag_initialise(&subscription_released);
    memset(provider, 0, sizeof *provider);
    provider->size = (uint32_t)sizeof *provider;
    provider->subscribe = keep_listener;
    provider->release_subscription = note_subscription_released;
    kept_listener = NULL;
    CHECK(pair_make(made, NULL));
    made->importer.user = binding;
    made->importer.on_record = act_as_host;
    CHECK(stand_served_as(made, "subscriptions", wire_subscriptions_description(),
                          WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE, provider));
    memset(&adoption, 0, sizeof adoption);
    adoption.size = (uint32_t)sizeof adoption;
    adoption.kind = WEIVEL_STANDARD_WIRE_ENGINE_ADOPT_DEFINITION;
    adoption.token = GATED_TOKEN;
    adoption.description = wire_subscriptions_description()->definitions[0];
    CHECK(made->importer.api->adopt(made->importer.engine, &adoption, &adopted, &generation) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    return adopted;
}

static void free_subscriptions(pair *made, host_binding *binding) {
    pair_free(made);
    flag_destroy(&binding->gated_seen);
    flag_destroy(&binding->gate);
    flag_destroy(&subscription_released);
}

static void check_a_handle_reference_outliving_its_handle_answers_ended(void) {
    int ending;
    for (ending = 0; ending < 2; ending++) {
        pair made;
        host_binding binding;
        subscriptions provider;
        uint64_t adopted = stand_subscriptions(&made, &binding, &provider);
        uint64_t handle = subscribe_adopted(&made, &binding, adopted);
        size_t held = engine_reference_count(ENGINE_OF(made.importer.engine));
        CHECK(handle != 0);
        if (ending == 0) {
            CHECK(made.importer.api->forget(made.importer.engine, made.importer.mirror_groups[0]) ==
                  WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        } else {
            pair_end(&made);
        }
        CHECK(made.importer.api->release(made.importer.engine, handle, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_ENDED);
        CHECK(engine_reference_count(ENGINE_OF(made.importer.engine)) == held - 1);
        flag_set(&binding.gate);
        free_subscriptions(&made, &binding);
    }
}

/* A marked thread's waits. */

typedef struct marked_send {
    engine *engine;
    guarded_flag armed;
    /** The marked threads' waits linked when the armed frame was written, the first armed write only. */
    size_t waits_seen;
    guarded_flag seen;
    /** 0 to note the waits at once; else the waits to wait for before the armed frame is written. */
    size_t wait_for_waits;
} marked_send;

static size_t loop_wait_count(engine *engine) {
    const engine_loop_wait *wait;
    size_t count = 0;
    weivel_standard_lock_acquire(engine->counts);
    for (wait = engine->loop_waits; wait != NULL; wait = wait->next) {
        count++;
    }
    weivel_standard_lock_release(engine->counts);
    return count;
}

static void note_waits_at_write(void *context, const uint8_t *bytes, size_t length) {
    marked_send *send = context;
    time_t deadline = time(NULL) + 10;
    (void)bytes;
    (void)length;
    if (!flag_read(&send->armed) || flag_read(&send->seen)) {
        return;
    }
    while (send->wait_for_waits != 0 && loop_wait_count(send->engine) < send->wait_for_waits &&
           time(NULL) <= deadline) {
        sleep_milliseconds(1);
    }
    send->waits_seen = loop_wait_count(send->engine);
    flag_set(&send->seen);
}

static void marked_send_begin(marked_send *send, pair *made, size_t wait_for_waits) {
    memset(send, 0, sizeof *send);
    send->engine = ENGINE_OF(made->importer.engine);
    send->wait_for_waits = wait_for_waits;
    flag_initialise(&send->armed);
    flag_initialise(&send->seen);
    made->to_exporter.on_write_context = send;
    made->to_exporter.on_write = note_waits_at_write;
}

static void marked_send_end(marked_send *send, pair *made) {
    made->to_exporter.on_write = NULL;
    flag_destroy(&send->armed);
    flag_destroy(&send->seen);
}

typedef struct marked_visit {
    pair *made;
    const takes_definition *mirror;
    const void *lent;
    weivel_status status;
} marked_visit;

static void visit_marked(void *argument) {
    marked_visit *visit = argument;
    pair_side *side = &visit->made->importer;
    CHECK(side->api->mark_thread(side->engine, 1) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    visit->status = visit->mirror->visit(visit->mirror->context, 1, visit->lent);
    CHECK(side->api->mark_thread(side->engine, 0) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
}

static int stand_marked_visit(pair *made, host_binding *binding, takes_definition *takes, marked_visit *visit) {
    uint64_t reference = stand_and_adopt(made, binding, takes);
    memset(visit, 0, sizeof *visit);
    visit->made = made;
    made->importer.api->stand_in(made->importer.engine, made->importer.mirrors[0], (const void **)&visit->mirror);
    made->importer.api->stand_in(made->importer.engine, reference, &visit->lent);
    return visit->mirror != NULL && visit->lent != NULL;
}

static void check_a_marked_call_is_marked_before_its_frame_leaves(void) {
    pair made;
    host_binding binding;
    takes_definition takes;
    marked_visit visit;
    marked_send send;
    CHECK(stand_marked_visit(&made, &binding, &takes, &visit));
    marked_send_begin(&send, &made, 0);
    flag_set(&send.armed);
    visit_marked(&visit);
    CHECK(visit.status == WEIVEL_STATUS_REFUSED);
    CHECK(flag_read(&send.seen) && send.waits_seen == 1);
    CHECK(pair_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_SERVE) == 0);
    marked_send_end(&send, &made);
    pair_free(&made);
}

static void check_two_marked_threads_each_refuse_what_is_nested_in_their_wait(void) {
    pair made;
    host_binding binding;
    takes_definition takes;
    marked_visit first;
    marked_visit second;
    marked_send send;
    started_thread first_thread;
    started_thread second_thread;
    CHECK(stand_marked_visit(&made, &binding, &takes, &first));
    second = first;
    marked_send_begin(&send, &made, 2);
    flag_set(&send.armed);
    CHECK(thread_start(&first_thread, visit_marked, &first));
    CHECK(thread_start(&second_thread, visit_marked, &second));
    thread_join(&first_thread);
    thread_join(&second_thread);
    CHECK(flag_read(&send.seen) && send.waits_seen == 2);
    CHECK(first.status == WEIVEL_STATUS_REFUSED && second.status == WEIVEL_STATUS_REFUSED);
    CHECK(pair_records(&made.importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_SERVE) == 0);
    marked_send_end(&send, &made);
    pair_free(&made);
}

/* The window between a SERVE's run being stored and its record queued. */

typedef struct paused_serve {
    pair_side *side;
    /** The adopted subscription's handle, released inside the window; 0 to answer the stored run instead. */
    uint64_t released;
    uint32_t outcome;
    guarded_flag paused;
} paused_serve;

static paused_serve *the_paused_serve;

static uint64_t stored_serve_run(engine *engine) {
    const engine_run *run;
    uint64_t id = 0;
    weivel_standard_lock_acquire(engine->runs_lock);
    for (run = engine->runs; run != NULL && id == 0; run = run->next) {
        id = run->kind == RUN_SERVE ? run->id : 0;
    }
    weivel_standard_lock_release(engine->runs_lock);
    return id;
}

static void act_in_the_window(engine *engine, int point) {
    paused_serve *paused = the_paused_serve;
    if (point != ENGINE_PAUSE_SERVE_STORED || paused == NULL || engine != ENGINE_OF(paused->side->engine) ||
        flag_read(&paused->paused)) {
        return;
    }
    if (paused->released != 0) {
        paused->outcome = paused->side->api->release(paused->side->engine, paused->released, NULL);
    } else {
        staged_bytes answers;
        weivel_standard_wire_engine_area area;
        answers.length = 0;
        put_u32(&answers, 1);
        put_u64(&answers, 2);
        put_u64(&answers, 3);
        put_f64(&answers, 4);
        put_u64(&answers, 5);
        area = area_of(&answers);
        paused->outcome = paused->side->api->answer(paused->side->engine, &area, stored_serve_run(engine), 0);
    }
    flag_set(&paused->paused);
}

static void pause_serves(paused_serve *paused, pair_side *side, uint64_t released) {
    memset(paused, 0, sizeof *paused);
    paused->side = side;
    paused->released = released;
    flag_initialise(&paused->paused);
    the_paused_serve = paused;
    engine_pause_at = act_in_the_window;
}

static void unpause_serves(paused_serve *paused) {
    engine_pause_at = NULL;
    the_paused_serve = NULL;
    flag_destroy(&paused->paused);
}

static void check_an_answer_before_its_serve_is_queued_is_malformed(void) {
    pair made;
    host_binding binding;
    const probe *mirror;
    paused_serve paused;
    memset(&binding, 0, sizeof binding);
    binding.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST;
    CHECK(pair_make(&made, NULL));
    made.exporter.user = &binding;
    made.exporter.on_record = act_as_host;
    CHECK(stand_served(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST, NULL));
    mirror = mirror_of(&made);
    CHECK(mirror != NULL);
    pause_serves(&paused, &made.exporter, 0);
    if (mirror != NULL) {
        check_scalars_cross(mirror);
    }
    CHECK(flag_read(&paused.paused) && paused.outcome == WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED);
    unpause_serves(&paused);
    pair_free(&made);
}

static void check_a_serve_staged_while_its_lending_handle_is_released_is_refused(void) {
    pair made;
    host_binding binding;
    subscriptions provider;
    paused_serve paused;
    hearing heard;
    uint64_t adopted = stand_subscriptions(&made, &binding, &provider);
    uint64_t handle = subscribe_adopted(&made, &binding, adopted);
    flag_initialise(&heard.returned);
    flag_set(&binding.gate);
    CHECK(handle != 0 && kept_listener != NULL);
    if (kept_listener != NULL) {
        pause_serves(&paused, &made.importer, handle);
        hear_once(&heard);
        CHECK(flag_read(&paused.paused) && paused.outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        CHECK(heard.status == WEIVEL_STATUS_REFUSED);
        unpause_serves(&paused);
        weivel_standard_lock_acquire(made.importer.lock);
        CHECK(binding.adopted_served == 0);
        weivel_standard_lock_release(made.importer.lock);
    }
    flag_destroy(&heard.returned);
    free_subscriptions(&made, &binding);
}

/* A call read as its connection ends (rev 59). */

static pair_side *the_ending_side;

static void end_in_the_window(engine *engine, int point) {
    pair_side *side = the_ending_side;
    if (point != ENGINE_PAUSE_CALL_TARGETED || side == NULL || engine != ENGINE_OF(side->engine)) {
        return;
    }
    the_ending_side = NULL;
    side->api->end(side->engine, side->connection, WEIVEL_STANDARD_WIRE_ENGINE_WHY_HOST, NULL);
}

typedef struct late_call {
    const probe *mirror;
    weivel_status status;
} late_call;

static void make_late_call(void *argument) {
    late_call *call = argument;
    uint32_t inverted = 0;
    uint64_t doubled = 0;
    int64_t negated = 0;
    double half = 0;
    size_t grown = 0;
    call->status = call->mirror->scalars(call->mirror->context, 0x0F, 21, -5, 3.5, 9, &inverted, &doubled, &negated,
                                         &half, &grown);
}

/**
 * A call whose target was found before its connection ended, but counted in after, is refused rather than served, so
 * nothing is served and no cancel is queued after the drop reported CANCELS_RAN.
 */
static void check_a_call_read_as_its_connection_ends_is_never_served(void) {
    pair made;
    host_binding binding;
    const probe *mirror;
    late_call call;
    started_thread thread;
    memset(&binding, 0, sizeof binding);
    binding.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST;
    CHECK(pair_make(&made, NULL));
    made.exporter.user = &binding;
    made.exporter.on_record = act_as_host;
    CHECK(stand_served(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST, NULL));
    mirror = mirror_of(&made);
    CHECK(mirror != NULL);
    if (mirror != NULL) {
        the_ending_side = &made.exporter;
        engine_pause_at = end_in_the_window;
        call.mirror = mirror;
        call.status = WEIVEL_STATUS_OK;
        CHECK(thread_start(&thread, make_late_call, &call));
        CHECK(pair_await_records(&made.exporter, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ENDED, 1));
        pair_cut(&made);
        thread_join(&thread);
        engine_pause_at = NULL;
        the_ending_side = NULL;
        CHECK(call.status != WEIVEL_STATUS_OK);
        sleep_milliseconds(50);
        CHECK(pair_records(&made.exporter, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_SERVE) == 0);
        CHECK(pair_records(&made.exporter, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_CANCELS_RAN) == 1);
    }
    pair_free(&made);
}

/* An adopted handle's crossing. */

typedef struct early_release {
    engine *engine;
    host_binding *binding;
    guarded_flag fired;
} early_release;

/** As the peer's RELEASE would if it overtook the engine: the crossing the answer being written carries ends. */
static void release_at_write(void *context, const uint8_t *bytes, size_t length) {
    early_release *early = context;
    engine_staging staging;
    void *handle = NULL;
    (void)bytes;
    (void)length;
    if (flag_read(&early->fired) || early->binding->adopted_reference == 0) {
        return;
    }
    flag_set(&early->fired);
    engine_staging_begin(&staging, early->engine, NULL);
    if (staging.handles.find(staging.handles.context, "probe_cursor", early->binding->adopted_reference, &handle) ==
        WEIVEL_STATUS_OK) {
        engine_adopted_crossed(early->engine, handle, -1);
    }
}

static void check_a_crossing_is_counted_before_its_answer_leaves(void) {
    pair made;
    host_binding binding;
    const probe *mirror;
    probe_cursor *cursor = NULL;
    early_release early;
    memset(&binding, 0, sizeof binding);
    binding.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST;
    CHECK(pair_make(&made, NULL));
    made.exporter.user = &binding;
    made.exporter.on_record = act_as_host;
    CHECK(stand_served(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST, NULL));
    mirror = mirror_of(&made);
    CHECK(mirror != NULL);
    memset(&early, 0, sizeof early);
    early.engine = ENGINE_OF(made.exporter.engine);
    early.binding = &binding;
    flag_initialise(&early.fired);
    made.to_importer.on_write_context = &early;
    made.to_importer.on_write = release_at_write;
    if (mirror != NULL) {
        CHECK(mirror->open(mirror->context, "walk", &cursor, NULL) == WEIVEL_STATUS_OK);
        CHECK(pair_await_records(&made.exporter, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LET_GO, 1));
        weivel_standard_lock_acquire(made.exporter.lock);
        CHECK(binding.let_go_token == CURSOR_TOKEN);
        weivel_standard_lock_release(made.exporter.lock);
        mirror->release_cursor(mirror->context, cursor);
    }
    made.to_importer.on_write = NULL;
    CHECK(flag_read(&early.fired));
    flag_destroy(&early.fired);
    pair_free(&made);
}

/* A release that must not wait, and one that must not refuse. */

typedef struct c_release {
    pair_side *side;
    const subscriptions *mirror;
    subscription *answered;
    guarded_flag returned;
} c_release;

static void release_marked(void *argument) {
    c_release *release = argument;
    CHECK(release->side->api->mark_thread(release->side->engine, 1) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    release->mirror->release_subscription(release->mirror->context, release->answered);
    CHECK(release->side->api->mark_thread(release->side->engine, 0) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    flag_set(&release->returned);
}

static void check_a_release_on_a_marked_thread_refuses_rather_than_waits(void) {
    pair made;
    host_binding binding;
    subscriptions provider;
    c_release release;
    hearing held;
    hearing queued;
    started_thread holding_thread;
    started_thread queued_thread;
    started_thread releasing_thread;
    const void *lent = NULL;
    uint64_t adopted = stand_subscriptions(&made, &binding, &provider);
    memset(&release, 0, sizeof release);
    release.side = &made.importer;
    flag_initialise(&release.returned);
    flag_initialise(&held.returned);
    flag_initialise(&queued.returned);
    made.importer.api->stand_in(made.importer.engine, made.importer.mirrors[0], (const void **)&release.mirror);
    made.importer.api->stand_in(made.importer.engine, adopted, &lent);
    CHECK(release.mirror != NULL && lent != NULL);
    if (release.mirror != NULL && lent != NULL &&
        release.mirror->subscribe(release.mirror->context, lent, &release.answered) == WEIVEL_STATUS_OK) {
        CHECK(thread_start(&holding_thread, hear_once, &held));
        CHECK(await_flag(&binding.gated_seen));
        CHECK(thread_start(&queued_thread, hear_once, &queued));
        CHECK(await_queued(&made.importer));
        CHECK(thread_start(&releasing_thread, release_marked, &release));
        CHECK(await_flag(&release.returned));
        CHECK(await_flag(&queued.returned) && queued.status == WEIVEL_STATUS_REFUSED);
        flag_set(&binding.gate);
        thread_join(&holding_thread);
        thread_join(&queued_thread);
        thread_join(&releasing_thread);
        CHECK(held.status == WEIVEL_STATUS_OK);
    } else {
        CHECK(0);
        flag_set(&binding.gate);
    }
    flag_destroy(&release.returned);
    flag_destroy(&held.returned);
    flag_destroy(&queued.returned);
    free_subscriptions(&made, &binding);
}

static guarded_flag provider_release_gate;

static void release_subscription_gated(void *context, subscription *answered) {
    (void)context;
    (void)answered;
    wait_for(&provider_release_gate);
}

/** Subscribes the adopted listener once more, answering the handle's reference from the `answered`th ANSWERED record. */
static uint64_t subscribe_again(pair *made, host_binding *binding, uint64_t adopted, uint32_t answered) {
    staged_bytes inputs;
    weivel_standard_wire_engine_area area;
    uint64_t call = 0;
    uint64_t handle = 0;
    inputs.length = 0;
    put_u64(&inputs, adopted);
    put_u32(&inputs, 2);
    inputs.bytes[inputs.length++] = 3;
    area = area_of(&inputs);
    CHECK(made->importer.api->call(made->importer.engine, &area, made->importer.mirrors[0], 0, 0, &call) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(pair_await_records(&made->importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ANSWERED, answered));
    weivel_standard_lock_acquire(made->importer.lock);
    handle = wire_get_u64(binding->answered + 20);
    weivel_standard_lock_release(made->importer.lock);
    return handle;
}

static void check_a_definition_another_call_still_holds_is_served_after_one_release(void) {
    pair made;
    host_binding binding;
    subscriptions provider;
    hearing heard;
    uint64_t adopted = stand_subscriptions(&made, &binding, &provider);
    uint64_t first;
    uint64_t second;
    flag_initialise(&provider_release_gate);
    flag_initialise(&heard.returned);
    provider.release_subscription = release_subscription_gated;
    flag_set(&binding.gate);
    first = subscribe_again(&made, &binding, adopted, 1);
    second = subscribe_again(&made, &binding, adopted, 2);
    CHECK(first != 0 && second != 0 && first != second && kept_listener != NULL);
    if (kept_listener != NULL) {
        CHECK(made.importer.api->release(made.importer.engine, first, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        hear_once(&heard);
        CHECK(heard.status == WEIVEL_STATUS_OK);
        weivel_standard_lock_acquire(made.importer.lock);
        CHECK(binding.adopted_served == 1);
        weivel_standard_lock_release(made.importer.lock);
    }
    flag_set(&provider_release_gate);
    free_subscriptions(&made, &binding);
    flag_destroy(&provider_release_gate);
    flag_destroy(&heard.returned);
}

/* The references a binding is handed: one per description per connection, and bounded. */

static engine_connection *first_connection(pair_side *side) {
    return ENGINE_OF(side->engine)->connections;
}

static void check_a_description_handed_twice_on_a_connection_is_one_reference(void) {
    pair made;
    probe served = c_probe();
    engine_staging staging;
    uint64_t first = 0;
    uint64_t second = 0;
    size_t before;
    CHECK(pair_make(&made, NULL));
    CHECK(stand_served(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE, &served));
    before = engine_reference_count(ENGINE_OF(made.importer.engine));
    engine_staging_begin(&staging, ENGINE_OF(made.importer.engine), first_connection(&made.importer));
    CHECK(staging.staged.identify_description(staging.staged.context, wire_probe_description(), &first) ==
          WEIVEL_STATUS_OK);
    CHECK(staging.staged.identify_description(staging.staged.context, wire_probe_description(), &second) ==
          WEIVEL_STATUS_OK);
    CHECK(first != 0 && first == second);
    CHECK(engine_connection_reference_count(ENGINE_OF(made.importer.engine), first_connection(&made.importer)) == 1);
    engine_staging_discard(&staging);
    CHECK(engine_reference_count(ENGINE_OF(made.importer.engine)) == before);
    pair_free(&made);
}

static void check_references_stop_at_their_bounds(void) {
    pair made;
    probe served = c_probe();
    engine *importer;
    engine_staging staging;
    uint64_t id = 0;
    CHECK(pair_make(&made, NULL));
    CHECK(stand_served(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE, &served));
    importer = ENGINE_OF(made.importer.engine);
    importer->references_per_connection = 2;
    engine_staging_begin(&staging, importer, first_connection(&made.importer));
    CHECK(staging.staged.identify_description(staging.staged.context, wire_probe_description(), &id) ==
          WEIVEL_STATUS_OK);
    CHECK(staging.staged.identify_description(staging.staged.context, wire_subscriptions_description(), &id) ==
          WEIVEL_STATUS_OK);
    CHECK(staging.staged.identify_description(staging.staged.context, wire_takes_definition_description(), &id) ==
          WEIVEL_STATUS_REFUSED);
    engine_staging_discard(&staging);
    importer->references_per_program = (uint32_t)engine_reference_count(importer) + 1;
    engine_staging_begin(&staging, importer, NULL);
    CHECK(staging.staged.identify_description(staging.staged.context, wire_probe_description(), &id) ==
          WEIVEL_STATUS_OK);
    CHECK(staging.staged.identify_description(staging.staged.context, wire_probe_description(), &id) ==
          WEIVEL_STATUS_REFUSED);
    engine_staging_discard(&staging);
    pair_free(&made);
}

static void check_inputs_longer_than_their_capacity_are_malformed(void) {
    pair made;
    probe served = c_probe();
    staged_bytes inputs = scalars_inputs(0x0F, 21, -5, 3.5, 9);
    weivel_standard_wire_engine_area area = area_of(&inputs);
    uint64_t call = 0;
    CHECK(pair_make(&made, NULL));
    CHECK(stand_served(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE, &served));
    area.in_length = area.in_capacity + 1;
    CHECK(made.importer.api->call(made.importer.engine, &area, made.importer.mirrors[0], PROBE_SCALARS, 0, &call) ==
          WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED);
    pair_free(&made);
}

/** Runs one test, naming it first, so a test that hangs is named by the last line printed. */
#define RUN(test)                \
    do {                         \
        printf("%s\n", #test);   \
        fflush(stdout);          \
        test();                  \
    } while (0)

int main(void) {
    RUN(check_scalars_stage_as_the_form_says);
    RUN(check_texts_stage_null_apart_from_empty);
    RUN(check_a_whole_sample_round_trips);
    RUN(check_a_host_provider_answers_staged);
    RUN(check_a_native_provider_answers_in_c_memory);
    RUN(check_a_host_provider_of_two_capabilities_names_each);
    RUN(check_a_release_names_the_capability_that_answered);
    RUN(check_a_host_is_told_of_a_release_after_its_call_with_the_handle);
    RUN(check_an_engine_destroyed_under_a_call_makes_no_release_it_held_back);
    RUN(check_a_binding_calls_a_mirror_and_invokes_c);
    RUN(check_a_host_reflection_leaves_no_block);
    RUN(check_a_staged_reflection_leaves_no_block);
    RUN(check_a_held_answer_is_released_by_its_reference);
    RUN(check_an_adopted_definition_is_served_as_serve_records);
    RUN(check_a_nested_serve_into_an_adopted_definition_is_refused_while_the_loop_waits);
    RUN(check_a_call_back_within_a_serve_is_refused_while_the_loop_waits);
    RUN(check_a_call_back_through_c_within_an_entered_serve_is_refused_while_the_loop_waits);
    RUN(check_releasing_a_handle_refuses_serves_queued_for_what_its_call_lent);
    RUN(check_a_queued_cancel_taken_back_by_a_release_counts_no_served_call_out);
    RUN(check_a_handle_reference_outliving_its_handle_answers_ended);
    RUN(check_a_marked_call_is_marked_before_its_frame_leaves);
    RUN(check_two_marked_threads_each_refuse_what_is_nested_in_their_wait);
    RUN(check_an_answer_before_its_serve_is_queued_is_malformed);
    RUN(check_a_serve_staged_while_its_lending_handle_is_released_is_refused);
    RUN(check_a_call_read_as_its_connection_ends_is_never_served);
    RUN(check_a_crossing_is_counted_before_its_answer_leaves);
    RUN(check_a_release_on_a_marked_thread_refuses_rather_than_waits);
    RUN(check_a_definition_another_call_still_holds_is_served_after_one_release);
    RUN(check_a_description_handed_twice_on_a_connection_is_one_reference);
    RUN(check_references_stop_at_their_bounds);
    RUN(check_inputs_longer_than_their_capacity_are_malformed);
    return check_summary("wire_staged_test");
}
