/**
 * @file
 * What a side owes the other, its releases and its answers to withdrawals, ends no connection however much of it waits
 * for a transport that takes nothing for a while: each frame of it gives back one thing the connection holds.
 */

#include "check.h"
#include "wire/engine_couple.h"
#include "wire/kinds.h"
#include "wire_bytes.h"

#include <string.h>

#define OWED 10u
#define FEWER_THAN_OWED 8u
#define SUBSCRIBE_OPERATION 0u

static weivel_standard_wire_engine_bounds narrow_bounds(void) {
    weivel_standard_wire_engine_bounds narrow;
    memset(&narrow, 0, sizeof narrow);
    narrow.size = (uint32_t)sizeof narrow;
    narrow.feed_frames_high = FEWER_THAN_OWED / 2;
    narrow.feed_frames_bound = FEWER_THAN_OWED;
    narrow.frames_high = FEWER_THAN_OWED / 2;
    narrow.frames_bound = FEWER_THAN_OWED;
    return narrow;
}

static int is_alive(const side *own) {
    uint8_t byte;
    size_t length = 0;
    return own->api->take(own->engine, own->connection, &byte, 0, &length, NULL) != WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
}

static void check_answers_to_withdrawals_end_nothing(void) {
    weivel_standard_wire_engine_bounds narrow = narrow_bounds();
    couple *made = couple_make(NULL, &narrow);
    const char *names[OWED] = {"a", "b", "c", "d", "e", "f", "g", "h", "i", "j"};
    uint64_t providers[OWED];
    size_t at;
    made->importer.refuses_mirrors = 1;
    for (at = 0; at < OWED; at++) {
        providers[at] = couple_provide_again(made, names[at]);
        couple_drain(&made->importer);
    }
    made->importer.room = 0;
    couple_hold(&made->exporter);
    for (at = 0; at < OWED; at++) {
        CHECK(made->exporter.api->withdraw(made->exporter.engine, providers[at]) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    }
    couple_pass_held(&made->exporter);
    CHECK(is_alive(&made->importer));
    couple_unblock(&made->importer);
    couple_drain(&made->exporter);
    CHECK(made->exporter.idle_count == OWED);
    couple_free(made);
}

static uint32_t cursors_released;

static void count_release(void *context, probe_cursor *cursor) {
    (void)context;
    (void)cursor;
    cursors_released++;
}

static void check_releases_of_handles_end_nothing(void) {
    weivel_standard_wire_engine_bounds narrow = narrow_bounds();
    couple *made = couple_make(NULL, &narrow);
    const probe *mirror = couple_stand_in(made);
    probe_cursor *cursors[OWED];
    size_t at;
    cursors_released = 0;
    made->provider.release_cursor = count_release;
    for (at = 0; at < OWED; at++) {
        CHECK(mirror->open(mirror->context, "a walk", &cursors[at], NULL) == WEIVEL_STATUS_OK);
    }
    made->importer.room = 0;
    for (at = 0; at < OWED; at++) {
        mirror->release_cursor(mirror->context, cursors[at]);
    }
    couple_provide_again(made, "read while the releases wait");
    CHECK(is_alive(&made->importer));
    couple_unblock(&made->importer);
    CHECK(cursors_released == OWED);
    couple_free(made);
}

static weivel_status keep_the_listener(void *context, uint64_t topic, const listener *heard) {
    (void)context;
    (void)topic;
    return heard == NULL ? WEIVEL_STATUS_MALFORMED : WEIVEL_STATUS_OK;
}

static weivel_status visit_nothing(void *context, uint64_t values, const listener *visitor) {
    (void)context;
    (void)values;
    (void)visitor;
    return WEIVEL_STATUS_OK;
}

static uint64_t adopt_a_listener(side *own) {
    weivel_standard_wire_engine_adoption adoption;
    uint64_t reference = 0;
    uint64_t generation = 0;
    memset(&adoption, 0, sizeof adoption);
    adoption.size = (uint32_t)sizeof adoption;
    adoption.kind = WEIVEL_STANDARD_WIRE_ENGINE_ADOPT_DEFINITION;
    adoption.token = 1;
    adoption.description = wire_takes_definition_description()->definitions[0];
    CHECK(own->api->adopt(own->engine, &adoption, &reference, &generation) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    return reference;
}

static uint32_t subscribe(couple *made, uint64_t reference) {
    side *importer = &made->importer;
    uint8_t inputs[21];
    weivel_standard_wire_engine_area area;
    uint64_t call = 0;
    wire_put_u64(inputs, 1);
    wire_put_u64(inputs + 8, reference);
    wire_put_u32(inputs + 16, 2);
    inputs[20] = 3;
    memset(&area, 0, sizeof area);
    area.size = (uint32_t)sizeof area;
    area.in = inputs;
    area.in_capacity = sizeof inputs;
    CHECK(importer->api->call(importer->engine, &area, importer->mirror, SUBSCRIBE_OPERATION, 0, &call) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    return couple_status_of(made, call);
}

/** A provider that kept a definition of each call gives them all back at once when it is withdrawn. */
static void check_releases_of_definitions_end_nothing(void) {
    weivel_standard_wire_engine_bounds narrow = narrow_bounds();
    takes_definition takes = {(uint32_t)sizeof(takes_definition), NULL, keep_the_listener, visit_nothing};
    couple_served served;
    couple *made;
    uint64_t reference;
    size_t at;
    served.capability = "takes";
    served.description = wire_takes_definition_description();
    served.definition = &takes;
    made = couple_make_serving(&served, &narrow, NULL);
    reference = adopt_a_listener(&made->importer);
    for (at = 0; at < OWED; at++) {
        CHECK(subscribe(made, reference) == WEIVEL_STATUS_OK);
    }
    CHECK(made->exporter.api->withdraw(made->exporter.engine, made->provider_id) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    couple_drain(&made->importer);
    made->exporter.room = 0;
    CHECK(made->importer.api->forget(made->importer.engine, made->importer.mirror_group) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(is_alive(&made->exporter));
    couple_drain(&made->exporter);
    CHECK(made->exporter.idle_count == 1);
    couple_unblock(&made->exporter);
    CHECK(is_alive(&made->exporter));
    CHECK(made->importer.api->release(made->importer.engine, reference, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    couple_free(made);
}

int main(void) {
    check_answers_to_withdrawals_end_nothing();
    check_releases_of_handles_end_nothing();
    check_releases_of_definitions_end_nothing();
    return check_summary("wire_owed_test");
}
