/**
 * @file
 * The codec: every kind of bytes crossing and arriving equal, a contract reaching a context refused, handles, the
 * refusal part, the limits, and hostile bytes, cut short, lying, or random, which must never be read past or make the
 * decoder allocate past a limit.
 */

#include "check.h"
#include "wire/probe.h"
#include "wire/kinds.h"
#include "wire/samples.h"

#include "weivel/wire.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define PROBE_PARAMETERS 12
#define FUZZ_ITERATIONS 20000

static weivel_standard_wire_contract *probe_contract;

static weivel_standard_refusal empty_refusal(void) {
    weivel_standard_refusal refusal;
    memset(&refusal, 0, sizeof refusal);
    refusal.size = (uint32_t)sizeof refusal;
    return refusal;
}

static weivel_standard_wire_buffer empty_buffer(void) {
    weivel_standard_wire_buffer buffer;
    memset(&buffer, 0, sizeof buffer);
    buffer.size = (uint32_t)sizeof buffer;
    return buffer;
}

static void release_storages(void **storages) {
    size_t at;
    for (at = 0; at < PROBE_PARAMETERS; at++) {
        weivel_standard_wire_storage_release(storages[at]);
        storages[at] = NULL;
    }
}

static int storages_empty(void *const *storages) {
    size_t at;
    for (at = 0; at < PROBE_PARAMETERS; at++) {
        if (storages[at] != NULL) {
            return 0;
        }
    }
    return 1;
}

static weivel_status encode(size_t operation, weivel_standard_wire_part part, void *const *arguments,
                            const weivel_standard_wire_handles *handles, weivel_standard_wire_buffer *buffer) {
    return weivel_standard_wire_encode(probe_contract, operation, part, arguments, handles, NULL, buffer, NULL);
}

static weivel_status decode(size_t operation, weivel_standard_wire_part part, const weivel_standard_wire_buffer *bytes,
                            void *const *arguments, const weivel_standard_wire_handles *handles, void **storages) {
    return weivel_standard_wire_decode(probe_contract, operation, part, bytes->bytes, bytes->length, arguments,
                                       handles, NULL, storages, NULL);
}

static void crosses_only_what_answers_a_status_or_releases_a_handle(void) {
    size_t operation;
    for (operation = PROBE_REFLECT; operation <= PROBE_OUTLINE; operation++) {
        CHECK(weivel_standard_wire_operation_crosses(probe_contract, operation));
    }
    CHECK(weivel_standard_wire_operation_crosses(probe_contract, PROBE_RELEASE_CURSOR));
    CHECK(!weivel_standard_wire_operation_crosses(probe_contract, PROBE_RELEASE_REFLECTION));
    CHECK(!weivel_standard_wire_operation_crosses(probe_contract, PROBE_RELEASE_TREE));
    CHECK(!weivel_standard_wire_operation_crosses(probe_contract, PROBE_RELEASE_OUTLINE));
    CHECK(!weivel_standard_wire_operation_crosses(probe_contract, PROBE_RELEASE_REFUSAL));
    CHECK(!weivel_standard_wire_operation_crosses(probe_contract, 99));
    CHECK(!weivel_standard_wire_operation_crosses(NULL, 0));
}

static void sample_crosses_as_an_input(const probe_sample *sample) {
    weivel_standard_wire_buffer buffer = empty_buffer();
    const probe_sample *handed = sample;
    const probe_sample *received = NULL;
    void *unused = NULL;
    void *sent[] = {&handed, &unused, &unused};
    void *arrived[] = {&received, &unused, &unused};
    void *storages[PROBE_PARAMETERS] = {0};
    CHECK(encode(PROBE_REFLECT, WEIVEL_STANDARD_WIRE_INPUTS, sent, NULL, &buffer) == WEIVEL_STATUS_OK);
    CHECK(decode(PROBE_REFLECT, WEIVEL_STANDARD_WIRE_INPUTS, &buffer, arrived, NULL, storages) == WEIVEL_STATUS_OK);
    CHECK(received != NULL && samples_equal(sample, received));
    CHECK(storages[0] != NULL && storages[1] == NULL && storages[2] == NULL);
    release_storages(storages);
    weivel_standard_wire_buffer_release(&buffer);
}

static void every_member_kind_crosses_as_an_input(void) {
    probe_sample full = full_sample();
    probe_sample empty = empty_sample();
    sample_crosses_as_an_input(&full);
    sample_crosses_as_an_input(&empty);
}

static void an_answered_struct_lands_in_the_consumers_struct_with_its_storage(void) {
    weivel_standard_wire_buffer buffer = empty_buffer();
    probe_reflection answered;
    probe_reflection received;
    probe_reflection *answered_pointer = &answered;
    probe_reflection *received_pointer = &received;
    void *refusal_pointer = NULL;
    void *unused = NULL;
    void *sent[] = {&unused, &answered_pointer, &refusal_pointer};
    void *arrived[] = {&unused, &received_pointer, &refusal_pointer};
    void *storages[PROBE_PARAMETERS] = {0};
    memset(&answered, 0, sizeof answered);
    answered.size = (uint32_t)sizeof answered;
    answered.sample = full_sample();
    answered.storage = &answered;
    memset(&received, 0, sizeof received);
    received.size = (uint32_t)sizeof received;
    CHECK(encode(PROBE_REFLECT, WEIVEL_STANDARD_WIRE_ANSWERS, sent, NULL, &buffer) == WEIVEL_STATUS_OK);
    CHECK(decode(PROBE_REFLECT, WEIVEL_STANDARD_WIRE_ANSWERS, &buffer, arrived, NULL, storages) == WEIVEL_STATUS_OK);
    CHECK(received.size == sizeof received);
    CHECK(samples_equal(&answered.sample, &received.sample));
    CHECK(received.storage != NULL && received.storage != &answered);
    CHECK(storages_empty(storages));
    weivel_standard_wire_storage_release(received.storage);
    weivel_standard_wire_buffer_release(&buffer);
}

static void an_answer_below_its_first_shape_is_refused(void) {
    weivel_standard_wire_buffer buffer = empty_buffer();
    probe_reflection answered;
    probe_reflection received;
    probe_reflection *answered_pointer = &answered;
    probe_reflection *received_pointer = &received;
    void *refusal_pointer = NULL;
    void *unused = NULL;
    void *sent[] = {&unused, &answered_pointer, &refusal_pointer};
    void *arrived[] = {&unused, &received_pointer, &refusal_pointer};
    void *storages[PROBE_PARAMETERS] = {0};
    weivel_standard_refusal refusal = empty_refusal();
    memset(&answered, 0, sizeof answered);
    answered.size = (uint32_t)sizeof answered;
    answered.sample = empty_sample();
    memset(&received, 0x5A, sizeof received);
    received.size = 8;
    CHECK(encode(PROBE_REFLECT, WEIVEL_STANDARD_WIRE_ANSWERS, sent, NULL, &buffer) == WEIVEL_STATUS_OK);
    CHECK(weivel_standard_wire_decode(probe_contract, PROBE_REFLECT, WEIVEL_STANDARD_WIRE_ANSWERS, buffer.bytes,
                                      buffer.length, arrived, NULL, NULL, storages,
                                      &refusal) == WEIVEL_STATUS_MALFORMED);
    check_text(refusal.path, "reflection", "an answer below its first shape: path");
    CHECK(storages_empty(storages));
    CHECK(received.storage != NULL && received.size == 8);
    weivel_standard_refusal_release(&refusal);
    answered_pointer->size = 8;
    CHECK(encode(PROBE_REFLECT, WEIVEL_STANDARD_WIRE_ANSWERS, sent, NULL, &buffer) == WEIVEL_STATUS_MALFORMED);
    weivel_standard_wire_buffer_release(&buffer);
}

static void a_tree_and_a_text_answer_land_with_their_storage(void) {
    weivel_standard_wire_buffer buffer = empty_buffer();
    weivel_standard_value_tree answered;
    weivel_standard_value_tree received;
    weivel_standard_value_tree *answered_pointer = &answered;
    weivel_standard_value_tree *received_pointer = &received;
    const char *found = "the first letter";
    const char *arrived_text = NULL;
    const char **found_pointer = &found;
    const char **arrived_pointer = &arrived_text;
    void *refusal_pointer = NULL;
    void *unused = NULL;
    void *tree_sent[] = {&unused, &answered_pointer, &refusal_pointer};
    void *tree_arrived[] = {&unused, &received_pointer, &refusal_pointer};
    void *find_sent[] = {&unused, &unused, &unused, &unused, &unused, &found_pointer, &refusal_pointer};
    void *find_arrived[] = {&unused, &unused, &unused, &unused, &unused, &arrived_pointer, &refusal_pointer};
    void *storages[PROBE_PARAMETERS] = {0};
    answered.size = (uint32_t)sizeof answered;
    answered.root = *sample_tree();
    answered.storage = NULL;
    memset(&received, 0, sizeof received);
    received.size = (uint32_t)sizeof received;
    CHECK(encode(PROBE_TREE, WEIVEL_STANDARD_WIRE_ANSWERS, tree_sent, NULL, &buffer) == WEIVEL_STATUS_OK);
    CHECK(decode(PROBE_TREE, WEIVEL_STANDARD_WIRE_ANSWERS, &buffer, tree_arrived, NULL, storages) ==
          WEIVEL_STATUS_OK);
    CHECK(values_equal(sample_tree(), &received.root) && received.storage != NULL && storages_empty(storages));
    weivel_standard_wire_storage_release(received.storage);
    buffer.length = 0;
    CHECK(encode(PROBE_FIND, WEIVEL_STANDARD_WIRE_ANSWERS, find_sent, NULL, &buffer) == WEIVEL_STATUS_OK);
    CHECK(decode(PROBE_FIND, WEIVEL_STANDARD_WIRE_ANSWERS, &buffer, find_arrived, NULL, storages) ==
          WEIVEL_STATUS_OK);
    check_text(arrived_text, found, "a text answer");
    CHECK(storages[5] != NULL && (const void *)arrived_text == storages[5]);
    release_storages(storages);
    weivel_standard_wire_buffer_release(&buffer);
}

static void texts_and_bytes_cross_as_inputs(void) {
    weivel_standard_wire_buffer buffer = empty_buffer();
    const char *key = "k\xC3\xA9y";
    static const char *const keys[] = {"a", NULL, "c"};
    const char *const *keys_pointer = keys;
    size_t key_count = 3;
    static const uint8_t bytes[] = {1, 0, 2};
    const uint8_t *bytes_pointer = bytes;
    size_t length = sizeof bytes;
    const char *key_in = NULL;
    const char *const *keys_in = NULL;
    size_t key_count_in = 0;
    const uint8_t *bytes_in = NULL;
    size_t length_in = 0;
    void *unused = NULL;
    void *sent[] = {&key, &keys_pointer, &key_count, &bytes_pointer, &length, &unused, &unused};
    void *arrived[] = {&key_in, &keys_in, &key_count_in, &bytes_in, &length_in, &unused, &unused};
    void *storages[PROBE_PARAMETERS] = {0};
    CHECK(encode(PROBE_FIND, WEIVEL_STANDARD_WIRE_INPUTS, sent, NULL, &buffer) == WEIVEL_STATUS_OK);
    CHECK(decode(PROBE_FIND, WEIVEL_STANDARD_WIRE_INPUTS, &buffer, arrived, NULL, storages) == WEIVEL_STATUS_OK);
    check_text(key_in, key, "a text input");
    CHECK(key_count_in == 3 && keys_in != NULL && strcmp(keys_in[0], "a") == 0 && keys_in[1] == NULL &&
          strcmp(keys_in[2], "c") == 0);
    CHECK(length_in == 3 && bytes_in != NULL && memcmp(bytes_in, bytes, 3) == 0);
    CHECK(storages[2] == NULL && storages[4] == NULL);
    release_storages(storages);
    weivel_standard_wire_buffer_release(&buffer);
}

/** Crosses `keys` and `bytes` as PROBE_FIND's inputs and reads back whether each arrived as NULL. */
static void cross_texts_and_bytes(const char *const *keys, const uint8_t *bytes, int *keys_null, int *bytes_null) {
    weivel_standard_wire_buffer buffer = empty_buffer();
    const char *key = "k";
    size_t key_count = 0;
    size_t length = 0;
    const char *key_in = NULL;
    const char *const *keys_in = NULL;
    size_t key_count_in = 1;
    const uint8_t *bytes_in = NULL;
    size_t length_in = 1;
    void *unused = NULL;
    void *sent[] = {&key, &keys, &key_count, &bytes, &length, &unused, &unused};
    void *arrived[] = {&key_in, &keys_in, &key_count_in, &bytes_in, &length_in, &unused, &unused};
    void *storages[PROBE_PARAMETERS] = {0};
    CHECK(encode(PROBE_FIND, WEIVEL_STANDARD_WIRE_INPUTS, sent, NULL, &buffer) == WEIVEL_STATUS_OK);
    CHECK(decode(PROBE_FIND, WEIVEL_STANDARD_WIRE_INPUTS, &buffer, arrived, NULL, storages) == WEIVEL_STATUS_OK);
    CHECK(key_count_in == 0 && length_in == 0);
    *keys_null = keys_in == NULL;
    *bytes_null = bytes_in == NULL;
    release_storages(storages);
    weivel_standard_wire_buffer_release(&buffer);
}

static void texts_and_bytes_keep_null_apart_from_empty(void) {
    static const char *const no_keys[] = {NULL};
    static const uint8_t no_bytes[] = {0};
    int keys_null = 0;
    int bytes_null = 0;
    cross_texts_and_bytes(NULL, no_bytes, &keys_null, &bytes_null);
    CHECK(keys_null && !bytes_null);
    cross_texts_and_bytes(no_keys, NULL, &keys_null, &bytes_null);
    CHECK(!keys_null && bytes_null);
}

/** Stages the wire bytes of a part, unstages what was staged, and checks it is the wire bytes again. */
static void check_part_stages_and_back(size_t operation, weivel_standard_wire_part part,
                                       const weivel_standard_wire_buffer *wire, weivel_standard_wire_buffer *staged) {
    weivel_standard_wire_buffer again = empty_buffer();
    CHECK(weivel_standard_wire_stage(probe_contract, operation, part, wire->bytes, wire->length, NULL, NULL, NULL,
                                     staged, NULL) == WEIVEL_STATUS_OK);
    CHECK(weivel_standard_wire_unstage(probe_contract, operation, part, staged->bytes, staged->length, NULL, NULL, NULL,
                                       &again, NULL) == WEIVEL_STATUS_OK);
    CHECK(again.length == wire->length && memcmp(again.bytes, wire->bytes, wire->length) == 0);
    weivel_standard_wire_buffer_release(&again);
}

static void texts_and_bytes_stage_as_the_staged_form_says(void) {
    static const uint8_t expected[] = {1, 0, 0, 0, 'k', 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0};
    weivel_standard_wire_buffer wire = empty_buffer();
    weivel_standard_wire_buffer staged = empty_buffer();
    weivel_standard_refusal refusal;
    const char *key = "k";
    const char *const *keys = NULL;
    size_t key_count = 0;
    static const uint8_t no_bytes[] = {0};
    const uint8_t *bytes = no_bytes;
    size_t length = 0;
    void *unused = NULL;
    void *sent[] = {&key, &keys, &key_count, &bytes, &length, &unused, &unused};
    CHECK(encode(PROBE_FIND, WEIVEL_STANDARD_WIRE_INPUTS, sent, NULL, &wire) == WEIVEL_STATUS_OK);
    check_part_stages_and_back(PROBE_FIND, WEIVEL_STANDARD_WIRE_INPUTS, &wire, &staged);
    CHECK(staged.length == sizeof expected && memcmp(staged.bytes, expected, sizeof expected) == 0);
    staged.bytes[4] = 0xC0;
    memset(&refusal, 0, sizeof refusal);
    refusal.size = (uint32_t)sizeof refusal;
    weivel_standard_wire_buffer_release(&wire);
    CHECK(weivel_standard_wire_unstage(probe_contract, PROBE_FIND, WEIVEL_STANDARD_WIRE_INPUTS, staged.bytes,
                                       staged.length, NULL, NULL, NULL, &wire, &refusal) == WEIVEL_STATUS_MALFORMED);
    CHECK(wire.length == 0);
    check_text(refusal.path, "key", "an ill-formed staged text: path");
    weivel_standard_refusal_release(&refusal);
    CHECK(weivel_standard_wire_stage(probe_contract, PROBE_RELEASE_REFUSAL + 1, WEIVEL_STANDARD_WIRE_INPUTS, NULL, 0,
                                     NULL, NULL, NULL, &wire, NULL) == WEIVEL_STATUS_MALFORMED);
    weivel_standard_wire_buffer_release(&staged);
    weivel_standard_wire_buffer_release(&wire);
}

static void a_reflection_answer_stages_and_back(void) {
    weivel_standard_wire_buffer wire = empty_buffer();
    weivel_standard_wire_buffer staged = empty_buffer();
    probe_reflection reflection;
    probe_reflection *answer = &reflection;
    void *unused = NULL;
    void *sent[] = {&unused, &answer, &unused};
    memset(&reflection, 0, sizeof reflection);
    reflection.size = (uint32_t)sizeof reflection;
    reflection.sample = full_sample();
    CHECK(encode(PROBE_REFLECT, WEIVEL_STANDARD_WIRE_ANSWERS, sent, NULL, &wire) == WEIVEL_STATUS_OK);
    check_part_stages_and_back(PROBE_REFLECT, WEIVEL_STANDARD_WIRE_ANSWERS, &wire, &staged);
    weivel_standard_wire_buffer_release(&staged);
    weivel_standard_wire_buffer_release(&wire);
}

static void every_scalar_crosses_bit_for_bit(void) {
    weivel_standard_wire_buffer buffer = empty_buffer();
    uint32_t flags = 0xA5A5A5A5u;
    uint64_t big = UINT64_MAX - 1;
    int64_t delta = INT64_MIN;
    double ratio;
    size_t amount = SIZE_MAX;
    uint32_t inverted = 0x01020304u;
    uint64_t doubled = 0x0102030405060708ull;
    int64_t negated = -7;
    double half = -0.0;
    size_t grown = 12345;
    uint32_t *inverted_pointer = &inverted;
    uint64_t *doubled_pointer = &doubled;
    int64_t *negated_pointer = &negated;
    double *half_pointer = &half;
    size_t *grown_pointer = &grown;
    uint32_t flags_in = 0;
    uint64_t big_in = 0;
    int64_t delta_in = 0;
    double ratio_in = 0;
    size_t amount_in = 0;
    uint32_t inverted_in = 0;
    uint64_t doubled_in = 0;
    int64_t negated_in = 0;
    double half_in = 1;
    size_t grown_in = 0;
    uint32_t *inverted_in_pointer = &inverted_in;
    uint64_t *doubled_in_pointer = &doubled_in;
    int64_t *negated_in_pointer = &negated_in;
    double *half_in_pointer = &half_in;
    size_t *grown_in_pointer = &grown_in;
    void *sent[] = {&flags, &big, &delta, &ratio, &amount, &inverted_pointer, &doubled_pointer, &negated_pointer,
                    &half_pointer, &grown_pointer};
    void *arrived[] = {&flags_in, &big_in, &delta_in, &ratio_in, &amount_in, &inverted_in_pointer,
                       &doubled_in_pointer, &negated_in_pointer, &half_in_pointer, &grown_in_pointer};
    void *storages[PROBE_PARAMETERS] = {0};
    uint64_t nan_bits = 0x7FF8000000000123ull;
    memcpy(&ratio, &nan_bits, sizeof ratio);
    CHECK(encode(PROBE_SCALARS, WEIVEL_STANDARD_WIRE_INPUTS, sent, NULL, &buffer) == WEIVEL_STATUS_OK);
    CHECK(buffer.length == 4 + 8 + 8 + 8 + 8);
    CHECK(buffer.bytes[0] == 0xA5 && buffer.bytes[4] == 0xFE && buffer.bytes[19] == 0x80);
    CHECK(decode(PROBE_SCALARS, WEIVEL_STANDARD_WIRE_INPUTS, &buffer, arrived, NULL, storages) == WEIVEL_STATUS_OK);
    CHECK(flags_in == flags && big_in == big && delta_in == delta && amount_in == amount);
    CHECK(memcmp(&ratio_in, &ratio, sizeof ratio) == 0);
    buffer.length = 0;
    CHECK(encode(PROBE_SCALARS, WEIVEL_STANDARD_WIRE_ANSWERS, sent, NULL, &buffer) == WEIVEL_STATUS_OK);
    CHECK(decode(PROBE_SCALARS, WEIVEL_STANDARD_WIRE_ANSWERS, &buffer, arrived, NULL, storages) == WEIVEL_STATUS_OK);
    CHECK(inverted_in == inverted && doubled_in == doubled && negated_in == negated && grown_in == grown);
    CHECK(memcmp(&half_in, &half, sizeof half) == 0);
    CHECK(storages_empty(storages));
    weivel_standard_wire_buffer_release(&buffer);
}

static void a_handle_crosses_as_the_id_each_side_maps(void) {
    weivel_standard_wire_buffer buffer = empty_buffer();
    int refuse = 0;
    weivel_standard_wire_handles handles = address_handles(&refuse);
    probe_cursor *cursor = (probe_cursor *)(uintptr_t)0x1234;
    probe_cursor *arrived = NULL;
    probe_cursor **cursor_pointer = &cursor;
    probe_cursor **arrived_pointer = &arrived;
    void *refusal_pointer = NULL;
    void *unused = NULL;
    void *sent[] = {&unused, &cursor_pointer, &refusal_pointer};
    void *received[] = {&unused, &arrived_pointer, &refusal_pointer};
    void *released[] = {&cursor};
    void *storages[PROBE_PARAMETERS] = {0};
    CHECK(encode(PROBE_OPEN, WEIVEL_STANDARD_WIRE_ANSWERS, sent, &handles, &buffer) == WEIVEL_STATUS_OK);
    CHECK(buffer.length == 8 && buffer.bytes[0] == 0x34 && buffer.bytes[1] == 0x12);
    CHECK(decode(PROBE_OPEN, WEIVEL_STANDARD_WIRE_ANSWERS, &buffer, received, &handles, storages) ==
          WEIVEL_STATUS_OK);
    CHECK(arrived == cursor);
    CHECK(decode(PROBE_OPEN, WEIVEL_STANDARD_WIRE_ANSWERS, &buffer, received, NULL, storages) ==
          WEIVEL_STATUS_MALFORMED);
    refuse = 1;
    arrived = NULL;
    CHECK(decode(PROBE_OPEN, WEIVEL_STANDARD_WIRE_ANSWERS, &buffer, received, &handles, storages) ==
          WEIVEL_STATUS_MALFORMED);
    CHECK(arrived == NULL && storages_empty(storages));
    buffer.length = 0;
    CHECK(encode(PROBE_OPEN, WEIVEL_STANDARD_WIRE_ANSWERS, sent, &handles, &buffer) == WEIVEL_STATUS_MALFORMED);
    CHECK(buffer.length == 0);
    refuse = 0;
    CHECK(encode(PROBE_RELEASE_CURSOR, WEIVEL_STANDARD_WIRE_INPUTS, released, &handles, &buffer) ==
          WEIVEL_STATUS_OK);
    CHECK(buffer.length == 8);
    cursor = NULL;
    buffer.length = 0;
    CHECK(encode(PROBE_RELEASE_CURSOR, WEIVEL_STANDARD_WIRE_INPUTS, released, NULL, &buffer) == WEIVEL_STATUS_OK);
    CHECK(buffer.length == 8 && buffer.bytes[0] == 0 && buffer.bytes[7] == 0);
    weivel_standard_wire_buffer_release(&buffer);
}

static void a_handle_and_an_array_of_structs_cross_as_inputs(void) {
    weivel_standard_wire_buffer buffer = empty_buffer();
    int refuse = 0;
    weivel_standard_wire_handles handles = address_handles(&refuse);
    probe_cursor *cursor = (probe_cursor *)(uintptr_t)0xBEEF;
    static const probe_point points[] = {{"p", 1, 2.0}, {"q", -3, 4.5}, {NULL, 0, 0.0}};
    const probe_point *points_pointer = points;
    size_t point_count = 3;
    probe_cursor *cursor_in = NULL;
    const probe_point *points_in = NULL;
    size_t point_count_in = 0;
    void *unused = NULL;
    void *sent[] = {&cursor, &points_pointer, &point_count, &unused};
    void *arrived[] = {&cursor_in, &points_in, &point_count_in, &unused};
    void *storages[PROBE_PARAMETERS] = {0};
    CHECK(encode(PROBE_STEP, WEIVEL_STANDARD_WIRE_INPUTS, sent, &handles, &buffer) == WEIVEL_STATUS_OK);
    CHECK(decode(PROBE_STEP, WEIVEL_STANDARD_WIRE_INPUTS, &buffer, arrived, &handles, storages) == WEIVEL_STATUS_OK);
    CHECK(cursor_in == cursor && point_count_in == 3 && points_in != NULL);
    CHECK(points_in != NULL && strcmp(points_in[1].label, "q") == 0 && points_in[1].x == -3 &&
          points_in[2].label == NULL);
    release_storages(storages);
    weivel_standard_wire_buffer_release(&buffer);
}

static void the_refusal_crosses_and_a_consumer_without_one_drops_it(void) {
    weivel_standard_wire_buffer buffer = empty_buffer();
    weivel_standard_service_refusal answered;
    weivel_standard_service_refusal received;
    weivel_standard_service_refusal *answered_pointer = &answered;
    weivel_standard_service_refusal *received_pointer = &received;
    weivel_standard_service_refusal *none = NULL;
    void *unused = NULL;
    void *sent[] = {&unused, &unused, &answered_pointer};
    void *arrived[] = {&unused, &unused, &received_pointer};
    void *dropped[] = {&unused, &unused, &none};
    void *storages[PROBE_PARAMETERS] = {0};
    answered.size = (uint32_t)sizeof answered;
    answered.detail = "it would not";
    answered.fix = "ask again";
    answered.storage = NULL;
    memset(&received, 0, sizeof received);
    received.size = (uint32_t)sizeof received;
    CHECK(encode(PROBE_REFLECT, WEIVEL_STANDARD_WIRE_REFUSAL, sent, NULL, &buffer) == WEIVEL_STATUS_OK);
    CHECK(decode(PROBE_REFLECT, WEIVEL_STANDARD_WIRE_REFUSAL, &buffer, arrived, NULL, storages) == WEIVEL_STATUS_OK);
    check_text(received.detail, "it would not", "refusal detail");
    check_text(received.fix, "ask again", "refusal fix");
    CHECK(received.storage != NULL && storages_empty(storages));
    weivel_standard_wire_storage_release(received.storage);
    CHECK(decode(PROBE_REFLECT, WEIVEL_STANDARD_WIRE_REFUSAL, &buffer, dropped, NULL, storages) == WEIVEL_STATUS_OK);
    CHECK(storages_empty(storages));
    buffer.bytes[buffer.length - 1] = 0xFF;
    CHECK(decode(PROBE_REFLECT, WEIVEL_STANDARD_WIRE_REFUSAL, &buffer, dropped, NULL, storages) ==
          WEIVEL_STATUS_MALFORMED);
    weivel_standard_wire_buffer_release(&buffer);
}

static weivel_status outline_crossing(const probe_node *root, const weivel_standard_wire_limits *limits,
                                      weivel_standard_refusal *refusal) {
    weivel_standard_wire_buffer buffer = empty_buffer();
    const probe_node *node = root;
    const probe_node *arrived = NULL;
    void *unused = NULL;
    void *sent[] = {&node, &unused, &unused};
    void *received[] = {&arrived, &unused, &unused};
    void *storages[PROBE_PARAMETERS] = {0};
    weivel_status status = weivel_standard_wire_encode(probe_contract, PROBE_OUTLINE, WEIVEL_STANDARD_WIRE_INPUTS,
                                                       sent, NULL, NULL, &buffer, NULL);
    if (status == WEIVEL_STATUS_OK) {
        status = weivel_standard_wire_decode(probe_contract, PROBE_OUTLINE, WEIVEL_STANDARD_WIRE_INPUTS, buffer.bytes,
                                             buffer.length, received, NULL, limits, storages, refusal);
    }
    if (status == WEIVEL_STATUS_OK && !outlines_equal(root, arrived)) {
        status = WEIVEL_STATUS_NONE;
    }
    if (status == WEIVEL_STATUS_OK) {
        release_storages(storages);
    }
    weivel_standard_wire_buffer_release(&buffer);
    return status;
}

static void a_struct_pointing_at_its_own_kind_crosses_within_the_depth_limit(void) {
    probe_node *chain = outline_chain(150);
    weivel_standard_wire_limits limits;
    weivel_standard_refusal refusal = empty_refusal();
    memset(&limits, 0, sizeof limits);
    limits.size = (uint32_t)sizeof limits;
    CHECK(outline_crossing(chain, NULL, NULL) == WEIVEL_STATUS_OK);
    limits.depth = 100;
    CHECK(outline_crossing(chain, &limits, &refusal) == WEIVEL_STATUS_MALFORMED);
    CHECK(refusal.path != NULL && strncmp(refusal.path, "node.next.next", 14) == 0);
    weivel_standard_refusal_release(&refusal);
    outline_free(chain);
}

static void a_cycle_in_the_callers_memory_is_refused_rather_than_followed(void) {
    weivel_standard_wire_buffer buffer = empty_buffer();
    probe_node looped;
    const probe_node *node = &looped;
    void *unused = NULL;
    void *sent[] = {&node, &unused, &unused};
    memset(&looped, 0, sizeof looped);
    looped.next = &looped;
    CHECK(encode(PROBE_OUTLINE, WEIVEL_STANDARD_WIRE_INPUTS, sent, NULL, &buffer) == WEIVEL_STATUS_MALFORMED);
    CHECK(buffer.length == 0);
    weivel_standard_wire_buffer_release(&buffer);
}

static void what_the_encoding_cannot_hold_is_refused(void) {
    weivel_standard_wire_buffer buffer = empty_buffer();
    probe_sample sample = full_sample();
    const probe_sample *handed = &sample;
    void *unused = NULL;
    void *sent[] = {&handed, &unused, &unused};
    weivel_standard_value broken = *sample_tree();
    weivel_standard_refusal refusal = empty_refusal();
    uint64_t infinity_bits = 0x7FF0000000000000ull;
    sample.points = NULL;
    CHECK(weivel_standard_wire_encode(probe_contract, PROBE_REFLECT, WEIVEL_STANDARD_WIRE_INPUTS, sent, NULL, NULL,
                                      &buffer, &refusal) == WEIVEL_STATUS_MALFORMED);
    check_text(refusal.path, "sample.points", "a NULL array beside a count");
    weivel_standard_refusal_release(&refusal);
    sample = full_sample();
    broken.kind = 99;
    sample.extra = &broken;
    CHECK(encode(PROBE_REFLECT, WEIVEL_STANDARD_WIRE_INPUTS, sent, NULL, &buffer) == WEIVEL_STATUS_MALFORMED);
    broken.kind = WEIVEL_STANDARD_VALUE_NUMBER;
    memcpy(&broken.number, &infinity_bits, sizeof broken.number);
    CHECK(encode(PROBE_REFLECT, WEIVEL_STANDARD_WIRE_INPUTS, sent, NULL, &buffer) == WEIVEL_STATUS_MALFORMED);
    sample = full_sample();
    sample.size = 4;
    CHECK(encode(PROBE_REFLECT, WEIVEL_STANDARD_WIRE_INPUTS, sent, NULL, &buffer) == WEIVEL_STATUS_MALFORMED);
    CHECK(buffer.length == 0);
    weivel_standard_wire_buffer_release(&buffer);
}

static void a_caller_compiled_before_a_member_reads_it_as_its_default(void) {
    weivel_standard_wire_buffer buffer = empty_buffer();
    probe_sample sample = full_sample();
    const probe_sample *handed = &sample;
    const probe_sample *received = NULL;
    void *unused = NULL;
    void *sent[] = {&handed, &unused, &unused};
    void *arrived[] = {&received, &unused, &unused};
    void *storages[PROBE_PARAMETERS] = {0};
    sample.size = (uint32_t)(offsetof(probe_sample, ratio_count) + sizeof(size_t));
    CHECK(encode(PROBE_REFLECT, WEIVEL_STANDARD_WIRE_INPUTS, sent, NULL, &buffer) == WEIVEL_STATUS_OK);
    CHECK(decode(PROBE_REFLECT, WEIVEL_STANDARD_WIRE_INPUTS, &buffer, arrived, NULL, storages) == WEIVEL_STATUS_OK);
    CHECK(received != NULL && received->size == sizeof(probe_sample) && received->ratio_count == 2);
    CHECK(received != NULL && received->held.kind == WEIVEL_STANDARD_VALUE_NONE && received->extra == NULL &&
          received->values == NULL && received->value_count == 0);
    release_storages(storages);
    weivel_standard_wire_buffer_release(&buffer);
}

static void refused_at(const weivel_standard_description *description, const char *path, const char *detail) {
    weivel_standard_wire_contract *contract = NULL;
    weivel_standard_refusal refusal = empty_refusal();
    CHECK(weivel_standard_wire_contract_make(description, &contract, &refusal) == WEIVEL_STATUS_REFUSED);
    CHECK(contract == NULL);
    check_text(refusal.path, path, "a contract that cannot cross: path");
    CHECK(refusal.detail != NULL && strstr(refusal.detail, detail) != NULL);
    if (refusal.detail != NULL && strstr(refusal.detail, detail) == NULL) {
        fprintf(stderr, "detail was: %s\n", refusal.detail);
    }
    CHECK(refusal.code == WEIVEL_STANDARD_REFUSAL_INVALID_VALUE);
    weivel_standard_refusal_release(&refusal);
}

static size_t type_named(const weivel_standard_description *description, const char *name) {
    size_t at;
    for (at = 0; at < description->type_count; at++) {
        if (strcmp(description->types[at].name, name) == 0) {
            return at;
        }
    }
    return SIZE_MAX;
}

/** The probe with `reflect` taking a pointer at the definition's own struct, which the description check allows. */
static void a_pointer_at_the_definition_reaches_its_context(void) {
    const weivel_standard_description *original = wire_probe_description();
    weivel_standard_description pointing = *original;
    weivel_standard_described_operation operations[PROBE_PARAMETERS];
    weivel_standard_described_parameter parameters[4];
    char path[64];
    memcpy(operations, original->operations, original->operation_count * sizeof *operations);
    memcpy(parameters, operations[PROBE_REFLECT].parameters,
           operations[PROBE_REFLECT].parameter_count * sizeof *parameters);
    parameters[1].type = "probe";
    operations[PROBE_REFLECT].parameters = parameters;
    pointing.operations = operations;
    snprintf(path, sizeof path, "types[%zu].members[1]", type_named(original, "probe"));
    refused_at(&pointing, path, "probe.context, which reflect reaches, is a CONTEXT");
}

/** The probe with `tree` answering a value tree that `release_reflection` frees as a struct. */
static void a_release_freeing_another_kind_makes_no_contract(void) {
    const weivel_standard_description *original = wire_probe_description();
    weivel_standard_description lying = *original;
    weivel_standard_wire_contract *contract = NULL;
    weivel_standard_refusal refusal = empty_refusal();
    weivel_standard_described_operation operations[PROBE_PARAMETERS];
    weivel_standard_described_parameter parameters[4];
    char path[64];
    memcpy(operations, original->operations, original->operation_count * sizeof *operations);
    memcpy(parameters, operations[PROBE_TREE].parameters, operations[PROBE_TREE].parameter_count * sizeof *parameters);
    parameters[2].release = "release_reflection";
    operations[PROBE_TREE].parameters = parameters;
    lying.operations = operations;
    snprintf(path, sizeof path, "operations[%d].parameters[2].release", (int)PROBE_TREE);
    CHECK(weivel_standard_wire_contract_make(&lying, &contract, &refusal) == WEIVEL_STATUS_MALFORMED);
    CHECK(contract == NULL);
    check_text(refusal.path, path, "a release freeing another kind: path");
    weivel_standard_refusal_release(&refusal);
    weivel_standard_wire_contract_release(contract);
}

static void made_ready(const weivel_standard_description *description) {
    weivel_standard_wire_contract *contract = NULL;
    CHECK(weivel_standard_wire_contract_make(description, &contract, NULL) == WEIVEL_STATUS_OK);
    CHECK(contract != NULL);
    weivel_standard_wire_contract_release(contract);
}

static void every_kind_but_the_context_crosses(void) {
    made_ready(wire_takes_definition_description());
    made_ready(wire_answers_definition_description());
    made_ready(wire_carries_definition_description());
    made_ready(wire_carries_description_description());
    CHECK(!weivel_standard_wire_contract_reaches_definitions(probe_contract));
    a_pointer_at_the_definition_reaches_its_context();
    a_release_freeing_another_kind_makes_no_contract();
}

static void a_malformed_description_or_call_is_refused(void) {
    weivel_standard_wire_contract *contract = NULL;
    weivel_standard_refusal refusal = empty_refusal();
    weivel_standard_refusal held = empty_refusal();
    weivel_standard_wire_buffer buffer = empty_buffer();
    weivel_standard_description broken = *wire_probe_description();
    void *storages[PROBE_PARAMETERS] = {0};
    broken.definition = "nothing";
    CHECK(weivel_standard_wire_contract_make(&broken, &contract, &refusal) == WEIVEL_STATUS_MALFORMED);
    CHECK(contract == NULL && refusal.code != 0);
    weivel_standard_refusal_release(&refusal);
    CHECK(weivel_standard_wire_contract_make(NULL, &contract, NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(weivel_standard_wire_contract_make(wire_probe_description(), NULL, NULL) == WEIVEL_STATUS_MALFORMED);
    held.code = 1;
    CHECK(weivel_standard_wire_contract_make(wire_probe_description(), &contract, &held) == WEIVEL_STATUS_MALFORMED);
    CHECK(held.code == 1 && contract == NULL);
    CHECK(weivel_standard_wire_encode(probe_contract, PROBE_RELEASE_TREE, WEIVEL_STANDARD_WIRE_INPUTS, storages, NULL,
                                      NULL, &buffer, NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(weivel_standard_wire_encode(probe_contract, PROBE_REFLECT, (weivel_standard_wire_part)7, storages, NULL,
                                      NULL, &buffer, NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(weivel_standard_wire_encode(NULL, 0, WEIVEL_STANDARD_WIRE_INPUTS, storages, NULL, NULL, &buffer, NULL) ==
          WEIVEL_STATUS_MALFORMED);
    CHECK(weivel_standard_wire_encode(probe_contract, PROBE_REFLECT, WEIVEL_STANDARD_WIRE_INPUTS, NULL, NULL, NULL,
                                      &buffer, NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(weivel_standard_wire_decode(probe_contract, PROBE_REFLECT, WEIVEL_STANDARD_WIRE_INPUTS, NULL, 0, storages,
                                      NULL, NULL, NULL, NULL) == WEIVEL_STATUS_MALFORMED);
    weivel_standard_wire_contract_release(NULL);
    weivel_standard_wire_storage_release(NULL);
}

/** A whole, valid encoding of the full sample's inputs, so its bytes can be cut and lied about. */
static weivel_standard_wire_buffer sample_bytes(void) {
    weivel_standard_wire_buffer buffer = empty_buffer();
    probe_sample sample = full_sample();
    const probe_sample *handed = &sample;
    void *unused = NULL;
    void *sent[] = {&handed, &unused, &unused};
    if (encode(PROBE_REFLECT, WEIVEL_STANDARD_WIRE_INPUTS, sent, NULL, &buffer) != WEIVEL_STATUS_OK) {
        fprintf(stderr, "sample_bytes: the sample did not encode\n");
        exit(2);
    }
    return buffer;
}

static weivel_status decode_sample(const uint8_t *bytes, size_t length, const weivel_standard_wire_limits *limits,
                                   weivel_standard_refusal *refusal) {
    const probe_sample *received = NULL;
    void *unused = NULL;
    void *arrived[] = {&received, &unused, &unused};
    void *storages[PROBE_PARAMETERS] = {0};
    weivel_status status = weivel_standard_wire_decode(probe_contract, PROBE_REFLECT, WEIVEL_STANDARD_WIRE_INPUTS,
                                                       bytes, length, arrived, NULL, limits, storages, refusal);
    if (status == WEIVEL_STATUS_OK) {
        release_storages(storages);
    } else if (!storages_empty(storages)) {
        status = WEIVEL_STATUS_NONE;
    }
    return status;
}

static void bytes_cut_short_or_running_on_are_refused(void) {
    weivel_standard_wire_buffer whole = sample_bytes();
    uint8_t *longer = malloc(whole.length + 1);
    size_t cut;
    int every_cut_refused = 1;
    for (cut = 0; cut < whole.length; cut++) {
        uint8_t *exact = malloc(cut == 0 ? 1 : cut);
        memcpy(exact, whole.bytes, cut);
        if (decode_sample(cut == 0 ? NULL : exact, cut, NULL, NULL) != WEIVEL_STATUS_MALFORMED) {
            every_cut_refused = 0;
        }
        free(exact);
    }
    CHECK(every_cut_refused);
    memcpy(longer, whole.bytes, whole.length);
    longer[whole.length] = 0;
    CHECK(decode_sample(longer, whole.length + 1, NULL, NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(decode_sample(whole.bytes, whole.length, NULL, NULL) == WEIVEL_STATUS_OK);
    free(longer);
    weivel_standard_wire_buffer_release(&whole);
}

/** The full sample's bytes from the start through its label's length, which follows a presence byte. */
#define LABEL_LENGTH_AT (1 + 4 + 8 + 8 + 8 + 8 + 1)

static void a_lying_length_is_refused_before_anything_is_taken(void) {
    weivel_standard_wire_buffer whole = sample_bytes();
    weivel_standard_refusal refusal = empty_refusal();
    CHECK(whole.bytes[0] == 1 && whole.bytes[LABEL_LENGTH_AT - 1] == 1 && whole.bytes[LABEL_LENGTH_AT] == 5);
    whole.bytes[LABEL_LENGTH_AT] = 0xFF;
    whole.bytes[LABEL_LENGTH_AT + 1] = 0xFF;
    whole.bytes[LABEL_LENGTH_AT + 2] = 0xFF;
    whole.bytes[LABEL_LENGTH_AT + 3] = 0xFF;
    CHECK(decode_sample(whole.bytes, whole.length, NULL, &refusal) == WEIVEL_STATUS_MALFORMED);
    check_text(refusal.path, "sample.label", "a lying text length: path");
    weivel_standard_refusal_release(&refusal);
    whole.bytes[LABEL_LENGTH_AT] = 5;
    whole.bytes[LABEL_LENGTH_AT + 1] = 0;
    whole.bytes[LABEL_LENGTH_AT + 2] = 0;
    whole.bytes[LABEL_LENGTH_AT + 3] = 0;
    whole.bytes[LABEL_LENGTH_AT + 4 + 2] = 0;
    CHECK(decode_sample(whole.bytes, whole.length, NULL, &refusal) == WEIVEL_STATUS_MALFORMED);
    check_text(refusal.path, "sample.label", "a text holding NUL: path");
    weivel_standard_refusal_release(&refusal);
    whole.bytes[LABEL_LENGTH_AT + 4 + 2] = 0xC0;
    CHECK(decode_sample(whole.bytes, whole.length, NULL, NULL) == WEIVEL_STATUS_MALFORMED);
    whole.bytes[LABEL_LENGTH_AT + 4 + 2] = 'b';
    whole.bytes[0] = 2;
    CHECK(decode_sample(whole.bytes, whole.length, NULL, NULL) == WEIVEL_STATUS_MALFORMED);
    whole.bytes[0] = 1;
    CHECK(decode_sample(whole.bytes, whole.length, NULL, NULL) == WEIVEL_STATUS_OK);
    weivel_standard_wire_buffer_release(&whole);
}

/** Where the sample's `tags` count lies: after the presence byte, the scalars and an absent label. */
#define TAGS_COUNT_AT (1 + 4 + 8 + 8 + 8 + 8 + 1)

static void huge_counts_are_refused_against_what_is_left(void) {
    uint8_t huge_tags[TAGS_COUNT_AT + 64];
    static const uint8_t huge_points[] = {0, 0, 0, 0, 0, 0, 0, 0, 0xFF, 0xFF, 0xFF, 0xFF, 0, 0, 0, 0};
    static const uint8_t huge_list[] = {1, 5, 0xFF, 0xFF, 0xFF, 0xFF};
    probe_cursor *cursor = NULL;
    const probe_point *points = NULL;
    size_t point_count = 0;
    const weivel_standard_value *value = NULL;
    void *unused = NULL;
    void *step[] = {&cursor, &points, &point_count, &unused};
    void *tree[] = {&value, &unused, &unused};
    void *storages[PROBE_PARAMETERS] = {0};
    weivel_standard_refusal refusal = empty_refusal();
    memset(huge_tags, 0, sizeof huge_tags);
    huge_tags[0] = 1;
    huge_tags[TAGS_COUNT_AT] = 0xFF;
    huge_tags[TAGS_COUNT_AT + 1] = 0xFF;
    huge_tags[TAGS_COUNT_AT + 2] = 0xFF;
    huge_tags[TAGS_COUNT_AT + 3] = 0x7F;
    CHECK(decode_sample(huge_tags, sizeof huge_tags, NULL, &refusal) == WEIVEL_STATUS_MALFORMED);
    check_text(refusal.path, "sample.tags", "a huge texts count: path");
    weivel_standard_refusal_release(&refusal);
    CHECK(weivel_standard_wire_decode(probe_contract, PROBE_STEP, WEIVEL_STANDARD_WIRE_INPUTS, huge_points,
                                      sizeof huge_points, step, NULL, NULL, storages, &refusal) ==
          WEIVEL_STATUS_MALFORMED);
    check_text(refusal.path, "points", "a huge array count: path");
    weivel_standard_refusal_release(&refusal);
    CHECK(weivel_standard_wire_decode(probe_contract, PROBE_TREE, WEIVEL_STANDARD_WIRE_INPUTS, huge_list,
                                      sizeof huge_list, tree, NULL, NULL, storages, &refusal) ==
          WEIVEL_STATUS_MALFORMED);
    check_text(refusal.path, "value", "a huge list count: path");
    weivel_standard_refusal_release(&refusal);
    CHECK(storages_empty(storages));
}

static weivel_status decode_tree(const uint8_t *bytes, size_t length, const weivel_standard_wire_limits *limits) {
    const weivel_standard_value *value = NULL;
    void *unused = NULL;
    void *tree[] = {&value, &unused, &unused};
    void *storages[PROBE_PARAMETERS] = {0};
    weivel_status status = weivel_standard_wire_decode(probe_contract, PROBE_TREE, WEIVEL_STANDARD_WIRE_INPUTS, bytes,
                                                       length, tree, NULL, limits, storages, NULL);
    release_storages(storages);
    return status;
}

static void a_value_tree_value_h_refuses_does_not_arrive(void) {
    static const uint8_t boolean_two[] = {1, 2, 2};
    static const uint8_t infinite[] = {1, 3, 0, 0, 0, 0, 0, 0, 0xF0, 0x7F};
    static const uint8_t unknown_kind[] = {1, 7};
    static const uint8_t none_in_a_list[] = {1, 5, 1, 0, 0, 0, 0};
    static const uint8_t none_at_the_root[] = {1, 0};
    static const uint8_t record_key_with_nul[] = {1, 6, 1, 0, 0, 0, 2, 0, 0, 0, 'a', 0, 1};
    static const uint8_t record[] = {1, 6, 1, 0, 0, 0, 2, 0, 0, 0, 'a', 'b', 1};
    CHECK(decode_tree(boolean_two, sizeof boolean_two, NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(decode_tree(infinite, sizeof infinite, NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(decode_tree(unknown_kind, sizeof unknown_kind, NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(decode_tree(none_in_a_list, sizeof none_in_a_list, NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(decode_tree(none_at_the_root, sizeof none_at_the_root, NULL) == WEIVEL_STATUS_OK);
    CHECK(decode_tree(record_key_with_nul, sizeof record_key_with_nul, NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(decode_tree(record, sizeof record, NULL) == WEIVEL_STATUS_OK);
}

static uint8_t *nested_lists(size_t depth, size_t *length) {
    uint8_t *bytes = malloc(1 + depth * 5 + 1);
    size_t at;
    bytes[0] = 1;
    for (at = 0; at < depth; at++) {
        bytes[1 + at * 5] = WEIVEL_STANDARD_VALUE_LIST;
        bytes[2 + at * 5] = 1;
        bytes[3 + at * 5] = 0;
        bytes[4 + at * 5] = 0;
        bytes[5 + at * 5] = 0;
    }
    bytes[1 + depth * 5] = WEIVEL_STANDARD_VALUE_NULL;
    *length = 1 + depth * 5 + 1;
    return bytes;
}

static void every_limit_holds(void) {
    weivel_standard_wire_limits limits;
    weivel_standard_wire_buffer whole = sample_bytes();
    size_t length;
    uint8_t *deep = nested_lists(WEIVEL_STANDARD_WIRE_DEPTH_LIMIT - 1, &length);
    uint8_t *deeper = nested_lists(WEIVEL_STANDARD_WIRE_DEPTH_LIMIT, &length);
    memset(&limits, 0, sizeof limits);
    limits.size = (uint32_t)sizeof limits;
    CHECK(decode_tree(deep, length - 5, NULL) == WEIVEL_STATUS_OK);
    CHECK(decode_tree(deeper, length, NULL) == WEIVEL_STATUS_MALFORMED);
    limits.nodes = 10;
    CHECK(decode_sample(whole.bytes, whole.length, &limits, NULL) == WEIVEL_STATUS_MALFORMED);
    limits.nodes = 0;
    limits.memory_bytes = 64;
    CHECK(decode_sample(whole.bytes, whole.length, &limits, NULL) == WEIVEL_STATUS_MALFORMED);
    limits.memory_bytes = 0;
    limits.depth = 2;
    CHECK(decode_sample(whole.bytes, whole.length, &limits, NULL) == WEIVEL_STATUS_MALFORMED);
    limits.depth = 0;
    limits.frame_bytes = 16;
    {
        probe_sample sample = full_sample();
        const probe_sample *handed = &sample;
        void *unused = NULL;
        void *sent[] = {&handed, &unused, &unused};
        weivel_standard_wire_buffer buffer = empty_buffer();
        CHECK(weivel_standard_wire_encode(probe_contract, PROBE_REFLECT, WEIVEL_STANDARD_WIRE_INPUTS, sent, NULL,
                                          &limits, &buffer, NULL) == WEIVEL_STATUS_MALFORMED);
        CHECK(buffer.length == 0);
        weivel_standard_wire_buffer_release(&buffer);
    }
    free(deep);
    free(deeper);
    weivel_standard_wire_buffer_release(&whole);
}

static void a_record_holding_a_key_twice_is_refused_both_ways(void) {
    static const uint8_t repeated[] = {1, 6, 2, 0, 0, 0, 1, 0, 0, 0, 'a', 1, 1, 0, 0, 0, 'a', 1};
    static const uint8_t distinct[] = {1, 6, 2, 0, 0, 0, 1, 0, 0, 0, 'a', 1, 1, 0, 0, 0, 'b', 1};
    static const weivel_standard_entry twice[] = {{"k", 1, {WEIVEL_STANDARD_VALUE_NULL, 0, 0, NULL, 0, NULL, NULL, 0}},
                                                  {"k", 1, {WEIVEL_STANDARD_VALUE_NULL, 0, 0, NULL, 0, NULL, NULL, 0}}};
    weivel_standard_value record = {WEIVEL_STANDARD_VALUE_RECORD, 0, 0, NULL, 0, NULL, twice, 2};
    const weivel_standard_value *handed = &record;
    void *unused = NULL;
    void *sent[] = {&handed, &unused, &unused};
    weivel_standard_wire_buffer buffer = empty_buffer();
    weivel_standard_refusal refusal = empty_refusal();
    CHECK(decode_tree(repeated, sizeof repeated, NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(decode_tree(distinct, sizeof distinct, NULL) == WEIVEL_STATUS_OK);
    CHECK(weivel_standard_wire_encode(probe_contract, PROBE_TREE, WEIVEL_STANDARD_WIRE_INPUTS, sent, NULL, NULL,
                                      &buffer, &refusal) == WEIVEL_STATUS_MALFORMED);
    check_text(refusal.path, "value", "a record holding a key twice: path");
    CHECK(buffer.length == 0);
    weivel_standard_refusal_release(&refusal);
    weivel_standard_wire_buffer_release(&buffer);
}

static void the_encoder_refuses_a_text_no_reader_would_take(void) {
    static const weivel_standard_value nul_inside = {WEIVEL_STANDARD_VALUE_TEXT, 0, 0, "a\0b", 3, NULL, NULL, 0};
    static const weivel_standard_entry bad_key[] = {
        {"\xC0", 1, {WEIVEL_STANDARD_VALUE_NULL, 0, 0, NULL, 0, NULL, NULL, 0}}};
    weivel_standard_value keyed = {WEIVEL_STANDARD_VALUE_RECORD, 0, 0, NULL, 0, NULL, bad_key, 1};
    const weivel_standard_value *handed = &nul_inside;
    const char *key = "\xFF\xFE";
    const char *const *keys = NULL;
    size_t key_count = 0;
    const uint8_t *bytes = NULL;
    size_t length = 0;
    void *unused = NULL;
    void *tree[] = {&handed, &unused, &unused};
    void *find[] = {&key, &keys, &key_count, &bytes, &length, &unused, &unused};
    weivel_standard_wire_buffer buffer = empty_buffer();
    CHECK(encode(PROBE_TREE, WEIVEL_STANDARD_WIRE_INPUTS, tree, NULL, &buffer) == WEIVEL_STATUS_MALFORMED);
    handed = &keyed;
    CHECK(encode(PROBE_TREE, WEIVEL_STANDARD_WIRE_INPUTS, tree, NULL, &buffer) == WEIVEL_STATUS_MALFORMED);
    CHECK(encode(PROBE_FIND, WEIVEL_STANDARD_WIRE_INPUTS, find, NULL, &buffer) == WEIVEL_STATUS_MALFORMED);
    key = "fine";
    CHECK(encode(PROBE_FIND, WEIVEL_STANDARD_WIRE_INPUTS, find, NULL, &buffer) == WEIVEL_STATUS_OK);
    weivel_standard_wire_buffer_release(&buffer);
}

static void a_refused_input_decode_leaves_no_variable_pointing_anywhere(void) {
    weivel_standard_wire_buffer whole = sample_bytes();
    const probe_sample *received = (const probe_sample *)&whole;
    const char *key = "stale";
    const char *const *keys = (const char *const *)&whole;
    size_t key_count = 9;
    const uint8_t *bytes = (const uint8_t *)&whole;
    size_t length = 9;
    void *unused = NULL;
    void *arrived[] = {&received, &unused, &unused};
    void *find[] = {&key, &keys, &key_count, &bytes, &length, &unused, &unused};
    void *storages[PROBE_PARAMETERS] = {0};
    static const uint8_t cut[] = {1, 1, 0, 0, 0, 'k', 2, 0, 0, 0};
    CHECK(weivel_standard_wire_decode(probe_contract, PROBE_REFLECT, WEIVEL_STANDARD_WIRE_INPUTS, whole.bytes,
                                      whole.length - 1, arrived, NULL, NULL, storages, NULL) ==
          WEIVEL_STATUS_MALFORMED);
    CHECK(received == NULL);
    CHECK(weivel_standard_wire_decode(probe_contract, PROBE_FIND, WEIVEL_STANDARD_WIRE_INPUTS, cut, sizeof cut, find,
                                      NULL, NULL, storages, NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(key == NULL && keys == NULL && key_count == 0 && bytes == NULL && length == 0);
    weivel_standard_wire_buffer_release(&whole);
}

static void a_fingerprint_names_the_revision_and_ignores_the_layout(void) {
    const weivel_standard_description *original = wire_probe_description();
    weivel_standard_description changed = *original;
    weivel_standard_described_type types[32];
    weivel_standard_described_member members[32];
    uint8_t first[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES];
    uint8_t second[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES];
    uint8_t moved[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES];
    uint8_t renamed[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES];
    size_t point = type_named(original, "probe_node");
    CHECK(original->type_count <= 32 && original->types[point].member_count <= 32);
    CHECK(weivel_standard_wire_fingerprint(original, first, NULL) == WEIVEL_STATUS_OK);
    CHECK(weivel_standard_wire_fingerprint(original, second, NULL) == WEIVEL_STATUS_OK);
    CHECK(memcmp(first, second, sizeof first) == 0);
    memcpy(types, original->types, original->type_count * sizeof *types);
    memcpy(members, original->types[point].members, original->types[point].member_count * sizeof *members);
    types[point].members = members;
    changed.types = types;
    members[1].offset += 4;
    CHECK(weivel_standard_wire_fingerprint(&changed, moved, NULL) == WEIVEL_STATUS_OK);
    CHECK(memcmp(first, moved, sizeof first) == 0);
    members[0].name = "title";
    CHECK(weivel_standard_wire_fingerprint(&changed, renamed, NULL) == WEIVEL_STATUS_OK);
    CHECK(memcmp(first, renamed, sizeof first) != 0);
    CHECK(weivel_standard_wire_fingerprint(NULL, first, NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(weivel_standard_wire_fingerprint(original, NULL, NULL) == WEIVEL_STATUS_MALFORMED);
}

static uint64_t fuzz_state = 0x9E3779B97F4A7C15ull;

static uint64_t next_random(void) {
    fuzz_state ^= fuzz_state << 13;
    fuzz_state ^= fuzz_state >> 7;
    fuzz_state ^= fuzz_state << 17;
    return fuzz_state;
}

/** Decodes `bytes` as one part of one operation, every answer target given, and frees whatever arrived. */
static weivel_status decode_anything(size_t operation, weivel_standard_wire_part part, const uint8_t *bytes,
                                     size_t length, const weivel_standard_wire_handles *handles) {
    probe_reflection reflection;
    probe_outline outline;
    weivel_standard_value_tree tree;
    weivel_standard_service_refusal refusal;
    uint64_t scalars[PROBE_PARAMETERS];
    void *targets[PROBE_PARAMETERS];
    void *arguments[PROBE_PARAMETERS];
    void *storages[PROBE_PARAMETERS] = {0};
    weivel_status status;
    size_t at;
    memset(&reflection, 0, sizeof reflection);
    reflection.size = (uint32_t)sizeof reflection;
    memset(&outline, 0, sizeof outline);
    outline.size = (uint32_t)sizeof outline;
    memset(&tree, 0, sizeof tree);
    tree.size = (uint32_t)sizeof tree;
    memset(&refusal, 0, sizeof refusal);
    refusal.size = (uint32_t)sizeof refusal;
    for (at = 0; at < PROBE_PARAMETERS; at++) {
        scalars[at] = 0;
        targets[at] = &scalars[at];
        arguments[at] = &targets[at];
    }
    if (part == WEIVEL_STANDARD_WIRE_ANSWERS && operation == PROBE_REFLECT) {
        targets[1] = &reflection;
    } else if (part == WEIVEL_STANDARD_WIRE_ANSWERS && operation == PROBE_OUTLINE) {
        targets[1] = &outline;
    } else if (part == WEIVEL_STANDARD_WIRE_ANSWERS && operation == PROBE_TREE) {
        targets[1] = &tree;
    } else if (part == WEIVEL_STANDARD_WIRE_REFUSAL) {
        for (at = 0; at < PROBE_PARAMETERS; at++) {
            targets[at] = &refusal;
        }
    }
    status = weivel_standard_wire_decode(probe_contract, operation, part, bytes, length, arguments, handles, NULL,
                                         storages, NULL);
    if (status == WEIVEL_STATUS_OK) {
        release_storages(storages);
        weivel_standard_wire_storage_release(reflection.storage);
        weivel_standard_wire_storage_release(outline.storage);
        weivel_standard_wire_storage_release(tree.storage);
        weivel_standard_wire_storage_release(refusal.storage);
    } else if (!storages_empty(storages)) {
        status = WEIVEL_STATUS_NONE;
    }
    return status;
}

static int answers_ok_or_malformed(weivel_status status) {
    return status == WEIVEL_STATUS_OK || status == WEIVEL_STATUS_MALFORMED;
}

static void random_bytes_never_reach_past_the_payload(void) {
    static const size_t operations[] = {PROBE_REFLECT, PROBE_TREE,    PROBE_FIND,    PROBE_SCALARS,
                                        PROBE_OPEN,    PROBE_STEP,    PROBE_OUTLINE, PROBE_RELEASE_CURSOR};
    static const weivel_standard_wire_part parts[] = {WEIVEL_STANDARD_WIRE_INPUTS, WEIVEL_STANDARD_WIRE_ANSWERS,
                                                      WEIVEL_STANDARD_WIRE_REFUSAL};
    int refuse = 0;
    weivel_standard_wire_handles handles = address_handles(&refuse);
    uint8_t bytes[96];
    size_t iteration;
    int every_answer_expected = 1;
    for (iteration = 0; iteration < FUZZ_ITERATIONS; iteration++) {
        size_t operation = operations[next_random() % (sizeof operations / sizeof operations[0])];
        weivel_standard_wire_part part = parts[next_random() % 3];
        size_t length = (size_t)(next_random() % sizeof bytes);
        size_t at;
        for (at = 0; at < length; at++) {
            uint64_t draw = next_random();
            bytes[at] = (uint8_t)(draw % 4 == 0 ? draw >> 8 : draw % 3);
        }
        weivel_status status = decode_anything(operation, part, length == 0 ? NULL : bytes, length, &handles);
        if (!answers_ok_or_malformed(status)) {
            fprintf(stderr, "random bytes: operation %zu part %d answered %d\n", operation, (int)part, (int)status);
            every_answer_expected = 0;
        }
    }
    CHECK(every_answer_expected);
}

static void mutated_encodings_never_reach_past_the_payload(void) {
    weivel_standard_wire_buffer whole = sample_bytes();
    uint8_t *mutated = malloc(whole.length);
    size_t iteration;
    int every_answer_expected = 1;
    for (iteration = 0; iteration < FUZZ_ITERATIONS; iteration++) {
        size_t flips = 1 + (size_t)(next_random() % 4);
        size_t length = whole.length - (size_t)(next_random() % 3 == 0 ? next_random() % whole.length : 0);
        memcpy(mutated, whole.bytes, whole.length);
        while (flips-- > 0) {
            mutated[next_random() % whole.length] = (uint8_t)next_random();
        }
        if (!answers_ok_or_malformed(decode_sample(length == 0 ? NULL : mutated, length, NULL, NULL))) {
            every_answer_expected = 0;
        }
    }
    CHECK(every_answer_expected);
    free(mutated);
    weivel_standard_wire_buffer_release(&whole);
}

static void a_frame_carries_its_header_and_length(void) {
    weivel_standard_wire_buffer buffer = empty_buffer();
    weivel_standard_wire_header header;
    weivel_standard_wire_header read;
    const uint8_t *payload = NULL;
    size_t payload_length = 0;
    static const uint8_t body[] = {9, 8, 7};
    memset(&header, 0, sizeof header);
    header.size = (uint32_t)sizeof header;
    header.kind = WEIVEL_STANDARD_WIRE_CALL;
    header.call = 0x0102030405060708ull;
    header.operation = 6;
    header.status = WEIVEL_STATUS_REFUSED;
    memset(&read, 0, sizeof read);
    read.size = (uint32_t)sizeof read;
    CHECK(weivel_standard_wire_frame_begin(&buffer, &header) == WEIVEL_STATUS_OK);
    CHECK(buffer.capacity >= buffer.length + sizeof body);
    memcpy(buffer.bytes + buffer.length, body, sizeof body);
    buffer.length += sizeof body;
    CHECK(weivel_standard_wire_frame_end(&buffer, 0, NULL) == WEIVEL_STATUS_OK);
    CHECK(buffer.length == WEIVEL_STANDARD_WIRE_HEADER_SIZE + 3 && buffer.bytes[0] == 23 && buffer.bytes[4] == 1 &&
          buffer.bytes[8] == 8 && buffer.bytes[15] == 1 && buffer.bytes[16] == 6 && buffer.bytes[20] == 3);
    CHECK(weivel_standard_wire_frame_parse(buffer.bytes, buffer.length, &read, &payload, &payload_length) ==
          WEIVEL_STATUS_OK);
    CHECK(read.kind == header.kind && read.call == header.call && read.operation == 6 &&
          read.status == WEIVEL_STATUS_REFUSED && payload_length == 3 && payload[0] == 9);
    CHECK(weivel_standard_wire_frame_parse(buffer.bytes, buffer.length - 1, &read, &payload, &payload_length) ==
          WEIVEL_STATUS_MALFORMED);
    CHECK(weivel_standard_wire_frame_parse(buffer.bytes, 10, &read, &payload, &payload_length) ==
          WEIVEL_STATUS_MALFORMED);
    buffer.bytes[4] = WEIVEL_STANDARD_WIRE_KIND_LAST;
    CHECK(weivel_standard_wire_frame_parse(buffer.bytes, buffer.length, &read, &payload, &payload_length) ==
          WEIVEL_STATUS_OK);
    CHECK(read.kind == WEIVEL_STANDARD_WIRE_WITHDRAWN);
    buffer.bytes[4] = WEIVEL_STANDARD_WIRE_KIND_LAST + 1;
    CHECK(weivel_standard_wire_frame_parse(buffer.bytes, buffer.length, &read, &payload, &payload_length) ==
          WEIVEL_STATUS_MALFORMED);
    header.kind = 0;
    CHECK(weivel_standard_wire_frame_begin(&buffer, &header) == WEIVEL_STATUS_MALFORMED);
    {
        weivel_standard_wire_limits limits;
        memset(&limits, 0, sizeof limits);
        limits.size = (uint32_t)sizeof limits;
        limits.frame_bytes = 20;
        CHECK(weivel_standard_wire_frame_end(&buffer, 0, &limits) == WEIVEL_STATUS_MALFORMED);
        CHECK(weivel_standard_wire_frame_end(&buffer, buffer.length, NULL) == WEIVEL_STATUS_MALFORMED);
    }
    {
        unsigned version = WEIVEL_STANDARD_WIRE_VERSION;
        CHECK(version == 4);
    }
    weivel_standard_wire_buffer_release(&buffer);
    weivel_standard_wire_buffer_release(&buffer);
}

int main(void) {
    probe_contract = contract_of(wire_probe_description());
    crosses_only_what_answers_a_status_or_releases_a_handle();
    every_member_kind_crosses_as_an_input();
    an_answered_struct_lands_in_the_consumers_struct_with_its_storage();
    an_answer_below_its_first_shape_is_refused();
    a_tree_and_a_text_answer_land_with_their_storage();
    texts_and_bytes_cross_as_inputs();
    texts_and_bytes_keep_null_apart_from_empty();
    texts_and_bytes_stage_as_the_staged_form_says();
    a_reflection_answer_stages_and_back();
    every_scalar_crosses_bit_for_bit();
    a_handle_crosses_as_the_id_each_side_maps();
    a_handle_and_an_array_of_structs_cross_as_inputs();
    the_refusal_crosses_and_a_consumer_without_one_drops_it();
    a_struct_pointing_at_its_own_kind_crosses_within_the_depth_limit();
    a_cycle_in_the_callers_memory_is_refused_rather_than_followed();
    what_the_encoding_cannot_hold_is_refused();
    a_caller_compiled_before_a_member_reads_it_as_its_default();
    every_kind_but_the_context_crosses();
    a_malformed_description_or_call_is_refused();
    bytes_cut_short_or_running_on_are_refused();
    a_lying_length_is_refused_before_anything_is_taken();
    huge_counts_are_refused_against_what_is_left();
    a_value_tree_value_h_refuses_does_not_arrive();
    every_limit_holds();
    a_record_holding_a_key_twice_is_refused_both_ways();
    the_encoder_refuses_a_text_no_reader_would_take();
    a_refused_input_decode_leaves_no_variable_pointing_anywhere();
    a_fingerprint_names_the_revision_and_ignores_the_layout();
    random_bytes_never_reach_past_the_payload();
    mutated_encodings_never_reach_past_the_payload();
    a_frame_carries_its_header_and_length();
    weivel_standard_wire_contract_release(probe_contract);
    return check_summary("wire_codec_test");
}
