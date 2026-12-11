#include "weivel/wire_engine.h"
#include "wire/probe.h"
#include "wire_engine_internal.h"

#include <stdlib.h>
#include <string.h>

/**
 * @file
 * libFuzzer harness for the staged form's decode: the first byte picks one of the probe's operations and a part, the
 * rest is what a binding staged. A part that decodes is staged again from what was read and decoded once more, so the
 * writer is driven by everything the reader accepts.
 */

static weivel_standard_wire_engine *made;
static engine_shape *probe_shape;

static int ready(void) {
    const weivel_standard_wire_engine_functions *api;
    weivel_standard_wire_engine_options options;
    if (made != NULL) {
        return 1;
    }
    api = weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    memset(&options, 0, sizeof options);
    options.size = (uint32_t)sizeof options;
    options.version = WEIVEL_STANDARD_WIRE_ENGINE_VERSION;
    options.submit = (weivel_standard_wire_engine_submit)(void (*)(void))abort;
    options.seed = 1;
    if (api == NULL || api->create(&options, &made) != WEIVEL_STANDARD_WIRE_ENGINE_DONE ||
        api->contract(made, "probe", wire_probe_description(), NULL) != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        abort();
    }
    probe_shape = ENGINE_OF(made)->contracts->shape;
    return 1;
}

static void release_storages(engine_run *run, void **storages) {
    size_t at;
    for (at = 0; at + 1 < run->shape->description->operations[run->operation].parameter_count; at++) {
        weivel_standard_wire_storage_release(storages[at]);
        storages[at] = NULL;
    }
}

/** Decodes `bytes` as the part into a fresh run, answering the decode's status. */
static weivel_status decode_into(engine_run *run, weivel_standard_wire_part part, const uint8_t *bytes, size_t length,
                                 void **storages) {
    engine_staging staging;
    engine_staging_begin(&staging, ENGINE_OF(made), NULL);
    return wire_staged_decode(probe_shape->wire, run->operation, part, bytes, length, (void *const *)run->arguments,
                              &staging.handles, &staging.staged, NULL, storages, NULL);
}

static void stage_again(engine_run *run, weivel_standard_wire_part part) {
    engine_staging staging;
    weivel_standard_wire_buffer buffer;
    void *storages[16];
    engine_run *again;
    memset(&buffer, 0, sizeof buffer);
    buffer.size = (uint32_t)sizeof buffer;
    engine_staging_begin(&staging, ENGINE_OF(made), NULL);
    if (wire_staged_encode(probe_shape->wire, run->operation, part, (void *const *)run->arguments, &staging.handles,
                           &staging.staged, NULL, &buffer, NULL) == WEIVEL_STATUS_OK) {
        again = engine_run_prepare(ENGINE_OF(made), probe_shape, run->operation);
        if (again != NULL) {
            memset(storages, 0, sizeof storages);
            if (decode_into(again, part, buffer.bytes, buffer.length, storages) != WEIVEL_STATUS_OK) {
                abort();
            }
            engine_free_decoded_answers(probe_shape, again->operation, again->answers);
            release_storages(again, storages);
            engine_run_free(again);
        }
    }
    weivel_standard_wire_buffer_release(&buffer);
    engine_staging_discard(&staging);
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size);

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    static const weivel_standard_wire_part parts[3] = {WEIVEL_STANDARD_WIRE_INPUTS, WEIVEL_STANDARD_WIRE_ANSWERS,
                                                       WEIVEL_STANDARD_WIRE_REFUSAL};
    size_t operation;
    weivel_standard_wire_part part;
    engine_run *run;
    void *storages[16];
    if (size == 0 || !ready()) {
        return 0;
    }
    operation = (size_t)(data[0] & 0x0F) % probe_shape->operation_count;
    part = parts[(data[0] >> 4) % 3];
    if (probe_shape->description->operations[operation].returns == (uint32_t)WEIVEL_STANDARD_DESCRIBED_NOTHING ||
        (part == WEIVEL_STANDARD_WIRE_REFUSAL && !engine_takes_refusal(probe_shape, operation))) {
        return 0;
    }
    run = engine_run_prepare(ENGINE_OF(made), probe_shape, operation);
    if (run == NULL) {
        return 0;
    }
    memset(storages, 0, sizeof storages);
    if (decode_into(run, part, data + 1, size - 1, storages) == WEIVEL_STATUS_OK) {
        stage_again(run, part);
        engine_free_decoded_answers(probe_shape, run->operation, run->answers);
    }
    release_storages(run, storages);
    engine_run_free(run);
    return 0;
}
