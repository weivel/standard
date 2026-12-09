#include "allocation.h"
#include "check.h"
#include "weivel/event_bus.h"

static const char *const SAID[] = {"speaker.said"};

/** Reads the event's texts, so a sanitizer sees any that outlived what they pointed into. */
static weivel_status hear_nothing(void *context, const weivel_standard_event *event) {
    (void)context;
    CHECK(strlen(event->topic) > 0 && strlen(event->publisher) > 0);
    return WEIVEL_STATUS_OK;
}

/**
 * Makes a bus, two plugins and a subscription, publishes a record and delivers it, closes both and destroys the bus;
 * the first step memory refuses ends the run there, as a program would, with the bus destroyed.
 */
static weivel_status run_once(void) {
    weivel_standard_event_bus *bus = NULL;
    const weivel_standard_events *speaker = NULL;
    const weivel_standard_events *hearer = NULL;
    weivel_event_declarations speaks;
    weivel_event_declarations hears;
    weivel_standard_event_listener listener = WEIVEL_INIT(weivel_standard_event_listener);
    weivel_standard_event_subscription *subscription = NULL;
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    weivel_standard_entry entry;
    weivel_standard_value payload;
    weivel_status status;
    memset(&speaks, 0, sizeof speaks);
    memset(&hears, 0, sizeof hears);
    memset(&entry, 0, sizeof entry);
    memset(&payload, 0, sizeof payload);
    speaks.publishes.items = SAID;
    speaks.publishes.count = 1;
    hears.subscribes.items = SAID;
    hears.subscribes.count = 1;
    entry.key = "text";
    entry.key_length = 4;
    entry.value.kind = WEIVEL_STANDARD_VALUE_TEXT;
    entry.value.text = "hello";
    entry.value.length = 5;
    payload.kind = WEIVEL_STANDARD_VALUE_RECORD;
    payload.entries = &entry;
    payload.count = 1;
    listener.hear = hear_nothing;
    status = weivel_standard_event_bus_create(NULL, &bus);
    if (status == WEIVEL_STATUS_OK) {
        status = weivel_standard_event_bus_open(bus, "speaker", &speaks, &speaker);
    }
    if (status == WEIVEL_STATUS_OK) {
        status = weivel_standard_event_bus_open(bus, "hearer", &hears, &hearer);
    }
    if (status == WEIVEL_STATUS_OK) {
        status = hearer->subscribe(hearer->context, "speaker.said", &listener, &subscription, NULL);
    }
    if (status == WEIVEL_STATUS_OK) {
        status = speaker->publish(speaker->context, "speaker.said", &payload, NULL);
    }
    if (status == WEIVEL_STATUS_OK) {
        status = weivel_standard_event_bus_deliver(bus);
    }
    if (status == WEIVEL_STATUS_OK) {
        status = speaker->publish(speaker->context, "speaker.unsaid", &payload, &refusal);
        CHECK(status == WEIVEL_STATUS_REFUSED || status == WEIVEL_STATUS_OUT_OF_MEMORY);
        CHECK(status == WEIVEL_STATUS_REFUSED || refusal.storage == NULL);
        speaker->release_refusal(speaker->context, &refusal);
        status = status == WEIVEL_STATUS_REFUSED ? WEIVEL_STATUS_OK : status;
    }
    if (status == WEIVEL_STATUS_OK) {
        status = weivel_standard_event_bus_close(bus, hearer);
    }
    weivel_standard_event_bus_destroy(bus);
    return status;
}

/** Fails each allocation in turn until a run needs no more, and checks every failure leaves nothing behind. */
static void every_failed_allocation_leaves_nothing(void) {
    uint64_t nth;
    for (nth = 1; nth < 1000; nth++) {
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

static const weivel_standard_events *open_one(weivel_standard_event_bus *bus, const char *publisher,
                                             const weivel_event_declarations *declarations) {
    const weivel_standard_events *events = NULL;
    CHECK(weivel_standard_event_bus_open(bus, publisher, declarations, &events) == WEIVEL_STATUS_OK);
    return events;
}

static void subscribe_one(const weivel_standard_events *events) {
    weivel_standard_event_listener listener = WEIVEL_INIT(weivel_standard_event_listener);
    weivel_standard_event_subscription *subscription = NULL;
    listener.hear = hear_nothing;
    CHECK(events->subscribe(events->context, "speaker.said", &listener, &subscription, NULL) == WEIVEL_STATUS_OK);
}

/**
 * Plugins opened, used, closed and forgotten again and again leave the bus holding no more than before, and an event
 * a forgotten publisher left queued is still heard whole.
 */
static void churn_leaves_nothing_behind(void) {
    weivel_standard_event_bus *bus = NULL;
    weivel_event_declarations speaks;
    weivel_event_declarations hears;
    weivel_standard_value payload;
    int64_t baseline;
    int round;
    memset(&speaks, 0, sizeof speaks);
    memset(&hears, 0, sizeof hears);
    memset(&payload, 0, sizeof payload);
    speaks.publishes.items = SAID;
    speaks.publishes.count = 1;
    hears.subscribes.items = SAID;
    hears.subscribes.count = 1;
    payload.kind = WEIVEL_STANDARD_VALUE_NULL;
    CHECK(weivel_standard_event_bus_create(NULL, &bus) == WEIVEL_STATUS_OK);
    subscribe_one(open_one(bus, "steady", &hears));
    baseline = weivel_standard_memory_live_blocks();
    for (round = 0; round < 50; round++) {
        const weivel_standard_events *speaker = open_one(bus, "speaker", &speaks);
        const weivel_standard_events *hearer = open_one(bus, "hearer", &hears);
        subscribe_one(hearer);
        CHECK(speaker->publish(speaker->context, "speaker.said", &payload, NULL) == WEIVEL_STATUS_OK);
        CHECK(weivel_standard_event_bus_close(bus, speaker) == WEIVEL_STATUS_OK);
        CHECK(weivel_standard_event_bus_forget(bus, speaker) == WEIVEL_STATUS_OK);
        CHECK(weivel_standard_event_bus_deliver(bus) == WEIVEL_STATUS_OK);
        CHECK(weivel_standard_event_bus_forget(bus, hearer) == WEIVEL_STATUS_OK);
        CHECK(weivel_standard_memory_live_blocks() == baseline);
    }
    weivel_standard_event_bus_destroy(bus);
    CHECK(weivel_standard_memory_live_blocks() == 0);
}

/** Closing frees the declarations at once, before the plugin is forgotten. */
static void closing_frees_the_declarations(void) {
    weivel_standard_event_bus *bus = NULL;
    weivel_event_declarations hears;
    const weivel_standard_events *hearer;
    int64_t opened;
    memset(&hears, 0, sizeof hears);
    hears.subscribes.items = SAID;
    hears.subscribes.count = 1;
    CHECK(weivel_standard_event_bus_create(NULL, &bus) == WEIVEL_STATUS_OK);
    hearer = open_one(bus, "hearer", &hears);
    opened = weivel_standard_memory_live_blocks();
    CHECK(weivel_standard_event_bus_close(bus, hearer) == WEIVEL_STATUS_OK);
    CHECK(weivel_standard_memory_live_blocks() < opened);
    weivel_standard_event_bus_destroy(bus);
    CHECK(weivel_standard_memory_live_blocks() == 0);
}

int main(void) {
    CHECK(run_once() == WEIVEL_STATUS_OK);
    CHECK(weivel_standard_memory_live_blocks() == 0);
    every_failed_allocation_leaves_nothing();
    churn_leaves_nothing_behind();
    closing_frees_the_declarations();
    return check_summary("event_bus_memory_test");
}
