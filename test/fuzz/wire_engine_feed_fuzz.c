#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "weivel/wire.h"
#include "weivel/wire_engine.h"
#include "wire/kinds.h"
#include "wire/probe.h"

/**
 * @file
 * libFuzzer harness for the engine's feed path: two engines pass a real handshake and list over in-memory buffers,
 * then the fuzzer's bytes are fed to one side as if the other had sent them, the first byte choosing which. Every call
 * a fed frame hands the pool runs once the feed returned, as a pool thread would. Built with WEIVEL_STANDARD_FUZZ.
 * With ENGINE_FUZZ_FRESH both engines are made and freed for every input, so a leak shows. With ENGINE_FUZZ_SEEDS it
 * is instead a program writing a seed corpus of well-formed frames into the directory named.
 */

typedef struct buffer {
    uint8_t *bytes;
    size_t length;
    size_t capacity;
} buffer;

static size_t sink(void *context, const uint8_t *bytes, size_t length) {
    buffer *into = context;
    if (into->length + length > into->capacity) {
        size_t capacity = (into->length + length) * 2;
        uint8_t *grown = realloc(into->bytes, capacity);
        if (grown == NULL) {
            return 0;
        }
        into->bytes = grown;
        into->capacity = capacity;
    }
    memcpy(into->bytes + into->length, bytes, length);
    into->length += length;
    return length;
}

#define MOST_RUNS 4096

typedef struct pool {
    uint64_t runs[MOST_RUNS];
    size_t count;
} pool;

static int submit(void *context, uint64_t run, uint32_t blocking) {
    pool *queued = context;
    (void)blocking;
    if (queued->count == MOST_RUNS) {
        return 0;
    }
    queued->runs[queued->count++] = run;
    return 1;
}

typedef struct side {
    weivel_standard_wire_engine *engine;
    uint64_t export_id;
    uint64_t connection;
    buffer written;
    pool runs;
} side;

static const weivel_standard_wire_engine_functions *api;
static const uint8_t SECRET[32] = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15, 16,
                                   17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31, 32};
static uint64_t nonce_counter;

static weivel_status scalars(void *context, uint32_t flags, uint64_t big, int64_t delta, double ratio, size_t amount,
                             uint32_t *inverted, uint64_t *doubled, int64_t *negated, double *half, size_t *grown) {
    (void)context;
    *inverted = ~flags;
    *doubled = big * 2;
    *negated = (int64_t)(0 - (uint64_t)delta);
    *half = ratio / 2;
    *grown = amount + 1;
    return WEIVEL_STATUS_OK;
}

static weivel_status find(void *context, const char *key, const char *const *keys, size_t key_count,
                          const uint8_t *bytes, size_t length, const char **found,
                          weivel_standard_service_refusal *refusal) {
    (void)context;
    (void)keys;
    (void)bytes;
    (void)length;
    (void)refusal;
    *found = key_count > 0 ? "found" : key;
    return WEIVEL_STATUS_OK;
}

typedef struct probe_cursor {
    double position;
} probe_cursor;

static weivel_status open_walk(void *context, const char *label, probe_cursor **cursor,
                               weivel_standard_service_refusal *refusal) {
    (void)context;
    (void)label;
    (void)refusal;
    *cursor = calloc(1, sizeof **cursor);
    return *cursor == NULL ? WEIVEL_STATUS_OUT_OF_MEMORY : WEIVEL_STATUS_OK;
}

static weivel_status step(void *context, probe_cursor *cursor, const probe_point *points, size_t point_count,
                          double *position) {
    (void)context;
    (void)points;
    if (cursor == NULL) {
        return WEIVEL_STATUS_REFUSED;
    }
    cursor->position += (double)point_count;
    *position = cursor->position;
    return WEIVEL_STATUS_OK;
}

static void release_cursor(void *context, probe_cursor *cursor) {
    (void)context;
    free(cursor);
}

static void release_nothing(void *context, void *answer) {
    (void)context;
    (void)answer;
}

static weivel_status subscribe(void *context, uint64_t topic, const listener *heard) {
    (void)context;
    (void)topic;
    (void)heard;
    return WEIVEL_STATUS_OK;
}

static weivel_status lend(void *context, const listener **lent);

static weivel_status hear(void *context, uint64_t value) {
    (void)context;
    (void)value;
    return WEIVEL_STATUS_OK;
}

static weivel_status wake(void *context) {
    (void)context;
    return WEIVEL_STATUS_OK;
}

static const listener EXPORTED = {(uint32_t)sizeof(listener), NULL, hear, wake};

static weivel_status lend(void *context, const listener **lent) {
    (void)context;
    *lent = &EXPORTED;
    return WEIVEL_STATUS_OK;
}

static weivel_status borrow(void *context, uint64_t amount, loan *answer) {
    (void)context;
    answer->lent = &EXPORTED;
    answer->amount = amount;
    return WEIVEL_STATUS_OK;
}

static void release_loan(void *context, loan *answer) {
    (void)context;
    (void)answer;
}

static probe PROBE;
static takes_definition TAKES;
static answers_definition ANSWERS;
static carries_definition CARRIES;

static void make_providers(void) {
    PROBE.size = (uint32_t)sizeof PROBE;
    PROBE.scalars = scalars;
    PROBE.find = find;
    PROBE.open = open_walk;
    PROBE.step = step;
    PROBE.release_cursor = release_cursor;
    PROBE.release_reflection = (void (*)(void *, probe_reflection *))release_nothing;
    PROBE.release_tree = (void (*)(void *, weivel_standard_value_tree *))release_nothing;
    PROBE.release_outline = (void (*)(void *, probe_outline *))release_nothing;
    PROBE.release_refusal = (void (*)(void *, weivel_standard_service_refusal *))release_nothing;
    TAKES.size = (uint32_t)sizeof TAKES;
    TAKES.subscribe = subscribe;
    ANSWERS.size = (uint32_t)sizeof ANSWERS;
    ANSWERS.lend = lend;
    CARRIES.size = (uint32_t)sizeof CARRIES;
    CARRIES.borrow = borrow;
    CARRIES.release_loan = release_loan;
}

static const char *const CAPABILITIES[4] = {"probe", "takes", "answers", "carries"};

static const weivel_standard_description *description_of(size_t at) {
    switch (at) {
    case 0:
        return wire_probe_description();
    case 1:
        return wire_takes_definition_description();
    case 2:
        return wire_answers_definition_description();
    default:
        return wire_carries_definition_description();
    }
}

static const void *definition_of(size_t at) {
    switch (at) {
    case 0:
        return &PROBE;
    case 1:
        return &TAKES;
    case 2:
        return &ANSWERS;
    default:
        return &CARRIES;
    }
}

static void run_all(side *made) {
    while (made->runs.count > 0) {
        uint64_t run = made->runs.runs[--made->runs.count];
        api->run(made->engine, run, NULL, NULL);
    }
}

static void drain(side *made) {
    uint8_t out[16384];
    weivel_standard_wire_engine_area area;
    uint32_t count = 0;
    uint32_t pending = 0;
    memset(&area, 0, sizeof area);
    area.size = (uint32_t)sizeof area;
    area.out = out;
    area.out_capacity = sizeof out;
    while (api->records(made->engine, &area, &count, &pending) == WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
    }
}

static int make_engine(side *made, int exports) {
    weivel_standard_wire_engine_options options;
    size_t at;
    memset(made, 0, sizeof *made);
    memset(&options, 0, sizeof options);
    options.size = (uint32_t)sizeof options;
    options.version = WEIVEL_STANDARD_WIRE_ENGINE_VERSION;
    options.submit = submit;
    options.submit_context = &made->runs;
    options.seed = 99;
    if (api->create(&options, &made->engine) != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        return 0;
    }
    for (at = 0; at < 4; at++) {
        api->contract(made->engine, CAPABILITIES[at], description_of(at), NULL);
    }
    if (exports) {
        weivel_standard_host_export planned;
        memset(&planned, 0, sizeof planned);
        planned.capabilities = CAPABILITIES;
        planned.capability_count = 4;
        api->export_capabilities(made->engine, &planned, &made->export_id);
        for (at = 0; at < 4; at++) {
            weivel_standard_wire_engine_provider provider;
            uint64_t provider_id = 0;
            memset(&provider, 0, sizeof provider);
            provider.size = (uint32_t)sizeof provider;
            provider.capability = CAPABILITIES[at];
            provider.import_name = "fuzz";
            provider.identity = "fuzz.identity";
            provider.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE;
            provider.definition = definition_of(at);
            api->provide(made->engine, made->export_id, &provider, &provider_id);
        }
    }
    return 1;
}

static int open_side(side *made, uint32_t role) {
    weivel_standard_wire_engine_opening opening;
    uint8_t nonce[32];
    made->written.length = 0;
    nonce_counter++;
    memset(nonce, 0x5A, sizeof nonce);
    memcpy(nonce, &nonce_counter, sizeof nonce_counter);
    nonce[31] = (uint8_t)role;
    memset(&opening, 0, sizeof opening);
    opening.size = (uint32_t)sizeof opening;
    opening.role = role;
    opening.export_id = made->export_id;
    opening.secret = SECRET;
    opening.secret_length = sizeof SECRET;
    opening.nonce = nonce;
    opening.try_write = sink;
    opening.try_write_context = &made->written;
    return api->open(made->engine, &opening, &made->connection) == WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/** Hands what one side wrote to the other, until neither writes. */
static void shuttle(side *exporter, side *importer) {
    int moved = 1;
    while (moved) {
        moved = 0;
        if (exporter->written.length > 0) {
            size_t length = exporter->written.length;
            exporter->written.length = 0;
            api->feed(importer->engine, importer->connection, exporter->written.bytes, length, NULL, NULL, NULL);
            moved = 1;
        }
        if (importer->written.length > 0) {
            size_t length = importer->written.length;
            importer->written.length = 0;
            api->feed(exporter->engine, exporter->connection, importer->written.bytes, length, NULL, NULL, NULL);
            moved = 1;
        }
        run_all(exporter);
        run_all(importer);
        drain(exporter);
        drain(importer);
    }
}

static void end_side(side *made) {
    api->end(made->engine, made->connection, 0, NULL);
    run_all(made);
    drain(made);
}

static void free_side(side *made) {
    api->destroy(made->engine);
    free(made->written.bytes);
}

/** How many inputs one pair of engines takes before it is made afresh, since each keeps its stand-ins until destroy. */
#if defined(ENGINE_FUZZ_FRESH)
#define INPUTS_PER_ENGINE 1
#else
#define INPUTS_PER_ENGINE 256
#endif

static side exporter;
static side importer;
static unsigned inputs_since_made;

static int engines_ready(void) {
    if (api == NULL) {
        api = weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
        make_providers();
    }
    if (inputs_since_made == INPUTS_PER_ENGINE) {
        free_side(&importer);
        free_side(&exporter);
        inputs_since_made = 0;
    }
    if (inputs_since_made++ == 0) {
        return make_engine(&exporter, 1) && make_engine(&importer, 0);
    }
    return 1;
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (size == 0 || !engines_ready() || !open_side(&exporter, WEIVEL_STANDARD_WIRE_ENGINE_ROLE_ACCEPTED) ||
        !open_side(&importer, WEIVEL_STANDARD_WIRE_ENGINE_ROLE_CONNECTED)) {
        return 0;
    }
    shuttle(&exporter, &importer);
    if (data[0] & 1) {
        api->feed(exporter.engine, exporter.connection, data + 1, size - 1, NULL, NULL, NULL);
    } else {
        api->feed(importer.engine, importer.connection, data + 1, size - 1, NULL, NULL, NULL);
    }
    run_all(&exporter);
    run_all(&importer);
    drain(&exporter);
    drain(&importer);
    end_side(&importer);
    end_side(&exporter);
#if defined(ENGINE_FUZZ_FRESH)
    free_side(&importer);
    free_side(&exporter);
    inputs_since_made = 0;
#endif
    return 0;
}

#if defined(ENGINE_FUZZ_SEEDS)

static void put_u32(buffer *into, uint32_t value) {
    uint8_t bytes[4] = {(uint8_t)value, (uint8_t)(value >> 8), (uint8_t)(value >> 16), (uint8_t)(value >> 24)};
    sink(into, bytes, 4);
}

static void put_u64(buffer *into, uint64_t value) {
    put_u32(into, (uint32_t)value);
    put_u32(into, (uint32_t)(value >> 32));
}

static void seed(const char *directory, const char *name, uint8_t chooser, uint32_t kind, uint64_t call,
                 uint32_t operation, const buffer *payload) {
    char path[1024];
    FILE *file;
    buffer frame = {NULL, 0, 0};
    sink(&frame, &chooser, 1);
    put_u32(&frame, (uint32_t)(20 + payload->length));
    put_u32(&frame, kind);
    put_u64(&frame, call);
    put_u32(&frame, operation);
    put_u32(&frame, 0);
    sink(&frame, payload->bytes, payload->length);
    snprintf(path, sizeof path, "%s/%s", directory, name);
    file = fopen(path, "wb");
    if (file != NULL) {
        fwrite(frame.bytes, 1, frame.length, file);
        fclose(file);
    }
    free(frame.bytes);
}

/** Encodes the inputs of a call of the probe's `scalars` as the codec writes them. */
static void encode_scalars(buffer *payload) {
    weivel_standard_wire_contract *contract = NULL;
    weivel_standard_wire_buffer part;
    uint32_t flags = 7;
    uint64_t big = 9;
    int64_t delta = -3;
    double ratio = 0.5;
    size_t amount = 4;
    void *arguments[10] = {&flags, &big, &delta, &ratio, &amount, NULL, NULL, NULL, NULL, NULL};
    memset(&part, 0, sizeof part);
    part.size = (uint32_t)sizeof part;
    weivel_standard_wire_contract_make(wire_probe_description(), &contract, NULL);
    weivel_standard_wire_encode(contract, 3, WEIVEL_STANDARD_WIRE_INPUTS, arguments, NULL, NULL, &part, NULL);
    sink(payload, part.bytes, part.length);
    weivel_standard_wire_buffer_release(&part);
    weivel_standard_wire_contract_release(contract);
}

int main(int argc, char **argv) {
    buffer payload = {NULL, 0, 0};
    const char *directory = argc > 1 ? argv[1] : ".";
    put_u32(&payload, 0);
    put_u64(&payload, 77);
    encode_scalars(&payload);
    seed(directory, "call-scalars", 1, WEIVEL_STANDARD_WIRE_CALL, 1, 3, &payload);
    payload.length = 0;
    put_u32(&payload, 2);
    put_u64(&payload, 77);
    seed(directory, "call-lend", 1, WEIVEL_STANDARD_WIRE_CALL, 2, 0, &payload);
    payload.length = 0;
    put_u32(&payload, 0);
    put_u64(&payload, 1);
    seed(directory, "release-cursor", 1, WEIVEL_STANDARD_WIRE_ONE_WAY, 0, 10, &payload);
    payload.length = 0;
    put_u64(&payload, 1);
    put_u64(&payload, 1);
    sink(&payload, (const uint8_t[]){2}, 1);
    put_u32(&payload, 1);
    seed(directory, "release", 1, WEIVEL_STANDARD_WIRE_RELEASE, 0, 0, &payload);
    payload.length = 0;
    put_u32(&payload, 0);
    seed(directory, "withdrawn", 1, WEIVEL_STANDARD_WIRE_WITHDRAWN, 0, 0, &payload);
    payload.length = 0;
    put_u32(&payload, 1);
    put_u32(&payload, 0);
    put_u32(&payload, 0);
    seed(directory, "list-update", 0, WEIVEL_STANDARD_WIRE_LIST_UPDATE, 0, 0, &payload);
    payload.length = 0;
    put_u64(&payload, 3);
    put_u64(&payload, 77);
    put_u64(&payload, 5);
    seed(directory, "definition-call", 0, WEIVEL_STANDARD_WIRE_DEFINITION_CALL, 1, 0, &payload);
    payload.length = 0;
    seed(directory, "answer", 0, WEIVEL_STANDARD_WIRE_ANSWER, 1, 0, &payload);
    free(payload.bytes);
    return 0;
}

#endif
