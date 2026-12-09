#include "check.h"
#include "weivel/event_bus.h"
#include "weivel/events.h"

#include "test_threads.h"

#include <stdlib.h>

#define MOST_HEARD 16
/** A chain one node deeper below its root than a tree may nest, when read from its first node. */
#define DEEPEST (WEIVEL_STANDARD_VALUE_DEPTH_LIMIT + 2)
#define REFUSAL_FIRST_SHAPE (offsetof(weivel_standard_service_refusal, storage) + sizeof(void *))

/** One event a listener heard, its texts copied, its payload read as the number every test publishes. */
typedef struct heard_event {
    char topic[32];
    char publisher[32];
    double number;
    uint64_t dropped;
} heard_event;

struct recorder;
/** What a listener does after recording an event, for the tests that act from inside `hear`. */
typedef void (*after_hearing)(struct recorder *recorder, const weivel_standard_event *event);

typedef struct recorder {
    heard_event heard[MOST_HEARD];
    size_t count;
    after_hearing after;
    const weivel_standard_events *events;
    weivel_standard_event_subscription *subscription;
    weivel_standard_event_bus *bus;
    weivel_status nested_status;
    guarded_flag entered;
    guarded_flag left;
} recorder;

static void copy_text(char *into, size_t capacity, const char *text) {
    size_t length = text == NULL ? 0 : strlen(text);
    if (length >= capacity) {
        length = capacity - 1;
    }
    if (length > 0) {
        memcpy(into, text, length);
    }
    into[length] = '\0';
}

static weivel_status record(void *context, const weivel_standard_event *event) {
    recorder *listening = context;
    CHECK(event->size == sizeof(weivel_standard_event));
    if (listening->count < MOST_HEARD) {
        heard_event *heard = &listening->heard[listening->count];
        copy_text(heard->topic, sizeof heard->topic, event->topic);
        copy_text(heard->publisher, sizeof heard->publisher, event->publisher);
        heard->number = event->payload.kind == WEIVEL_STANDARD_VALUE_NUMBER ? event->payload.number : -1;
        heard->dropped = event->dropped;
    }
    listening->count++;
    if (listening->after != NULL) {
        listening->after(listening, event);
    }
    return WEIVEL_STATUS_OK;
}

static void recorder_initialise(recorder *listening) {
    memset(listening, 0, sizeof *listening);
    flag_initialise(&listening->entered);
    flag_initialise(&listening->left);
}

static void recorder_destroy(recorder *listening) {
    flag_destroy(&listening->entered);
    flag_destroy(&listening->left);
}

static weivel_standard_event_listener listener_of(recorder *listening) {
    weivel_standard_event_listener listener = WEIVEL_INIT(weivel_standard_event_listener);
    listener.context = listening;
    listener.hear = record;
    return listener;
}

static weivel_standard_event_bus *bus_holding(uint32_t capacity) {
    weivel_standard_event_bus_options options = WEIVEL_INIT(weivel_standard_event_bus_options);
    weivel_standard_event_bus *bus = NULL;
    options.queue_capacity = capacity;
    CHECK(weivel_standard_event_bus_create(&options, &bus) == WEIVEL_STATUS_OK);
    return bus;
}

/** Opens a plugin's events from two NULL-terminated topic lists. */
static const weivel_standard_events *open_plugin(weivel_standard_event_bus *bus, const char *publisher,
                                                 const char *const *publishes, const char *const *subscribes) {
    weivel_event_declarations declarations;
    const weivel_standard_events *events = NULL;
    uint32_t count;
    for (count = 0; publishes[count] != NULL; count++) {
    }
    declarations.publishes.items = count == 0 ? NULL : publishes;
    declarations.publishes.count = count;
    for (count = 0; subscribes[count] != NULL; count++) {
    }
    declarations.subscribes.items = count == 0 ? NULL : subscribes;
    declarations.subscribes.count = count;
    CHECK(weivel_standard_event_bus_open(bus, publisher, &declarations, &events) == WEIVEL_STATUS_OK);
    return events;
}

static const char *const NONE[] = {NULL};
static const char *const SAID[] = {"speaker.said", NULL};

static weivel_standard_value number_value(double number) {
    weivel_standard_value value;
    memset(&value, 0, sizeof value);
    value.kind = WEIVEL_STANDARD_VALUE_NUMBER;
    value.number = number;
    return value;
}

static weivel_status publish_number(const weivel_standard_events *events, const char *topic, double number) {
    weivel_standard_value value = number_value(number);
    return events->publish(events->context, topic, &value, NULL);
}

static weivel_status publish_value(const weivel_standard_events *events, const weivel_standard_value *value) {
    return events->publish(events->context, "speaker.said", value, NULL);
}

static weivel_standard_event_subscription *subscribe(const weivel_standard_events *events, const char *topic,
                                                     recorder *listening) {
    weivel_standard_event_listener listener = listener_of(listening);
    weivel_standard_event_subscription *subscription = NULL;
    CHECK(events->subscribe(events->context, topic, &listener, &subscription, NULL) == WEIVEL_STATUS_OK);
    CHECK(subscription != NULL);
    listening->events = events;
    listening->subscription = subscription;
    return subscription;
}

static void check_heard(const recorder *listening, size_t at, double number, uint64_t dropped) {
    CHECK(at < listening->count && at < MOST_HEARD);
    if (at < listening->count && at < MOST_HEARD) {
        if (listening->heard[at].number != number || listening->heard[at].dropped != dropped) {
            fprintf(stderr, "event %u: expected %g dropped %u, heard %g dropped %u\n", (unsigned)at, number,
                    (unsigned)dropped, listening->heard[at].number, (unsigned)listening->heard[at].dropped);
            check_failures++;
        }
    }
}

static void check_refused(weivel_status status, weivel_standard_service_refusal *refusal,
                          const weivel_standard_events *events, const char *detail, const char *fix) {
    CHECK(status == WEIVEL_STATUS_REFUSED);
    check_text(refusal->detail, detail, "refusal detail");
    check_text(refusal->fix, fix, "refusal fix");
    events->release_refusal(events->context, refusal);
    CHECK(refusal->size == sizeof *refusal && refusal->detail == NULL && refusal->fix == NULL &&
          refusal->storage == NULL);
}

static void refuses_a_topic_the_plugin_does_not_declare(void) {
    weivel_standard_event_bus *bus = bus_holding(0);
    const char *const heard[] = {"other.said", NULL};
    const weivel_standard_events *events = open_plugin(bus, "speaker", SAID, heard);
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    weivel_standard_value value = number_value(1);
    recorder listening;
    weivel_standard_event_listener listener;
    weivel_standard_event_subscription *subscription = NULL;
    recorder_initialise(&listening);
    listener = listener_of(&listening);
    check_refused(events->publish(events->context, "other.said", &value, &refusal), &refusal, events,
                  "\"speaker\" publishes on \"other.said\", which its manifest does not list in events.publishes",
                  "add \"other.said\" to events.publishes in its manifest");
    check_refused(events->subscribe(events->context, "speaker.said", &listener, &subscription, &refusal), &refusal,
                  events,
                  "\"speaker\" subscribes to \"speaker.said\", which its manifest does not list in events.subscribes",
                  "add \"speaker.said\" to events.subscribes in its manifest");
    CHECK(subscription == NULL);
    CHECK(events->publish(events->context, "other.said", &value, NULL) == WEIVEL_STATUS_REFUSED);
    weivel_standard_event_bus_destroy(bus);
    recorder_destroy(&listening);
}

static void fills_the_publisher_and_delivers_only_when_asked(void) {
    weivel_standard_event_bus *bus = bus_holding(0);
    const weivel_standard_events *speaker = open_plugin(bus, "git:speaker", SAID, NONE);
    const weivel_standard_events *hearer = open_plugin(bus, "git:hearer", NONE, SAID);
    recorder listening;
    recorder_initialise(&listening);
    subscribe(hearer, "speaker.said", &listening);
    CHECK(publish_number(speaker, "speaker.said", 7) == WEIVEL_STATUS_OK);
    CHECK(listening.count == 0);
    CHECK(weivel_standard_event_bus_deliver(bus) == WEIVEL_STATUS_OK);
    CHECK(listening.count == 1);
    check_text(listening.heard[0].publisher, "git:speaker", "publisher");
    check_text(listening.heard[0].topic, "speaker.said", "topic");
    check_heard(&listening, 0, 7, 0);
    CHECK(weivel_standard_event_bus_deliver(bus) == WEIVEL_STATUS_OK);
    CHECK(listening.count == 1);
    hearer->release_subscription(hearer->context, listening.subscription);
    weivel_standard_event_bus_destroy(bus);
    recorder_destroy(&listening);
}

static void hears_one_publishers_events_in_order(void) {
    weivel_standard_event_bus *bus = bus_holding(0);
    const weivel_standard_events *speaker = open_plugin(bus, "speaker", SAID, SAID);
    recorder listening;
    int at;
    recorder_initialise(&listening);
    subscribe(speaker, "speaker.said", &listening);
    for (at = 1; at <= 5; at++) {
        CHECK(publish_number(speaker, "speaker.said", at) == WEIVEL_STATUS_OK);
    }
    CHECK(weivel_standard_event_bus_deliver(bus) == WEIVEL_STATUS_OK);
    CHECK(listening.count == 5);
    for (at = 0; at < 5; at++) {
        check_heard(&listening, (size_t)at, at + 1, 0);
    }
    weivel_standard_event_bus_destroy(bus);
    recorder_destroy(&listening);
}

static void drops_the_oldest_of_a_full_queue_and_counts_it_once(void) {
    weivel_standard_event_bus *bus = bus_holding(2);
    const weivel_standard_events *speaker = open_plugin(bus, "speaker", SAID, SAID);
    recorder listening;
    int at;
    recorder_initialise(&listening);
    subscribe(speaker, "speaker.said", &listening);
    for (at = 1; at <= 3; at++) {
        publish_number(speaker, "speaker.said", at);
    }
    weivel_standard_event_bus_deliver(bus);
    CHECK(listening.count == 2);
    check_heard(&listening, 0, 2, 1);
    check_heard(&listening, 1, 3, 0);
    for (at = 4; at <= 8; at++) {
        publish_number(speaker, "speaker.said", at);
    }
    weivel_standard_event_bus_deliver(bus);
    CHECK(listening.count == 4);
    check_heard(&listening, 2, 7, 3);
    check_heard(&listening, 3, 8, 0);
    weivel_standard_event_bus_destroy(bus);
    recorder_destroy(&listening);
}

static void wake(void *context) {
    (*(int *)context)++;
}

static void wakes_the_program_when_a_queue_stops_being_empty(void) {
    weivel_standard_event_bus_options options = WEIVEL_INIT(weivel_standard_event_bus_options);
    weivel_standard_event_bus *bus = NULL;
    const weivel_standard_events *speaker;
    recorder listening;
    int woken = 0;
    options.wake = wake;
    options.wake_context = &woken;
    CHECK(weivel_standard_event_bus_create(&options, &bus) == WEIVEL_STATUS_OK);
    speaker = open_plugin(bus, "speaker", SAID, SAID);
    recorder_initialise(&listening);
    publish_number(speaker, "speaker.said", 1);
    CHECK(woken == 0);
    subscribe(speaker, "speaker.said", &listening);
    publish_number(speaker, "speaker.said", 1);
    publish_number(speaker, "speaker.said", 2);
    CHECK(woken == 1);
    weivel_standard_event_bus_deliver(bus);
    publish_number(speaker, "speaker.said", 3);
    CHECK(woken == 2);
    weivel_standard_event_bus_destroy(bus);
    recorder_destroy(&listening);
}

static void publish_three_on_hearing_one(recorder *listening, const weivel_standard_event *event) {
    if (event->payload.number == 1) {
        CHECK(publish_number(listening->events, "speaker.said", 3) == WEIVEL_STATUS_OK);
    }
}

/** An event a listener queues behind events still waiting finds no empty queue to wake on, so delivery wakes for it. */
static void a_delivery_leaving_events_queued_wakes_the_program_again(void) {
    weivel_standard_event_bus_options options = WEIVEL_INIT(weivel_standard_event_bus_options);
    weivel_standard_event_bus *bus = NULL;
    const weivel_standard_events *speaker;
    recorder listening;
    int woken = 0;
    options.wake = wake;
    options.wake_context = &woken;
    CHECK(weivel_standard_event_bus_create(&options, &bus) == WEIVEL_STATUS_OK);
    speaker = open_plugin(bus, "speaker", SAID, SAID);
    recorder_initialise(&listening);
    subscribe(speaker, "speaker.said", &listening);
    listening.after = publish_three_on_hearing_one;
    publish_number(speaker, "speaker.said", 1);
    publish_number(speaker, "speaker.said", 2);
    CHECK(woken == 1);
    weivel_standard_event_bus_deliver(bus);
    CHECK(listening.count == 2);
    CHECK(woken == 2);
    weivel_standard_event_bus_deliver(bus);
    CHECK(listening.count == 3);
    check_heard(&listening, 2, 3, 0);
    CHECK(woken == 2);
    weivel_standard_event_bus_destroy(bus);
    recorder_destroy(&listening);
}

static void a_release_through_another_plugin_is_ignored(void) {
    weivel_standard_event_bus *bus = bus_holding(0);
    const weivel_standard_events *speaker = open_plugin(bus, "speaker", SAID, NONE);
    const weivel_standard_events *hearer = open_plugin(bus, "hearer", NONE, SAID);
    const weivel_standard_events *stranger = open_plugin(bus, "stranger", NONE, SAID);
    recorder listening;
    recorder_initialise(&listening);
    subscribe(hearer, "speaker.said", &listening);
    stranger->release_subscription(stranger->context, listening.subscription);
    publish_number(speaker, "speaker.said", 1);
    weivel_standard_event_bus_deliver(bus);
    CHECK(listening.count == 1);
    weivel_standard_event_bus_destroy(bus);
    recorder_destroy(&listening);
}

typedef struct two_buses {
    weivel_standard_event_bus *other;
    const weivel_standard_events *other_speaker;
    weivel_status status;
} two_buses;

static weivel_status deliver_the_other_bus(void *context, const weivel_standard_event *event) {
    two_buses *buses = context;
    (void)event;
    buses->status = weivel_standard_event_bus_deliver(buses->other);
    return WEIVEL_STATUS_OK;
}

/** The guard against delivering from inside a listener is the bus's own: a listener of one may deliver another. */
static void a_listener_of_one_bus_may_deliver_another(void) {
    weivel_standard_event_bus *bus = bus_holding(0);
    two_buses buses;
    const weivel_standard_events *speaker = open_plugin(bus, "speaker", SAID, SAID);
    weivel_standard_event_listener listener = WEIVEL_INIT(weivel_standard_event_listener);
    weivel_standard_event_subscription *subscription = NULL;
    recorder listening;
    recorder_initialise(&listening);
    buses.other = bus_holding(0);
    buses.other_speaker = open_plugin(buses.other, "other", SAID, SAID);
    buses.status = WEIVEL_STATUS_MALFORMED;
    subscribe(buses.other_speaker, "speaker.said", &listening);
    listener.context = &buses;
    listener.hear = deliver_the_other_bus;
    CHECK(speaker->subscribe(speaker->context, "speaker.said", &listener, &subscription, NULL) == WEIVEL_STATUS_OK);
    publish_number(buses.other_speaker, "speaker.said", 4);
    publish_number(speaker, "speaker.said", 1);
    weivel_standard_event_bus_deliver(bus);
    CHECK(buses.status == WEIVEL_STATUS_OK);
    CHECK(listening.count == 1);
    weivel_standard_event_bus_destroy(buses.other);
    weivel_standard_event_bus_destroy(bus);
    recorder_destroy(&listening);
}

/** A list of `count` lists, each holding the same two-item array one level down: a shared subtree value.h forbids. */
static weivel_standard_value *shared_levels(size_t levels) {
    weivel_standard_value *arrays = calloc(levels + 1, 2 * sizeof *arrays);
    size_t level;
    arrays[0] = number_value(1);
    arrays[1] = number_value(2);
    for (level = 1; level <= levels; level++) {
        size_t at;
        for (at = 0; at < 2; at++) {
            weivel_standard_value *node = &arrays[2 * level + at];
            node->kind = WEIVEL_STANDARD_VALUE_LIST;
            node->items = &arrays[2 * (level - 1)];
            node->count = 2;
        }
    }
    return arrays;
}

static void refuses_a_payload_past_its_budget(void) {
    weivel_standard_event_bus *bus = bus_holding(0);
    const weivel_standard_events *speaker = open_plugin(bus, "speaker", SAID, NONE);
    weivel_standard_value *arrays = shared_levels(22);
    weivel_standard_value *many = calloc(WEIVEL_STANDARD_EVENT_PAYLOAD_NODE_LIMIT, sizeof *many);
    weivel_standard_value list;
    weivel_standard_value text;
    char *long_text = malloc(WEIVEL_STANDARD_EVENT_PAYLOAD_BYTE_LIMIT + 1);
    size_t at;
    CHECK(publish_value(speaker, &arrays[2 * 22]) == WEIVEL_STATUS_MALFORMED);
    for (at = 0; at < WEIVEL_STANDARD_EVENT_PAYLOAD_NODE_LIMIT; at++) {
        many[at] = number_value((double)at);
    }
    memset(&list, 0, sizeof list);
    list.kind = WEIVEL_STANDARD_VALUE_LIST;
    list.items = many;
    list.count = WEIVEL_STANDARD_EVENT_PAYLOAD_NODE_LIMIT - 1;
    CHECK(publish_value(speaker, &list) == WEIVEL_STATUS_OK);
    list.count = WEIVEL_STANDARD_EVENT_PAYLOAD_NODE_LIMIT;
    CHECK(publish_value(speaker, &list) == WEIVEL_STATUS_MALFORMED);
    memset(long_text, 'a', WEIVEL_STANDARD_EVENT_PAYLOAD_BYTE_LIMIT);
    long_text[WEIVEL_STANDARD_EVENT_PAYLOAD_BYTE_LIMIT] = '\0';
    memset(&text, 0, sizeof text);
    text.kind = WEIVEL_STANDARD_VALUE_TEXT;
    text.text = long_text;
    text.length = WEIVEL_STANDARD_EVENT_PAYLOAD_BYTE_LIMIT;
    CHECK(publish_value(speaker, &text) == WEIVEL_STATUS_MALFORMED);
    text.length = 1024;
    CHECK(publish_value(speaker, &text) == WEIVEL_STATUS_OK);
    free(long_text);
    free(many);
    free(arrays);
    weivel_standard_event_bus_destroy(bus);
}

static weivel_status open_declaring(weivel_standard_event_bus *bus, const char *publishes, const char *subscribes) {
    const char *published[1];
    const char *subscribed[1];
    weivel_event_declarations declarations;
    const weivel_standard_events *events = NULL;
    published[0] = publishes;
    subscribed[0] = subscribes;
    declarations.publishes.items = published;
    declarations.publishes.count = publishes == NULL ? 0 : 1;
    declarations.subscribes.items = subscribed;
    declarations.subscribes.count = subscribes == NULL ? 0 : 1;
    return weivel_standard_event_bus_open(bus, "plugin", &declarations, &events);
}

/** The bus holds the manifest's topic rules itself, so a program that skipped validation opens no reserved topic. */
static void refuses_to_open_a_topic_the_manifest_could_not_declare(void) {
    weivel_standard_event_bus *bus = bus_holding(0);
    CHECK(open_declaring(bus, "weivel", NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(open_declaring(bus, "weivel.started", NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(open_declaring(bus, NULL, "weivel.plugin.stopped") == WEIVEL_STATUS_MALFORMED);
    CHECK(open_declaring(bus, "Forebay.Notice", NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(open_declaring(bus, NULL, "forebay notice") == WEIVEL_STATUS_MALFORMED);
    CHECK(open_declaring(bus, NULL, "") == WEIVEL_STATUS_MALFORMED);
    CHECK(open_declaring(bus, "weivel-x.started", "weivels") == WEIVEL_STATUS_OK);
    weivel_standard_event_bus_destroy(bus);
}

static void bounds_the_queue_capacity(void) {
    weivel_standard_event_bus_options options = WEIVEL_INIT(weivel_standard_event_bus_options);
    weivel_standard_event_bus *bus = NULL;
    options.queue_capacity = WEIVEL_STANDARD_EVENT_QUEUE_CAPACITY_LIMIT + 1;
    CHECK(weivel_standard_event_bus_create(&options, &bus) == WEIVEL_STATUS_MALFORMED);
    CHECK(bus == NULL);
    options.queue_capacity = WEIVEL_STANDARD_EVENT_QUEUE_CAPACITY_LIMIT;
    CHECK(weivel_standard_event_bus_create(&options, &bus) == WEIVEL_STATUS_OK);
    weivel_standard_event_bus_destroy(bus);
}

static void forget_from_inside(recorder *listening, const weivel_standard_event *event) {
    (void)event;
    listening->nested_status = weivel_standard_event_bus_forget(listening->bus, listening->events);
}

/** Forgetting closes what is open, frees what is left, and is refused for a definition the bus no longer knows. */
static void forgets_a_plugins_events(void) {
    weivel_standard_event_bus *bus = bus_holding(0);
    const weivel_standard_events *speaker = open_plugin(bus, "speaker", SAID, NONE);
    const weivel_standard_events *hearer = open_plugin(bus, "hearer", NONE, SAID);
    recorder listening;
    recorder_initialise(&listening);
    subscribe(hearer, "speaker.said", &listening);
    listening.bus = bus;
    listening.after = forget_from_inside;
    publish_number(speaker, "speaker.said", 1);
    weivel_standard_event_bus_deliver(bus);
    CHECK(listening.nested_status == WEIVEL_STATUS_MALFORMED);
    CHECK(weivel_standard_event_bus_forget(bus, hearer) == WEIVEL_STATUS_OK);
    CHECK(weivel_standard_event_bus_forget(bus, hearer) == WEIVEL_STATUS_MALFORMED);
    CHECK(weivel_standard_event_bus_close(bus, hearer) == WEIVEL_STATUS_MALFORMED);
    CHECK(publish_number(speaker, "speaker.said", 2) == WEIVEL_STATUS_OK);
    weivel_standard_event_bus_deliver(bus);
    CHECK(listening.count == 1);
    CHECK(weivel_standard_event_bus_close(bus, speaker) == WEIVEL_STATUS_OK);
    CHECK(weivel_standard_event_bus_forget(bus, speaker) == WEIVEL_STATUS_OK);
    CHECK(weivel_standard_event_bus_forget(NULL, speaker) == WEIVEL_STATUS_MALFORMED);
    CHECK(weivel_standard_event_bus_forget(bus, NULL) == WEIVEL_STATUS_MALFORMED);
    weivel_standard_event_bus_destroy(bus);
    recorder_destroy(&listening);
}

static void a_released_subscription_hears_nothing_more(void) {
    weivel_standard_event_bus *bus = bus_holding(0);
    const weivel_standard_events *speaker = open_plugin(bus, "speaker", SAID, SAID);
    recorder first;
    recorder second;
    recorder_initialise(&first);
    recorder_initialise(&second);
    subscribe(speaker, "speaker.said", &first);
    subscribe(speaker, "speaker.said", &second);
    publish_number(speaker, "speaker.said", 1);
    speaker->release_subscription(speaker->context, first.subscription);
    speaker->release_subscription(speaker->context, NULL);
    weivel_standard_event_bus_deliver(bus);
    CHECK(first.count == 0);
    CHECK(second.count == 1);
    publish_number(speaker, "speaker.said", 2);
    weivel_standard_event_bus_deliver(bus);
    CHECK(first.count == 0);
    CHECK(second.count == 2);
    weivel_standard_event_bus_destroy(bus);
    recorder_destroy(&first);
    recorder_destroy(&second);
}

static void release_its_own_subscription(recorder *listening, const weivel_standard_event *event) {
    (void)event;
    listening->events->release_subscription(listening->events->context, listening->subscription);
}

static void a_listener_releasing_itself_hears_nothing_after_hear_returns(void) {
    weivel_standard_event_bus *bus = bus_holding(0);
    const weivel_standard_events *speaker = open_plugin(bus, "speaker", SAID, SAID);
    recorder listening;
    recorder_initialise(&listening);
    subscribe(speaker, "speaker.said", &listening);
    listening.after = release_its_own_subscription;
    publish_number(speaker, "speaker.said", 1);
    publish_number(speaker, "speaker.said", 2);
    weivel_standard_event_bus_deliver(bus);
    CHECK(listening.count == 1);
    publish_number(speaker, "speaker.said", 3);
    weivel_standard_event_bus_deliver(bus);
    CHECK(listening.count == 1);
    weivel_standard_event_bus_destroy(bus);
    recorder_destroy(&listening);
}

static void linger_in_hear(recorder *listening, const weivel_standard_event *event) {
    (void)event;
    flag_set(&listening->entered);
    sleep_milliseconds(200);
    flag_set(&listening->left);
}

static void deliver_on_this_thread(void *bus) {
    CHECK(weivel_standard_event_bus_deliver(bus) == WEIVEL_STATUS_OK);
}

static void a_release_from_another_thread_waits_for_hear_to_return(void) {
    weivel_standard_event_bus *bus = bus_holding(0);
    const weivel_standard_events *speaker = open_plugin(bus, "speaker", SAID, SAID);
    recorder listening;
    started_thread deliverer;
    recorder_initialise(&listening);
    subscribe(speaker, "speaker.said", &listening);
    listening.after = linger_in_hear;
    publish_number(speaker, "speaker.said", 1);
    publish_number(speaker, "speaker.said", 2);
    CHECK(thread_start(&deliverer, deliver_on_this_thread, bus));
    CHECK(wait_for(&listening.entered));
    if (flag_read(&listening.entered)) {
        speaker->release_subscription(speaker->context, listening.subscription);
        CHECK(flag_read(&listening.left) == 1);
    }
    thread_join(&deliverer);
    CHECK(listening.count == 1);
    weivel_standard_event_bus_destroy(bus);
    recorder_destroy(&listening);
}

static void closing_ends_subscriptions_and_refuses_what_follows(void) {
    weivel_standard_event_bus *bus = bus_holding(0);
    const weivel_standard_events *speaker = open_plugin(bus, "speaker", SAID, NONE);
    const weivel_standard_events *hearer = open_plugin(bus, "hearer", NONE, SAID);
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    weivel_standard_value value = number_value(2);
    recorder listening;
    recorder later;
    weivel_standard_event_listener listener;
    weivel_standard_event_subscription *subscription = NULL;
    recorder_initialise(&listening);
    recorder_initialise(&later);
    subscribe(hearer, "speaker.said", &listening);
    publish_number(speaker, "speaker.said", 1);
    CHECK(weivel_standard_event_bus_close(bus, hearer) == WEIVEL_STATUS_OK);
    CHECK(weivel_standard_event_bus_close(bus, hearer) == WEIVEL_STATUS_OK);
    weivel_standard_event_bus_deliver(bus);
    CHECK(listening.count == 0);
    listener = listener_of(&later);
    check_refused(hearer->subscribe(hearer->context, "speaker.said", &listener, &subscription, &refusal), &refusal,
                  hearer, "the events of \"hearer\" were closed with its scope",
                  "subscribe only while the plugin is active");
    CHECK(subscription == NULL);
    hearer->release_subscription(hearer->context, listening.subscription);
    CHECK(weivel_standard_event_bus_close(bus, speaker) == WEIVEL_STATUS_OK);
    check_refused(speaker->publish(speaker->context, "speaker.said", &value, &refusal), &refusal, speaker,
                  "the events of \"speaker\" were closed with its scope", "publish only while the plugin is active");
    weivel_standard_event_bus_destroy(bus);
    recorder_destroy(&listening);
    recorder_destroy(&later);
}

static void publish_again(recorder *listening, const weivel_standard_event *event) {
    if (listening->count < 3) {
        CHECK(publish_number(listening->events, "speaker.said", event->payload.number + 1) == WEIVEL_STATUS_OK);
    }
}

static void what_a_listener_publishes_is_heard_on_the_next_delivery(void) {
    weivel_standard_event_bus *bus = bus_holding(0);
    const weivel_standard_events *speaker = open_plugin(bus, "speaker", SAID, SAID);
    recorder listening;
    recorder_initialise(&listening);
    subscribe(speaker, "speaker.said", &listening);
    listening.after = publish_again;
    publish_number(speaker, "speaker.said", 1);
    weivel_standard_event_bus_deliver(bus);
    CHECK(listening.count == 1);
    weivel_standard_event_bus_deliver(bus);
    CHECK(listening.count == 2);
    check_heard(&listening, 1, 2, 0);
    weivel_standard_event_bus_destroy(bus);
    recorder_destroy(&listening);
}

typedef struct published_tree {
    weivel_standard_value items[2];
    weivel_standard_entry entries[2];
    char *texts[3];
} published_tree;

static char *heap_text(const char *text) {
    size_t length = strlen(text) + 1;
    char *copy = malloc(length);
    memcpy(copy, text, length);
    return copy;
}

/** A record {"kind": "notice", "items": [1, true]}, every node and text on the heap or in `tree`. */
static weivel_standard_value build_tree(published_tree *tree) {
    weivel_standard_value root;
    memset(tree, 0, sizeof *tree);
    memset(&root, 0, sizeof root);
    tree->texts[0] = heap_text("kind");
    tree->texts[1] = heap_text("notice");
    tree->texts[2] = heap_text("items");
    tree->items[0] = number_value(1);
    tree->items[1].kind = WEIVEL_STANDARD_VALUE_BOOLEAN;
    tree->items[1].boolean = 1;
    tree->entries[0].key = tree->texts[0];
    tree->entries[0].key_length = 4;
    tree->entries[0].value.kind = WEIVEL_STANDARD_VALUE_TEXT;
    tree->entries[0].value.text = tree->texts[1];
    tree->entries[0].value.length = 6;
    tree->entries[1].key = tree->texts[2];
    tree->entries[1].key_length = 5;
    tree->entries[1].value.kind = WEIVEL_STANDARD_VALUE_LIST;
    tree->entries[1].value.items = tree->items;
    tree->entries[1].value.count = 2;
    root.kind = WEIVEL_STANDARD_VALUE_RECORD;
    root.entries = tree->entries;
    root.count = 2;
    return root;
}

static void wreck_tree(published_tree *tree) {
    size_t at;
    for (at = 0; at < 3; at++) {
        memset(tree->texts[at], 'x', strlen(tree->texts[at]));
        free(tree->texts[at]);
    }
    memset(tree, 0xee, sizeof *tree);
}

typedef struct tree_recorder {
    int heard;
    int matches;
} tree_recorder;

static int holds_text(const weivel_standard_value *value, const char *text) {
    return value->kind == WEIVEL_STANDARD_VALUE_TEXT && value->length == strlen(text) &&
           strcmp(value->text, text) == 0;
}

static weivel_status record_tree(void *context, const weivel_standard_event *event) {
    tree_recorder *recording = context;
    const weivel_standard_value *root = &event->payload;
    recording->heard++;
    recording->matches = root->kind == WEIVEL_STANDARD_VALUE_RECORD && root->count == 2 &&
                         strcmp(root->entries[0].key, "kind") == 0 && root->entries[0].key_length == 4 &&
                         holds_text(&root->entries[0].value, "notice") && strcmp(root->entries[1].key, "items") == 0 &&
                         root->entries[1].value.kind == WEIVEL_STANDARD_VALUE_LIST &&
                         root->entries[1].value.count == 2 && root->entries[1].value.items[0].number == 1 &&
                         root->entries[1].value.items[1].kind == WEIVEL_STANDARD_VALUE_BOOLEAN &&
                         root->entries[1].value.items[1].boolean == 1;
    return WEIVEL_STATUS_OK;
}

static void a_payload_outlives_the_publishers_tree(void) {
    weivel_standard_event_bus *bus = bus_holding(0);
    const weivel_standard_events *speaker = open_plugin(bus, "speaker", SAID, SAID);
    weivel_standard_event_listener listener = WEIVEL_INIT(weivel_standard_event_listener);
    weivel_standard_event_subscription *first = NULL;
    weivel_standard_event_subscription *second = NULL;
    tree_recorder recording = {0, 0};
    published_tree tree;
    weivel_standard_value root = build_tree(&tree);
    listener.context = &recording;
    listener.hear = record_tree;
    CHECK(speaker->subscribe(speaker->context, "speaker.said", &listener, &first, NULL) == WEIVEL_STATUS_OK);
    CHECK(speaker->subscribe(speaker->context, "speaker.said", &listener, &second, NULL) == WEIVEL_STATUS_OK);
    CHECK(speaker->publish(speaker->context, "speaker.said", &root, NULL) == WEIVEL_STATUS_OK);
    wreck_tree(&tree);
    memset(&root, 0xee, sizeof root);
    weivel_standard_event_bus_deliver(bus);
    CHECK(recording.heard == 2);
    CHECK(recording.matches == 1);
    speaker->release_subscription(speaker->context, first);
    weivel_standard_event_bus_destroy(bus);
}

static void deliver_from_inside(recorder *listening, const weivel_standard_event *event) {
    (void)event;
    listening->nested_status = weivel_standard_event_bus_deliver(listening->bus);
}

static void refuses_a_malformed_call(void) {
    weivel_standard_event_bus *bus = bus_holding(0);
    weivel_standard_event_bus *other = bus_holding(0);
    const weivel_standard_events *speaker = open_plugin(bus, "speaker", SAID, SAID);
    const weivel_standard_events *stranger = open_plugin(other, "stranger", NONE, NONE);
    weivel_standard_event_bus_options small = WEIVEL_INIT(weivel_standard_event_bus_options);
    weivel_event_declarations declarations;
    weivel_standard_value list;
    weivel_standard_value items[1];
    weivel_standard_value deep[DEEPEST];
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    weivel_standard_event_listener listener;
    weivel_standard_event_subscription *subscription = NULL;
    const weivel_standard_events *events = NULL;
    weivel_standard_event_bus *made = NULL;
    recorder listening;
    size_t at;
    recorder_initialise(&listening);
    memset(&declarations, 0, sizeof declarations);
    memset(&list, 0, sizeof list);
    memset(items, 0, sizeof items);
    list.kind = WEIVEL_STANDARD_VALUE_LIST;
    list.items = items;
    list.count = 1;
    CHECK(publish_value(speaker, &list) == WEIVEL_STATUS_MALFORMED);
    items[0] = number_value(1);
    items[0].number = strtod("inf", NULL);
    CHECK(publish_value(speaker, &list) == WEIVEL_STATUS_MALFORMED);
    items[0].kind = WEIVEL_STANDARD_VALUE_TEXT;
    items[0].number = 0;
    CHECK(publish_value(speaker, &list) == WEIVEL_STATUS_MALFORMED);
    list.items = NULL;
    CHECK(publish_value(speaker, &list) == WEIVEL_STATUS_MALFORMED);
    memset(deep, 0, sizeof deep);
    for (at = 0; at < DEEPEST; at++) {
        deep[at].kind = WEIVEL_STANDARD_VALUE_LIST;
        deep[at].items = at + 1 < DEEPEST ? &deep[at + 1] : NULL;
        deep[at].count = at + 1 < DEEPEST ? 1 : 0;
    }
    CHECK(publish_value(speaker, &deep[0]) == WEIVEL_STATUS_MALFORMED);
    CHECK(publish_value(speaker, &deep[1]) == WEIVEL_STATUS_OK);
    CHECK(publish_value(speaker, NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(speaker->publish(speaker->context, NULL, &items[0], NULL) == WEIVEL_STATUS_MALFORMED);
    refusal.size = (uint32_t)REFUSAL_FIRST_SHAPE - 1;
    CHECK(publish_number(speaker, "other.said", 1) == WEIVEL_STATUS_REFUSED);
    CHECK(speaker->publish(speaker->context, "other.said", &items[0], &refusal) == WEIVEL_STATUS_MALFORMED);

    listener = listener_of(&listening);
    listener.size = (uint32_t)offsetof(weivel_standard_event_listener, hear);
    CHECK(speaker->subscribe(speaker->context, "speaker.said", &listener, &subscription, NULL) ==
          WEIVEL_STATUS_MALFORMED);
    listener = listener_of(&listening);
    listener.hear = NULL;
    CHECK(speaker->subscribe(speaker->context, "speaker.said", &listener, &subscription, NULL) ==
          WEIVEL_STATUS_MALFORMED);
    listener = listener_of(&listening);
    CHECK(speaker->subscribe(speaker->context, "speaker.said", &listener, NULL, NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(speaker->subscribe(speaker->context, "speaker.said", NULL, &subscription, NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(subscription == NULL);

    subscribe(speaker, "speaker.said", &listening);
    listening.bus = bus;
    listening.after = deliver_from_inside;
    listening.nested_status = WEIVEL_STATUS_OK;
    publish_number(speaker, "speaker.said", 1);
    CHECK(weivel_standard_event_bus_deliver(bus) == WEIVEL_STATUS_OK);
    CHECK(listening.nested_status == WEIVEL_STATUS_MALFORMED);

    CHECK(weivel_standard_event_bus_close(bus, stranger) == WEIVEL_STATUS_MALFORMED);
    CHECK(weivel_standard_event_bus_close(bus, NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(weivel_standard_event_bus_close(NULL, speaker) == WEIVEL_STATUS_MALFORMED);
    CHECK(weivel_standard_event_bus_deliver(NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(weivel_standard_event_bus_open(bus, "", &declarations, &events) == WEIVEL_STATUS_MALFORMED);
    CHECK(weivel_standard_event_bus_open(bus, NULL, &declarations, &events) == WEIVEL_STATUS_MALFORMED);
    CHECK(weivel_standard_event_bus_open(bus, "a", NULL, &events) == WEIVEL_STATUS_MALFORMED);
    CHECK(weivel_standard_event_bus_open(bus, "a", &declarations, NULL) == WEIVEL_STATUS_MALFORMED);
    declarations.publishes.count = 1;
    CHECK(weivel_standard_event_bus_open(bus, "a", &declarations, &events) == WEIVEL_STATUS_MALFORMED);
    CHECK(events == NULL);
    CHECK(weivel_standard_event_bus_create(NULL, NULL) == WEIVEL_STATUS_MALFORMED);
    small.size = (uint32_t)offsetof(weivel_standard_event_bus_options, wake_context);
    CHECK(weivel_standard_event_bus_create(&small, &made) == WEIVEL_STATUS_MALFORMED);
    CHECK(made == NULL);
    CHECK(weivel_standard_event_bus_create(NULL, &made) == WEIVEL_STATUS_OK);
    weivel_standard_event_bus_destroy(made);
    weivel_standard_event_bus_destroy(NULL);
    weivel_standard_event_bus_destroy(other);
    weivel_standard_event_bus_destroy(bus);
    recorder_destroy(&listening);
}

static void names_the_service(void) {
    check_text(WEIVEL_STANDARD_SERVICE_EVENTS, "weivel.events", "events macro");
    check_text(weivel_standard_service_events(), "weivel.events", "events function");
}

int main(void) {
    names_the_service();
    refuses_a_topic_the_plugin_does_not_declare();
    fills_the_publisher_and_delivers_only_when_asked();
    hears_one_publishers_events_in_order();
    drops_the_oldest_of_a_full_queue_and_counts_it_once();
    wakes_the_program_when_a_queue_stops_being_empty();
    a_released_subscription_hears_nothing_more();
    a_delivery_leaving_events_queued_wakes_the_program_again();
    a_release_through_another_plugin_is_ignored();
    a_listener_of_one_bus_may_deliver_another();
    refuses_a_payload_past_its_budget();
    refuses_to_open_a_topic_the_manifest_could_not_declare();
    bounds_the_queue_capacity();
    forgets_a_plugins_events();
    a_listener_releasing_itself_hears_nothing_after_hear_returns();
    a_release_from_another_thread_waits_for_hear_to_return();
    closing_ends_subscriptions_and_refuses_what_follows();
    what_a_listener_publishes_is_heard_on_the_next_delivery();
    a_payload_outlives_the_publishers_tree();
    refuses_a_malformed_call();
    return check_summary("event_bus_test");
}
