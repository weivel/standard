/**
 * @file
 * What a call is told whose answer never came or could not be used: OUTCOME_UNKNOWN once a byte of it had left or its
 * provider had run, REFUSED only while it cannot have been carried out.
 */

#include "check.h"
#include "wire/engine_couple.h"
#include "wire_bytes.h"

#include <string.h>

#define PART_OF_A_FRAME 10u
#define UNPUBLISHED_STATUS 77

static void end_importer(couple *made) {
    made->importer.api->end(made->importer.engine, made->importer.connection, WEIVEL_STANDARD_WIRE_ENGINE_WHY_HOST,
                            NULL);
}

/** The status of a binding's call whose transport took `room` bytes of it and never brought them across. */
static uint32_t status_after_an_end(size_t room) {
    couple *made = couple_make(NULL, NULL);
    uint64_t call = 0;
    uint32_t status;
    made->importer.room = room;
    made->importer.loses = 1;
    CHECK(couple_call_scalars(made, &call) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(couple_status_of(made, call) == COUPLE_NEVER_ANSWERED);
    end_importer(made);
    status = couple_status_of(made, call);
    CHECK(made->provider_calls == 0);
    couple_free(made);
    return status;
}

static void check_a_call_is_refused_only_while_no_byte_of_it_left(void) {
    CHECK(status_after_an_end(0) == WEIVEL_STATUS_REFUSED);
    CHECK(status_after_an_end(1) == WEIVEL_STATUS_OUTCOME_UNKNOWN);
    CHECK(status_after_an_end(PART_OF_A_FRAME) == WEIVEL_STATUS_OUTCOME_UNKNOWN);
    CHECK(status_after_an_end(SIZE_MAX) == WEIVEL_STATUS_OUTCOME_UNKNOWN);
}

static void check_only_the_call_a_writer_took_bytes_of_is_unknown(void) {
    couple *made = couple_make(NULL, NULL);
    side *importer = &made->importer;
    uint8_t bytes[PART_OF_A_FRAME];
    size_t length = 0;
    uint64_t begun = 0;
    uint64_t waiting = 0;
    importer->room = 0;
    CHECK(couple_call_scalars(made, &begun) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(couple_call_scalars(made, &waiting) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(importer->api->take(importer->engine, importer->connection, bytes, sizeof bytes, &length, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(length == sizeof bytes);
    end_importer(made);
    CHECK(couple_status_of(made, begun) == WEIVEL_STATUS_OUTCOME_UNKNOWN);
    CHECK(couple_status_of(made, waiting) == WEIVEL_STATUS_REFUSED);
    couple_free(made);
}

static void check_a_call_the_writer_drops_is_refused(void) {
    couple *made = couple_make(NULL, NULL);
    side *importer = &made->importer;
    size_t length = 0;
    size_t needed = 1;
    uint64_t call = 0;
    importer->room = 0;
    CHECK(couple_call_scalars(made, &call) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(importer->api->take(importer->engine, importer->connection, NULL, 0, &length, &needed) ==
          WEIVEL_STANDARD_WIRE_ENGINE_NONE);
    CHECK(length == 0 && needed == 0);
    end_importer(made);
    CHECK(couple_status_of(made, call) == WEIVEL_STATUS_REFUSED);
    couple_free(made);
}

static weivel_status call_scalars(couple *made) {
    const probe *mirror = couple_stand_in(made);
    uint32_t inverted;
    uint64_t doubled;
    int64_t negated;
    double half;
    size_t grown;
    return mirror->scalars(mirror->context, 7, 9, -3, 0.5, 4, &inverted, &doubled, &negated, &half, &grown);
}

static weivel_status call_find(couple *made, weivel_standard_service_refusal *refusal) {
    const probe *mirror = couple_stand_in(made);
    const char *keys[1] = {"key"};
    const uint8_t bytes[1] = {1};
    const char *found = NULL;
    memset(refusal, 0, sizeof *refusal);
    refusal->size = (uint32_t)sizeof *refusal;
    return mirror->find(mirror->context, "a key", keys, 1, bytes, sizeof bytes, &found, refusal);
}

static void check_a_c_caller_is_told_with_and_without_a_refusal(void) {
    couple *made = couple_make(NULL, NULL);
    weivel_standard_service_refusal refusal;
    made->importer.breaks = 1;
    CHECK(call_scalars(made) == WEIVEL_STATUS_OUTCOME_UNKNOWN);
    CHECK(call_scalars(made) == WEIVEL_STATUS_REFUSED);
    couple_free(made);
    made = couple_make(NULL, NULL);
    made->importer.breaks = 1;
    CHECK(call_find(made, &refusal) == WEIVEL_STATUS_OUTCOME_UNKNOWN);
    CHECK(refusal.detail == NULL && refusal.storage == NULL);
    CHECK(call_find(made, &refusal) == WEIVEL_STATUS_REFUSED);
    CHECK(refusal.detail != NULL);
    made->provider.release_refusal(made, &refusal);
    couple_free(made);
}

static weivel_status answer_an_unpublished_status(void *context, uint32_t flags, uint64_t big, int64_t delta,
                                                  double ratio, size_t amount, uint32_t *inverted, uint64_t *doubled,
                                                  int64_t *negated, double *half, size_t *grown) {
    (void)context;
    (void)big;
    (void)delta;
    (void)ratio;
    (void)amount;
    (void)inverted;
    (void)doubled;
    (void)negated;
    (void)half;
    (void)grown;
    return flags == 7 ? (weivel_status)UNPUBLISHED_STATUS : WEIVEL_STATUS_OUTCOME_UNKNOWN;
}

static void check_a_providers_own_status_crosses(void) {
    couple *made = couple_make(NULL, NULL);
    uint64_t call = 0;
    made->provider.scalars = answer_an_unpublished_status;
    CHECK(call_scalars(made) == WEIVEL_STATUS_OUTCOME_UNKNOWN);
    CHECK(couple_call_scalars(made, &call) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(couple_status_of(made, call) == WEIVEL_STATUS_OUTCOME_UNKNOWN);
    couple_free(made);
}

#define OPERATION_AT 16u

static void check_an_answer_naming_another_operation_is_unknown(void) {
    couple *made = couple_make(NULL, NULL);
    side *exporter = &made->exporter;
    uint64_t call = 0;
    couple_hold(exporter);
    CHECK(couple_call_scalars(made, &call) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(made->provider_calls == 1 && exporter->held_length >= WEIVEL_STANDARD_WIRE_HEADER_SIZE);
    CHECK(wire_get_u32(exporter->held + 4) == WEIVEL_STANDARD_WIRE_ANSWER);
    wire_put_u32(exporter->held + OPERATION_AT, wire_get_u32(exporter->held + OPERATION_AT) + 1);
    couple_pass_held(exporter);
    CHECK(couple_status_of(made, call) == WEIVEL_STATUS_OUTCOME_UNKNOWN);
    couple_free(made);
}

/* The connection lives on, and the call was carried out. */

static uint32_t cursors_released;

static weivel_status find_a_broken_text(void *context, const char *key, const char *const *keys, size_t key_count,
                                        const uint8_t *bytes, size_t length, const char **found,
                                        weivel_standard_service_refusal *refusal) {
    (void)key;
    (void)keys;
    (void)key_count;
    (void)bytes;
    (void)length;
    (void)refusal;
    ((couple *)context)->provider_calls++;
    *found = "\xff";
    return WEIVEL_STATUS_OK;
}

static void release_a_cursor(void *context, probe_cursor *cursor) {
    (void)context;
    (void)cursor;
    cursors_released++;
}

static void check_an_answer_that_cannot_be_sent_is_unknown(void) {
    couple *made = couple_make(NULL, NULL);
    weivel_standard_service_refusal refusal;
    made->provider.find = find_a_broken_text;
    CHECK(call_find(made, &refusal) == WEIVEL_STATUS_OUTCOME_UNKNOWN);
    CHECK(refusal.detail == NULL && made->provider_calls == 1);
    CHECK(call_scalars(made) == WEIVEL_STATUS_OK);
    couple_free(made);
}

static void check_an_answer_past_what_may_be_handed_across_is_unknown(void) {
    weivel_standard_wire_engine_bounds narrow;
    couple *made;
    const probe *mirror;
    probe_cursor *first = NULL;
    probe_cursor *second = NULL;
    memset(&narrow, 0, sizeof narrow);
    narrow.size = (uint32_t)sizeof narrow;
    narrow.entries = 1;
    made = couple_make(&narrow, NULL);
    made->provider.release_cursor = release_a_cursor;
    mirror = couple_stand_in(made);
    cursors_released = 0;
    CHECK(mirror->open(mirror->context, "one", &first, NULL) == WEIVEL_STATUS_OK);
    CHECK(mirror->open(mirror->context, "two", &second, NULL) == WEIVEL_STATUS_OUTCOME_UNKNOWN);
    CHECK(made->provider_calls == 2 && cursors_released == 1);
    mirror->release_cursor(mirror->context, first);
    CHECK(call_scalars(made) == WEIVEL_STATUS_OK);
    couple_free(made);
}

static void check_an_answer_past_what_a_mirror_keeps_is_unknown(void) {
    weivel_standard_wire_engine_bounds narrow;
    weivel_standard_service_refusal refusal;
    couple *made;
    memset(&narrow, 0, sizeof narrow);
    narrow.size = (uint32_t)sizeof narrow;
    narrow.kept_answers = 1;
    made = couple_make(NULL, &narrow);
    CHECK(call_find(made, &refusal) == WEIVEL_STATUS_OK);
    CHECK(call_find(made, &refusal) == WEIVEL_STATUS_OUTCOME_UNKNOWN);
    CHECK(refusal.detail == NULL && made->provider_calls == 2);
    CHECK(call_scalars(made) == WEIVEL_STATUS_OK);
    couple_free(made);
}

int main(void) {
    check_a_call_is_refused_only_while_no_byte_of_it_left();
    check_only_the_call_a_writer_took_bytes_of_is_unknown();
    check_a_call_the_writer_drops_is_refused();
    check_a_c_caller_is_told_with_and_without_a_refusal();
    check_a_providers_own_status_crosses();
    check_an_answer_naming_another_operation_is_unknown();
    check_an_answer_that_cannot_be_sent_is_unknown();
    check_an_answer_past_what_may_be_handed_across_is_unknown();
    check_an_answer_past_what_a_mirror_keeps_is_unknown();
    return check_summary("wire_outcome_test");
}
