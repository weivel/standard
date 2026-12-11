/**
 * @file
 * The codec with each allocation failing in turn: making the contract, encoding and decoding every part, and refusing
 * bytes with a refusal to fill. Every failure answers OUT_OF_MEMORY and leaves no block behind.
 */

#include "allocation.h"
#include "check.h"
#include "wire/probe.h"
#include "wire/kinds.h"
#include "wire/samples.h"

#include "weivel/wire.h"

#include <string.h>

#define PROBE_PARAMETERS 12

static void release_storages(void **storages) {
    size_t at;
    for (at = 0; at < PROBE_PARAMETERS; at++) {
        weivel_standard_wire_storage_release(storages[at]);
        storages[at] = NULL;
    }
}

static weivel_status cross_inputs(const weivel_standard_wire_contract *contract, weivel_standard_wire_buffer *buffer) {
    probe_sample sample = full_sample();
    const probe_sample *handed = &sample;
    const probe_sample *received = NULL;
    void *unused = NULL;
    void *sent[] = {&handed, &unused, &unused};
    void *arrived[] = {&received, &unused, &unused};
    void *storages[PROBE_PARAMETERS] = {0};
    weivel_status status;
    sample.size = (uint32_t)offsetof(probe_sample, held);
    status = weivel_standard_wire_encode(contract, PROBE_REFLECT, WEIVEL_STANDARD_WIRE_INPUTS, sent,
                                                       NULL, NULL, buffer, NULL);
    if (status == WEIVEL_STATUS_OK) {
        status = weivel_standard_wire_decode(contract, PROBE_REFLECT, WEIVEL_STANDARD_WIRE_INPUTS, buffer->bytes,
                                             buffer->length, arrived, NULL, NULL, storages, NULL);
    }
    if (status == WEIVEL_STATUS_OK) {
        CHECK(received != NULL && received->ratio_count == 2 && received->value_count == 0);
    }
    release_storages(storages);
    return status;
}

static weivel_status cross_answers(const weivel_standard_wire_contract *contract,
                                   weivel_standard_wire_buffer *buffer) {
    probe_reflection answered;
    probe_reflection received;
    probe_reflection *answered_pointer = &answered;
    probe_reflection *received_pointer = &received;
    void *refusal_pointer = NULL;
    void *unused = NULL;
    void *sent[] = {&unused, &answered_pointer, &refusal_pointer};
    void *arrived[] = {&unused, &received_pointer, &refusal_pointer};
    void *storages[PROBE_PARAMETERS] = {0};
    weivel_status status;
    memset(&answered, 0, sizeof answered);
    answered.size = (uint32_t)sizeof answered;
    answered.sample = full_sample();
    memset(&received, 0, sizeof received);
    received.size = (uint32_t)sizeof received;
    buffer->length = 0;
    status = weivel_standard_wire_encode(contract, PROBE_REFLECT, WEIVEL_STANDARD_WIRE_ANSWERS, sent, NULL, NULL,
                                         buffer, NULL);
    if (status == WEIVEL_STATUS_OK) {
        status = weivel_standard_wire_decode(contract, PROBE_REFLECT, WEIVEL_STANDARD_WIRE_ANSWERS, buffer->bytes,
                                             buffer->length, arrived, NULL, NULL, storages, NULL);
    }
    weivel_standard_wire_storage_release(received.storage);
    release_storages(storages);
    return status;
}

static weivel_status refuse_cut_bytes(const weivel_standard_wire_contract *contract,
                                      const weivel_standard_wire_buffer *buffer) {
    weivel_standard_refusal refusal;
    const probe_sample *received = NULL;
    void *unused = NULL;
    void *arrived[] = {&received, &unused, &unused};
    void *storages[PROBE_PARAMETERS] = {0};
    weivel_status status;
    memset(&refusal, 0, sizeof refusal);
    refusal.size = (uint32_t)sizeof refusal;
    status = weivel_standard_wire_decode(contract, PROBE_REFLECT, WEIVEL_STANDARD_WIRE_INPUTS, buffer->bytes,
                                         buffer->length / 2, arrived, NULL, NULL, storages, &refusal);
    weivel_standard_refusal_release(&refusal);
    return status == WEIVEL_STATUS_MALFORMED ? WEIVEL_STATUS_OK : status;
}

static weivel_status name_listener(void *context, const weivel_standard_description *description,
                                   const void *definition, uint32_t *whose, uint64_t *id) {
    (void)context;
    (void)description;
    (void)definition;
    *whose = WEIVEL_STANDARD_WIRE_SENDERS;
    *id = 7;
    return WEIVEL_STATUS_OK;
}

static weivel_status find_listener(void *context, const weivel_standard_description *description, uint32_t whose,
                                   uint64_t id, const uint8_t *offered, size_t offered_length,
                                   const weivel_standard_description **recorded, const void **definition) {
    (void)whose;
    (void)id;
    (void)offered;
    (void)offered_length;
    *recorded = description;
    *definition = context;
    return WEIVEL_STATUS_OK;
}

static weivel_status hold_any(void *context, size_t parameter, const void *answer, uint64_t *id) {
    (void)context;
    (void)parameter;
    (void)answer;
    *id = 9;
    return WEIVEL_STATUS_OK;
}

static weivel_status held_any(void *context, size_t parameter, const void *answer, uint64_t id) {
    (void)context;
    (void)parameter;
    (void)answer;
    (void)id;
    return WEIVEL_STATUS_OK;
}

static weivel_status heard_nothing(void *context, uint64_t value) {
    (void)context;
    (void)value;
    return WEIVEL_STATUS_OK;
}

/** Crosses an offer whose described definition is a listener with its description, and frees what arrived. */
static weivel_status cross_a_described_definition(void) {
    weivel_standard_wire_contract *contract = NULL;
    weivel_standard_wire_handles handles;
    weivel_standard_wire_buffer buffer;
    listener served;
    offered answer;
    offered arrived;
    offered *answer_at = &answer;
    offered *arrived_at = &arrived;
    uint64_t amount = 0;
    void *arguments[2] = {&amount, &answer_at};
    void *into[2] = {&amount, &arrived_at};
    void *storages[2] = {0};
    weivel_status status;
    memset(&served, 0, sizeof served);
    served.size = (uint32_t)sizeof served;
    served.hear = heard_nothing;
    memset(&handles, 0, sizeof handles);
    handles.size = (uint32_t)sizeof handles;
    handles.context = &served;
    handles.name_definition = name_listener;
    handles.find_definition = find_listener;
    handles.hold_answer = hold_any;
    handles.held_answer = held_any;
    memset(&buffer, 0, sizeof buffer);
    buffer.size = (uint32_t)sizeof buffer;
    memset(&answer, 0, sizeof answer);
    answer.size = (uint32_t)sizeof answer;
    answer.served = &served;
    answer.served_description = wire_takes_definition_description()->definitions[0];
    memset(&arrived, 0, sizeof arrived);
    arrived.size = (uint32_t)sizeof arrived;
    status = weivel_standard_wire_contract_make(wire_carries_description_description(), &contract, NULL);
    if (status == WEIVEL_STATUS_OK) {
        status = weivel_standard_wire_encode(contract, 0, WEIVEL_STANDARD_WIRE_ANSWERS, arguments, &handles, NULL,
                                             &buffer, NULL);
    }
    if (status == WEIVEL_STATUS_OK) {
        status = weivel_standard_wire_decode(contract, 0, WEIVEL_STANDARD_WIRE_ANSWERS, buffer.bytes, buffer.length,
                                             into, &handles, NULL, storages, NULL);
    }
    weivel_standard_wire_storage_release(storages[1]);
    weivel_standard_wire_buffer_release(&buffer);
    weivel_standard_wire_contract_release(contract);
    return status;
}

static weivel_status run_once(void) {
    weivel_standard_wire_contract *contract = NULL;
    weivel_standard_wire_buffer buffer;
    weivel_status status;
    memset(&buffer, 0, sizeof buffer);
    buffer.size = (uint32_t)sizeof buffer;
    status = weivel_standard_wire_contract_make(wire_probe_description(), &contract, NULL);
    if (status == WEIVEL_STATUS_OK) {
        status = cross_inputs(contract, &buffer);
    }
    if (status == WEIVEL_STATUS_OK) {
        status = refuse_cut_bytes(contract, &buffer);
    }
    if (status == WEIVEL_STATUS_OK) {
        status = cross_answers(contract, &buffer);
    }
    if (status == WEIVEL_STATUS_OK) {
        status = cross_a_described_definition();
    }
    weivel_standard_wire_buffer_release(&buffer);
    weivel_standard_wire_contract_release(contract);
    return status;
}

static void every_failed_allocation_leaves_nothing(void) {
    uint64_t nth;
    for (nth = 1; nth < 10000; nth++) {
        weivel_status status;
        int failed;
        weivel_standard_memory_fail_at(nth);
        status = run_once();
        failed = weivel_standard_memory_failed();
        weivel_standard_memory_fail_at(0);
        CHECK(weivel_standard_memory_live_blocks() == 0);
        if (!failed) {
            CHECK(status == WEIVEL_STATUS_OK);
            CHECK(nth > 1);
            return;
        }
        if (status != WEIVEL_STATUS_OUT_OF_MEMORY) {
            fprintf(stderr, "failing allocation %llu answered %d\n", (unsigned long long)nth, (int)status);
        }
        CHECK(status == WEIVEL_STATUS_OUT_OF_MEMORY);
    }
    CHECK(!"the run never settled");
}

int main(void) {
    every_failed_allocation_leaves_nothing();
    return check_summary("wire_memory_test");
}
