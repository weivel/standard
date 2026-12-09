#include "weivel/event_bus.h"

#include "allocation.h"
#include "lock.h"
#include "patterns.h"
#include "report.h"
#include "sized.h"
#include "value_copy.h"

#include <stdint.h>
#include <string.h>

#define EVENT_BUS_OPTIONS_FIRST_SHAPE                                                                              \
    (offsetof(weivel_standard_event_bus_options, wake_context) + sizeof(void *))
#define LISTENER_FIRST_SHAPE                                                                                       \
    (offsetof(weivel_standard_event_listener, hear) + sizeof(((weivel_standard_event_listener *)0)->hear))
#define SERVICE_REFUSAL_FIRST_SHAPE (offsetof(weivel_standard_service_refusal, storage) + sizeof(void *))

static const weivel_standard_value_budget PAYLOAD_BUDGET = {WEIVEL_STANDARD_EVENT_PAYLOAD_NODE_LIMIT,
                                                            WEIVEL_STANDARD_EVENT_PAYLOAD_BYTE_LIMIT};

/**
 * One published event, shared by every queue it was put in and freed when the last lets go of it. Its topic and
 * publisher are copied into the same allocation, so it outlives the plugin that published it.
 */
typedef struct queued_event {
    weivel_standard_value payload;
    void *storage;
    uint64_t sequence;
    size_t references;
    const char *topic;
    const char *publisher;
} queued_event;

typedef struct events_endpoint events_endpoint;

/** One subscription, its topic copied into the same allocation. */
struct weivel_standard_event_subscription {
    events_endpoint *endpoint;
    const char *topic;
    weivel_standard_event_listener listener;
    queued_event **queue;
    size_t head;
    size_t count;
    uint64_t dropped;
    /** Its plugin's events were closed: it hears nothing more and waits for its release. */
    int ended;
    /** Its listener is being heard, on the thread delivering. */
    int hearing;
    /** It was released from inside its own `hear`, and is freed once `hear` returns. */
    int released_while_hearing;
    /** A release on another thread waits for `hear` to return, so no further event is started meanwhile. */
    int release_waiting;
    weivel_standard_event_subscription *previous;
    weivel_standard_event_subscription *next;
};

/**
 * One plugin's `weivel.events`, its `context` the endpoint itself. Closing frees its declarations; what stays until it
 * is forgotten is the definition a late call goes through and the publisher a refusal names.
 */
struct events_endpoint {
    weivel_standard_events definition;
    weivel_standard_event_bus *bus;
    char *publisher;
    weivel_strings publishes;
    weivel_strings subscribes;
    void *declarations;
    int closed;
    events_endpoint *next;
};

struct weivel_standard_event_bus {
    weivel_standard_lock *lock;
    size_t capacity;
    void (*wake)(void *wake_context);
    void *wake_context;
    events_endpoint *endpoints;
    weivel_standard_event_subscription *first;
    weivel_standard_event_subscription *last;
    uint64_t next_sequence;
    int delivering;
};

/**
 * One listener this thread is inside, on the thread's own stack, the innermost first: a listener of one bus may deliver
 * another, so each bus asks whether this thread is inside one of its own listeners, never whether it is inside any.
 */
typedef struct hearing_frame {
    const weivel_standard_event_subscription *subscription;
    const weivel_standard_event_bus *bus;
    const struct hearing_frame *outer;
} hearing_frame;

static WEIVEL_STANDARD_THREAD_LOCAL const hearing_frame *innermost_hearing;

static int is_heard_on_this_thread(const weivel_standard_event_subscription *subscription) {
    const hearing_frame *frame;
    for (frame = innermost_hearing; frame != NULL; frame = frame->outer) {
        if (frame->subscription == subscription) {
            return 1;
        }
    }
    return 0;
}

static int is_inside_a_listener_of(const weivel_standard_event_bus *bus) {
    const hearing_frame *frame;
    for (frame = innermost_hearing; frame != NULL; frame = frame->outer) {
        if (frame->bus == bus) {
            return 1;
        }
    }
    return 0;
}

static void let_go(queued_event *event) {
    if (--event->references == 0) {
        weivel_standard_memory_release(event->storage);
        weivel_standard_memory_release(event);
    }
}

static queued_event *pop(weivel_standard_event_subscription *subscription, size_t capacity) {
    queued_event *event = subscription->queue[subscription->head];
    subscription->head = (subscription->head + 1) % capacity;
    subscription->count--;
    return event;
}

static void empty_queue(weivel_standard_event_subscription *subscription, size_t capacity) {
    while (subscription->count > 0) {
        let_go(pop(subscription, capacity));
    }
}

/** Copies `text` to `*cursor`, moving the cursor past its NUL, and answers the copy. */
static const char *append_text(char **cursor, const char *text) {
    size_t length = strlen(text) + 1;
    char *copy = *cursor;
    memcpy(copy, text, length);
    *cursor += length;
    return copy;
}

static queued_event *make_event(const char *topic, const char *publisher) {
    size_t texts = strlen(topic) + 1 + strlen(publisher) + 1;
    queued_event *event = weivel_standard_memory_allocate_zeroed(1, sizeof *event + texts);
    char *cursor;
    if (event == NULL) {
        return NULL;
    }
    cursor = (char *)(event + 1);
    event->topic = append_text(&cursor, topic);
    event->publisher = append_text(&cursor, publisher);
    return event;
}

static void unlink_and_free(weivel_standard_event_bus *bus, weivel_standard_event_subscription *subscription) {
    empty_queue(subscription, bus->capacity);
    if (subscription->previous == NULL) {
        bus->first = subscription->next;
    } else {
        subscription->previous->next = subscription->next;
    }
    if (subscription->next == NULL) {
        bus->last = subscription->previous;
    } else {
        subscription->next->previous = subscription->previous;
    }
    weivel_standard_memory_release(subscription->queue);
    weivel_standard_memory_release(subscription);
}

static int refusal_is_unusable(const weivel_standard_service_refusal *refusal) {
    return refusal != NULL &&
           (weivel_standard_sized_size(refusal) < SERVICE_REFUSAL_FIRST_SHAPE || refusal->storage != NULL);
}

/** Fills the consumer's refusal, detail and fix in one block; REFUSED, or OUT_OF_MEMORY with it left empty. */
static weivel_status refuse(weivel_standard_service_refusal *refusal, char *detail, char *fix) {
    weivel_standard_service_refusal filled;
    size_t detail_length;
    size_t fix_length;
    char *block = NULL;
    if (refusal != NULL && detail != NULL && fix != NULL) {
        detail_length = strlen(detail) + 1;
        fix_length = strlen(fix) + 1;
        block = weivel_standard_memory_allocate(detail_length + fix_length);
        if (block != NULL) {
            memcpy(block, detail, detail_length);
            memcpy(block + detail_length, fix, fix_length);
            filled.size = (uint32_t)sizeof filled;
            filled.detail = block;
            filled.fix = block + detail_length;
            filled.storage = block;
            weivel_standard_sized_write(refusal, &filled, sizeof filled);
        }
    }
    weivel_standard_memory_release(detail);
    weivel_standard_memory_release(fix);
    return refusal == NULL || block != NULL ? WEIVEL_STATUS_REFUSED : WEIVEL_STATUS_OUT_OF_MEMORY;
}

/** Why a call was refused, decided under the lock and told after it, so no refusal is built while the lock is held. */
typedef enum refusal_reason { NOT_REFUSED, EVENTS_CLOSED, NOT_DECLARED } refusal_reason;

/** How a refusal names the operation and the manifest list it checks. */
typedef struct declaration_use {
    const char *operation;
    const char *phrase;
    const char *list;
} declaration_use;

static const declaration_use PUBLISHING = {"publish", "publishes on", "publishes"};
static const declaration_use SUBSCRIBING = {"subscribe", "subscribes to", "subscribes"};

static weivel_status refuse_for(weivel_standard_service_refusal *refusal, refusal_reason reason,
                                const events_endpoint *endpoint, const char *topic, const declaration_use *use) {
    if (refusal == NULL) {
        return WEIVEL_STATUS_REFUSED;
    }
    if (reason == EVENTS_CLOSED) {
        char *detail = weivel_standard_format_text("the events of \"%s\" were closed with its scope",
                                                   endpoint->publisher);
        char *fix = weivel_standard_format_text("%s only while the plugin is active", use->operation);
        return refuse(refusal, detail, fix);
    }
    return refuse(refusal,
                  weivel_standard_format_text("\"%s\" %s \"%s\", which its manifest does not list in events.%s",
                                              endpoint->publisher, use->phrase, topic, use->list),
                  weivel_standard_format_text("add \"%s\" to events.%s in its manifest", topic, use->list));
}

static int is_declared(const weivel_strings *declared, const char *topic) {
    uint32_t at;
    for (at = 0; at < declared->count; at++) {
        if (strcmp(declared->items[at], topic) == 0) {
            return 1;
        }
    }
    return 0;
}

/** Why `publish` or `subscribe` is refused for the endpoint and topic, under the lock, or NOT_REFUSED. */
static refusal_reason refusal_of(const events_endpoint *endpoint, const weivel_strings *declared, const char *topic) {
    if (endpoint->closed) {
        return EVENTS_CLOSED;
    }
    return is_declared(declared, topic) ? NOT_REFUSED : NOT_DECLARED;
}

/** Puts the event in one subscription's queue, dropping the oldest when full; 1 when the queue had been empty. */
static int enqueue(weivel_standard_event_bus *bus, weivel_standard_event_subscription *subscription,
                   queued_event *event) {
    int was_empty = subscription->count == 0;
    if (subscription->count == bus->capacity) {
        let_go(pop(subscription, bus->capacity));
        subscription->dropped++;
    }
    subscription->queue[(subscription->head + subscription->count) % bus->capacity] = event;
    subscription->count++;
    event->references++;
    return was_empty;
}

/** Whether the subscription may still be heard: nothing has ended or released it, or is waiting to. */
static int may_be_heard(const weivel_standard_event_subscription *subscription) {
    return !subscription->ended && !subscription->released_while_hearing && !subscription->release_waiting &&
           !subscription->endpoint->closed;
}

static int is_listening_to(const weivel_standard_event_subscription *subscription, const char *topic) {
    return may_be_heard(subscription) && strcmp(subscription->topic, topic) == 0;
}

/** Queues the event for every subscription to its topic; 1 when one of their queues had been empty. */
static int queue_everywhere(weivel_standard_event_bus *bus, queued_event *event) {
    weivel_standard_event_subscription *subscription;
    int woke = 0;
    event->sequence = bus->next_sequence++;
    event->references = 1;
    for (subscription = bus->first; subscription != NULL; subscription = subscription->next) {
        if (is_listening_to(subscription, event->topic)) {
            woke |= enqueue(bus, subscription, event);
        }
    }
    let_go(event);
    return woke;
}

static weivel_status publish(void *context, const char *topic, const weivel_standard_value *payload,
                             weivel_standard_service_refusal *refusal) {
    events_endpoint *endpoint = context;
    weivel_standard_event_bus *bus = endpoint->bus;
    refusal_reason reason = NOT_REFUSED;
    queued_event *event;
    weivel_status status;
    int woke = 0;
    if (topic == NULL || payload == NULL || refusal_is_unusable(refusal)) {
        return WEIVEL_STATUS_MALFORMED;
    }
    event = make_event(topic, endpoint->publisher);
    if (event == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    status = weivel_standard_value_copy(payload, &PAYLOAD_BUDGET, &event->payload, &event->storage);
    if (status != WEIVEL_STATUS_OK) {
        weivel_standard_memory_release(event);
        return status;
    }
    weivel_standard_lock_acquire(bus->lock);
    reason = refusal_of(endpoint, &endpoint->publishes, topic);
    if (reason == NOT_REFUSED) {
        woke = queue_everywhere(bus, event);
    }
    weivel_standard_lock_release(bus->lock);
    if (reason != NOT_REFUSED) {
        weivel_standard_memory_release(event->storage);
        weivel_standard_memory_release(event);
        return refuse_for(refusal, reason, endpoint, topic, &PUBLISHING);
    }
    if (woke && bus->wake != NULL) {
        bus->wake(bus->wake_context);
    }
    return WEIVEL_STATUS_OK;
}

static weivel_standard_event_subscription *make_subscription(const weivel_standard_event_bus *bus,
                                                             const char *topic) {
    weivel_standard_event_subscription *subscription =
        weivel_standard_memory_allocate_zeroed(1, sizeof *subscription + strlen(topic) + 1);
    char *cursor;
    if (subscription == NULL) {
        return NULL;
    }
    cursor = (char *)(subscription + 1);
    subscription->topic = append_text(&cursor, topic);
    subscription->queue = bus->capacity > SIZE_MAX / sizeof *subscription->queue
                              ? NULL
                              : weivel_standard_memory_allocate(bus->capacity * sizeof *subscription->queue);
    if (subscription->queue == NULL) {
        weivel_standard_memory_release(subscription);
        return NULL;
    }
    return subscription;
}

static void link_last(weivel_standard_event_bus *bus, weivel_standard_event_subscription *subscription) {
    subscription->previous = bus->last;
    subscription->next = NULL;
    if (bus->last == NULL) {
        bus->first = subscription;
    } else {
        bus->last->next = subscription;
    }
    bus->last = subscription;
}

static int is_usable_listener(const weivel_standard_event_listener *listener) {
    return listener != NULL && weivel_standard_sized_size(listener) >= LISTENER_FIRST_SHAPE && listener->hear != NULL;
}

static weivel_status subscribe(void *context, const char *topic, const weivel_standard_event_listener *listener,
                               weivel_standard_event_subscription **answer,
                               weivel_standard_service_refusal *refusal) {
    events_endpoint *endpoint = context;
    weivel_standard_event_bus *bus = endpoint->bus;
    refusal_reason reason = NOT_REFUSED;
    weivel_standard_event_subscription *subscription;
    if (topic == NULL || answer == NULL || !is_usable_listener(listener) || refusal_is_unusable(refusal)) {
        return WEIVEL_STATUS_MALFORMED;
    }
    subscription = make_subscription(bus, topic);
    if (subscription == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    weivel_standard_sized_read(&subscription->listener, sizeof subscription->listener, listener);
    subscription->endpoint = endpoint;
    weivel_standard_lock_acquire(bus->lock);
    reason = refusal_of(endpoint, &endpoint->subscribes, topic);
    if (reason == NOT_REFUSED) {
        link_last(bus, subscription);
    }
    weivel_standard_lock_release(bus->lock);
    if (reason != NOT_REFUSED) {
        weivel_standard_memory_release(subscription->queue);
        weivel_standard_memory_release(subscription);
        return refuse_for(refusal, reason, endpoint, topic, &SUBSCRIBING);
    }
    *answer = subscription;
    return WEIVEL_STATUS_OK;
}

/** Waits, holding the lock, until no other thread is hearing the subscription; 1 when this thread is. */
static int wait_until_heard_here_or_not_at_all(weivel_standard_event_bus *bus,
                                               weivel_standard_event_subscription *subscription) {
    if (subscription->hearing && is_heard_on_this_thread(subscription)) {
        return 1;
    }
    subscription->release_waiting = 1;
    while (subscription->hearing) {
        weivel_standard_lock_wait(bus->lock);
    }
    return 0;
}

/** Whether the bus holds `subscription` and `endpoint` made it, found by address so a foreign one is never touched. */
static int made_by(const weivel_standard_event_bus *bus, const events_endpoint *endpoint,
                   const weivel_standard_event_subscription *subscription) {
    const weivel_standard_event_subscription *held;
    for (held = bus->first; held != NULL; held = held->next) {
        if (held == subscription) {
            return held->endpoint == endpoint;
        }
    }
    return 0;
}

static void release_subscription(void *context, weivel_standard_event_subscription *subscription) {
    events_endpoint *endpoint = context;
    weivel_standard_event_bus *bus = endpoint->bus;
    if (subscription == NULL) {
        return;
    }
    weivel_standard_lock_acquire(bus->lock);
    if (!made_by(bus, endpoint, subscription)) {
        weivel_standard_lock_release(bus->lock);
        return;
    }
    if (wait_until_heard_here_or_not_at_all(bus, subscription)) {
        subscription->released_while_hearing = 1;
        empty_queue(subscription, bus->capacity);
    } else {
        unlink_and_free(bus, subscription);
    }
    weivel_standard_lock_release(bus->lock);
}

static void release_refusal(void *context, weivel_standard_service_refusal *refusal) {
    weivel_standard_service_refusal empty;
    (void)context;
    if (refusal == NULL || weivel_standard_sized_size(refusal) < SERVICE_REFUSAL_FIRST_SHAPE) {
        return;
    }
    weivel_standard_memory_release(refusal->storage);
    memset(&empty, 0, sizeof empty);
    weivel_standard_sized_write(refusal, &empty, sizeof empty);
}

weivel_status weivel_standard_event_bus_create(const weivel_standard_event_bus_options *options,
                                               weivel_standard_event_bus **bus) {
    weivel_standard_event_bus_options read;
    weivel_standard_event_bus *made;
    if (bus == NULL ||
        (options != NULL && weivel_standard_sized_size(options) < EVENT_BUS_OPTIONS_FIRST_SHAPE)) {
        return WEIVEL_STATUS_MALFORMED;
    }
    memset(&read, 0, sizeof read);
    if (options != NULL) {
        weivel_standard_sized_read(&read, sizeof read, options);
    }
    if (read.queue_capacity > WEIVEL_STANDARD_EVENT_QUEUE_CAPACITY_LIMIT) {
        return WEIVEL_STATUS_MALFORMED;
    }
    made = weivel_standard_memory_allocate_zeroed(1, sizeof *made);
    if (made == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    made->lock = weivel_standard_lock_create();
    if (made->lock == NULL) {
        weivel_standard_memory_release(made);
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    made->capacity = read.queue_capacity == 0 ? WEIVEL_STANDARD_EVENT_QUEUE_CAPACITY : read.queue_capacity;
    made->wake = read.wake;
    made->wake_context = read.wake_context;
    *bus = made;
    return WEIVEL_STATUS_OK;
}

/** A topic a manifest could declare: the capability id's grammar, and not under the reserved `weivel`. */
static int is_declarable_topic(const char *topic) {
    size_t length = strlen(topic);
    return weivel_standard_matches_capability_id(topic, length) && !weivel_standard_is_reserved_topic(topic, length);
}

/** Every item present and a topic a manifest could declare. */
static int lists_declarable_topics(const weivel_strings *strings) {
    uint32_t at;
    if (strings->count > 0 && strings->items == NULL) {
        return 0;
    }
    for (at = 0; at < strings->count; at++) {
        if (strings->items[at] == NULL || !is_declarable_topic(strings->items[at])) {
            return 0;
        }
    }
    return 1;
}

static size_t texts_length(const weivel_strings *strings) {
    size_t length = 0;
    uint32_t at;
    for (at = 0; at < strings->count; at++) {
        length += strlen(strings->items[at]) + 1;
    }
    return length;
}

/** Where the next pointer and the next text of a block go: every pointer array first, so each stays aligned. */
typedef struct block_cursor {
    char *block;
    size_t pointers;
    size_t texts;
} block_cursor;

static const char *keep_text(block_cursor *cursor, const char *text) {
    size_t length = strlen(text) + 1;
    char *kept = cursor->block + cursor->texts;
    memcpy(kept, text, length);
    cursor->texts += length;
    return kept;
}

static weivel_strings keep_strings(block_cursor *cursor, const weivel_strings *source) {
    weivel_strings kept;
    const char **items = (const char **)(void *)(cursor->block + cursor->pointers);
    uint32_t at;
    cursor->pointers += source->count * sizeof(const char *);
    for (at = 0; at < source->count; at++) {
        items[at] = keep_text(cursor, source->items[at]);
    }
    kept.items = source->count == 0 ? NULL : items;
    kept.count = source->count;
    return kept;
}

/** Both lists in one block, freed when the endpoint closes; the publisher in its own, kept until it is forgotten. */
static int keep_declarations(events_endpoint *endpoint, const char *publisher,
                             const weivel_event_declarations *declarations) {
    size_t pointers =
        ((size_t)declarations->publishes.count + declarations->subscribes.count) * sizeof(const char *);
    size_t texts = texts_length(&declarations->publishes) + texts_length(&declarations->subscribes);
    size_t publisher_length = strlen(publisher) + 1;
    block_cursor cursor;
    cursor.block = weivel_standard_memory_allocate(pointers + texts == 0 ? 1 : pointers + texts);
    endpoint->publisher = weivel_standard_memory_allocate(publisher_length);
    if (cursor.block == NULL || endpoint->publisher == NULL) {
        weivel_standard_memory_release(cursor.block);
        weivel_standard_memory_release(endpoint->publisher);
        return 0;
    }
    memcpy(endpoint->publisher, publisher, publisher_length);
    cursor.pointers = 0;
    cursor.texts = pointers;
    endpoint->publishes = keep_strings(&cursor, &declarations->publishes);
    endpoint->subscribes = keep_strings(&cursor, &declarations->subscribes);
    endpoint->declarations = cursor.block;
    return 1;
}

static void forget_declarations(events_endpoint *endpoint) {
    weivel_standard_memory_release(endpoint->declarations);
    endpoint->declarations = NULL;
    memset(&endpoint->publishes, 0, sizeof endpoint->publishes);
    memset(&endpoint->subscribes, 0, sizeof endpoint->subscribes);
}

weivel_status weivel_standard_event_bus_open(weivel_standard_event_bus *bus, const char *publisher,
                                             const weivel_event_declarations *declarations,
                                             const weivel_standard_events **definition) {
    events_endpoint *endpoint;
    if (bus == NULL || publisher == NULL || publisher[0] == '\0' || declarations == NULL || definition == NULL ||
        !lists_declarable_topics(&declarations->publishes) || !lists_declarable_topics(&declarations->subscribes)) {
        return WEIVEL_STATUS_MALFORMED;
    }
    endpoint = weivel_standard_memory_allocate_zeroed(1, sizeof *endpoint);
    if (endpoint == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    if (!keep_declarations(endpoint, publisher, declarations)) {
        weivel_standard_memory_release(endpoint);
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    endpoint->definition.size = (uint32_t)sizeof endpoint->definition;
    endpoint->definition.context = endpoint;
    endpoint->definition.publish = publish;
    endpoint->definition.subscribe = subscribe;
    endpoint->definition.release_subscription = release_subscription;
    endpoint->definition.release_refusal = release_refusal;
    endpoint->bus = bus;
    weivel_standard_lock_acquire(bus->lock);
    endpoint->next = bus->endpoints;
    bus->endpoints = endpoint;
    weivel_standard_lock_release(bus->lock);
    *definition = &endpoint->definition;
    return WEIVEL_STATUS_OK;
}

static events_endpoint *endpoint_of(weivel_standard_event_bus *bus, const weivel_standard_events *definition) {
    events_endpoint *endpoint;
    for (endpoint = bus->endpoints; endpoint != NULL; endpoint = endpoint->next) {
        if (&endpoint->definition == definition) {
            return endpoint;
        }
    }
    return NULL;
}

/** A subscription of the endpoint another thread is hearing, which closing must wait for; NULL when none. */
static weivel_standard_event_subscription *heard_elsewhere(weivel_standard_event_bus *bus,
                                                           const events_endpoint *endpoint) {
    weivel_standard_event_subscription *subscription;
    for (subscription = bus->first; subscription != NULL; subscription = subscription->next) {
        if (subscription->endpoint == endpoint && subscription->hearing && !is_heard_on_this_thread(subscription)) {
            return subscription;
        }
    }
    return NULL;
}

/** Closes the endpoint, holding the lock: waits for its listeners heard elsewhere, ends its subscriptions. */
static void close_endpoint(weivel_standard_event_bus *bus, events_endpoint *endpoint) {
    weivel_standard_event_subscription *subscription;
    endpoint->closed = 1;
    while (heard_elsewhere(bus, endpoint) != NULL) {
        weivel_standard_lock_wait(bus->lock);
    }
    for (subscription = bus->first; subscription != NULL; subscription = subscription->next) {
        if (subscription->endpoint == endpoint) {
            subscription->ended = 1;
            empty_queue(subscription, bus->capacity);
        }
    }
    forget_declarations(endpoint);
}

weivel_status weivel_standard_event_bus_close(weivel_standard_event_bus *bus,
                                              const weivel_standard_events *definition) {
    events_endpoint *endpoint;
    if (bus == NULL || definition == NULL) {
        return WEIVEL_STATUS_MALFORMED;
    }
    weivel_standard_lock_acquire(bus->lock);
    endpoint = endpoint_of(bus, definition);
    if (endpoint != NULL) {
        close_endpoint(bus, endpoint);
    }
    weivel_standard_lock_release(bus->lock);
    return endpoint == NULL ? WEIVEL_STATUS_MALFORMED : WEIVEL_STATUS_OK;
}

static void free_endpoint(events_endpoint *endpoint) {
    weivel_standard_memory_release(endpoint->declarations);
    weivel_standard_memory_release(endpoint->publisher);
    weivel_standard_memory_release(endpoint);
}

static void unlink_endpoint(weivel_standard_event_bus *bus, const events_endpoint *endpoint) {
    events_endpoint **link = &bus->endpoints;
    while (*link != endpoint) {
        link = &(*link)->next;
    }
    *link = endpoint->next;
}

/** Frees the endpoint's subscriptions, which closing ended, so no listener of them can still be heard. */
static void free_subscriptions_of(weivel_standard_event_bus *bus, const events_endpoint *endpoint) {
    weivel_standard_event_subscription *subscription = bus->first;
    while (subscription != NULL) {
        weivel_standard_event_subscription *next = subscription->next;
        if (subscription->endpoint == endpoint) {
            unlink_and_free(bus, subscription);
        }
        subscription = next;
    }
}

weivel_status weivel_standard_event_bus_forget(weivel_standard_event_bus *bus,
                                               const weivel_standard_events *definition) {
    events_endpoint *endpoint;
    if (bus == NULL || definition == NULL || is_inside_a_listener_of(bus)) {
        return WEIVEL_STATUS_MALFORMED;
    }
    weivel_standard_lock_acquire(bus->lock);
    endpoint = endpoint_of(bus, definition);
    if (endpoint != NULL) {
        close_endpoint(bus, endpoint);
        free_subscriptions_of(bus, endpoint);
        unlink_endpoint(bus, endpoint);
        free_endpoint(endpoint);
    }
    weivel_standard_lock_release(bus->lock);
    return endpoint == NULL ? WEIVEL_STATUS_MALFORMED : WEIVEL_STATUS_OK;
}

/** The first subscription holding an event queued before `limit`, which this delivery hears. */
static weivel_standard_event_subscription *next_to_hear(const weivel_standard_event_bus *bus, uint64_t limit) {
    weivel_standard_event_subscription *subscription;
    for (subscription = bus->first; subscription != NULL; subscription = subscription->next) {
        if (may_be_heard(subscription) && subscription->count > 0 &&
            subscription->queue[subscription->head]->sequence < limit) {
            return subscription;
        }
    }
    return NULL;
}

/** Hears one event outside the lock, which the caller holds on entry and holds again on return. */
static void hear_one(weivel_standard_event_bus *bus, weivel_standard_event_subscription *subscription) {
    queued_event *queued = pop(subscription, bus->capacity);
    weivel_standard_event_listener listener = subscription->listener;
    weivel_standard_event event;
    event.size = (uint32_t)sizeof event;
    event.topic = queued->topic;
    event.publisher = queued->publisher;
    event.payload = queued->payload;
    event.dropped = subscription->dropped;
    hearing_frame frame;
    subscription->dropped = 0;
    subscription->hearing = 1;
    frame.subscription = subscription;
    frame.bus = bus;
    frame.outer = innermost_hearing;
    weivel_standard_lock_release(bus->lock);
    innermost_hearing = &frame;
    (void)listener.hear(listener.context, &event);
    innermost_hearing = frame.outer;
    weivel_standard_lock_acquire(bus->lock);
    subscription->hearing = 0;
    let_go(queued);
    if (subscription->released_while_hearing) {
        unlink_and_free(bus, subscription);
    }
    weivel_standard_lock_wake_waiters(bus->lock);
}

/** Whether a subscription that may be heard still holds an event, which only a later delivery will hear. */
static int holds_events_to_hear(const weivel_standard_event_bus *bus) {
    const weivel_standard_event_subscription *subscription;
    for (subscription = bus->first; subscription != NULL; subscription = subscription->next) {
        if (may_be_heard(subscription) && subscription->count > 0) {
            return 1;
        }
    }
    return 0;
}

weivel_status weivel_standard_event_bus_deliver(weivel_standard_event_bus *bus) {
    weivel_standard_event_subscription *subscription;
    uint64_t limit;
    int left_events;
    if (bus == NULL || is_inside_a_listener_of(bus)) {
        return WEIVEL_STATUS_MALFORMED;
    }
    weivel_standard_lock_acquire(bus->lock);
    while (bus->delivering) {
        weivel_standard_lock_wait(bus->lock);
    }
    bus->delivering = 1;
    limit = bus->next_sequence;
    while ((subscription = next_to_hear(bus, limit)) != NULL) {
        hear_one(bus, subscription);
    }
    bus->delivering = 0;
    left_events = holds_events_to_hear(bus);
    weivel_standard_lock_wake_waiters(bus->lock);
    weivel_standard_lock_release(bus->lock);
    if (left_events && bus->wake != NULL) {
        bus->wake(bus->wake_context);
    }
    return WEIVEL_STATUS_OK;
}

void weivel_standard_event_bus_destroy(weivel_standard_event_bus *bus) {
    events_endpoint *endpoint;
    if (bus == NULL) {
        return;
    }
    while (bus->first != NULL) {
        unlink_and_free(bus, bus->first);
    }
    while ((endpoint = bus->endpoints) != NULL) {
        bus->endpoints = endpoint->next;
        free_endpoint(endpoint);
    }
    weivel_standard_lock_destroy(bus->lock);
    weivel_standard_memory_release(bus);
}
