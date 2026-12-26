/**
 * @file
 * When the engine stops the reading of a connection and when it lets it read on: a feed says PAUSE for as long as the
 * reading is paused, and what a side owes the other never pauses it, since two sides that each wait to be read would
 * wait for ever.
 */

#include "check.h"
#include "wire/engine_couple.h"
#include "wire_engine_internal.h"

#include <stdio.h>
#include <string.h>

#define FRAMES_HIGH 4u
#define FRAMES_BOUND 64u
#define RECORDS_HIGH 2u
#define OWED 10u
#define LISTED 6u
#define MIRRORS_OF_A_CONNECTION 1024u

static weivel_standard_wire_engine_bounds bounds_of_frames(void) {
    weivel_standard_wire_engine_bounds narrow;
    memset(&narrow, 0, sizeof narrow);
    narrow.size = (uint32_t)sizeof narrow;
    narrow.frames_high = FRAMES_HIGH;
    narrow.frames_bound = FRAMES_BOUND;
    return narrow;
}

static weivel_standard_wire_engine_outcome feed(side *own, const uint8_t *bytes, size_t length) {
    return own->api->feed(own->engine, own->connection, bytes, length, NULL, NULL, NULL);
}

static int is_paused(side *own) {
    return engine_reading_paused(own->engine, own->connection);
}

static uint32_t owed_of(side *own) {
    engine_connection *connection = engine_find_connection(ENGINE_OF(own->engine), own->connection);
    uint32_t owed = connection == NULL ? 0 : connection->owed_frames;
    engine_connection_release(connection);
    return owed;
}

/** The importer's host drains nothing, so its records pause it, though the bytes fed end inside a frame. */
static void check_a_feed_that_ends_inside_a_frame_says_the_pause(void) {
    weivel_standard_wire_engine_bounds narrow;
    couple *made;
    side *exporter;
    side *importer;
    size_t first;
    char name[16];
    uint32_t at;
    memset(&narrow, 0, sizeof narrow);
    narrow.size = (uint32_t)sizeof narrow;
    narrow.records_high = RECORDS_HIGH;
    made = couple_make(NULL, &narrow);
    exporter = &made->exporter;
    importer = &made->importer;
    couple_hold(exporter);
    for (at = 0; at < LISTED; at++) {
        snprintf(name, sizeof name, "listed-%u", (unsigned)at);
        couple_provide_again(made, name);
    }
    first = exporter->held_length - 1;
    CHECK(feed(importer, exporter->held, first) == WEIVEL_STANDARD_WIRE_ENGINE_PAUSE);
    CHECK(is_paused(importer));
    CHECK(feed(importer, exporter->held + first, 0) == WEIVEL_STANDARD_WIRE_ENGINE_PAUSE);
    couple_drain(importer);
    CHECK(!is_paused(importer));
    CHECK(feed(importer, exporter->held + first, 1) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    exporter->held_length = 0;
    couple_drain(importer);
    couple_free(made);
}

/** Both transports take nothing, the importer owes releases and the exporter waits to list: the importer reads on. */
static void check_what_a_side_owes_never_pauses_it(void) {
    weivel_standard_wire_engine_bounds narrow = bounds_of_frames();
    couple *made = couple_make(&narrow, &narrow);
    const probe *mirror = couple_stand_in(made);
    probe_cursor *cursors[OWED];
    char name[16];
    uint32_t at;
    for (at = 0; at < OWED; at++) {
        CHECK(mirror->open(mirror->context, "a walk", &cursors[at], NULL) == WEIVEL_STATUS_OK);
    }
    made->importer.room = 0;
    made->exporter.room = 0;
    for (at = 0; at < OWED; at++) {
        mirror->release_cursor(mirror->context, cursors[at]);
    }
    for (at = 0; at < LISTED; at++) {
        snprintf(name, sizeof name, "listed-%u", (unsigned)at);
        couple_provide_again(made, name);
    }
    CHECK(owed_of(&made->importer) == OWED);
    couple_unblock(&made->exporter);
    CHECK(!is_paused(&made->importer));
    CHECK(owed_of(&made->importer) == OWED);
    couple_unblock(&made->importer);
    CHECK(owed_of(&made->importer) == 0);
    CHECK(!is_paused(&made->exporter));
    couple_free(made);
}

/** A peer that reads nothing is owed one answer for each provider it ever listed, which the connection bounds. */
static void check_what_a_side_owes_is_bounded(void) {
    weivel_standard_wire_engine_bounds narrow = bounds_of_frames();
    couple *made = couple_make(NULL, &narrow);
    uint32_t most = 0;
    uint32_t at;
    char name[16];
    made->importer.refuses_mirrors = 1;
    made->importer.room = 0;
    for (at = 0; at < MIRRORS_OF_A_CONNECTION + LISTED; at++) {
        uint32_t owed;
        snprintf(name, sizeof name, "p%u", (unsigned)at);
        made->exporter.api->withdraw(made->exporter.engine, couple_provide_again(made, name));
        couple_drain(&made->importer);
        owed = owed_of(&made->importer);
        most = owed > most ? owed : most;
    }
    CHECK(most == MIRRORS_OF_A_CONNECTION - 1);
    couple_free(made);
}

int main(void) {
    check_a_feed_that_ends_inside_a_frame_says_the_pause();
    check_what_a_side_owes_never_pauses_it();
    check_what_a_side_owes_is_bounded();
    return check_summary("wire_pause_test");
}
