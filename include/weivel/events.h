#ifndef WEIVEL_STANDARD_EVENTS_H
#define WEIVEL_STANDARD_EVENTS_H

/**
 * @file
 * The events service: its id, and its definition, through which a plugin publishes events on the topics its manifest
 * declares and subscribes to the topics others publish, without knowing who listens or who speaks. It follows every
 * convention of `weivel/services.h`.
 *
 * Scope. Each definition is one plugin's own, made for that plugin by the event bus (`weivel/event_bus.h`) and handed
 * to no other, so the services' rule that no operation names a plugin holds: the bus fills every event's `publisher`
 * from the plugin the definition was made for, and a plugin cannot speak as another.
 *
 * Delivery is asynchronous and at most once. A publisher never waits for a subscriber: each subscription holds a
 * bounded queue, a full queue drops its oldest event, and the next event its listener hears carries how many were
 * dropped since the one before. Events one publisher publishes on one topic are heard in the order published; across
 * publishers there is no order. A listener is called on the host program's thread, never on the publisher's.
 */

#include <stdint.h>

#include "weivel/core.h"
#include "weivel/services.h"
#include "weivel/standard_api.h"
#include "weivel/value.h"

/** The service id of the events a host carries between its plugins. */
#define WEIVEL_STANDARD_SERVICE_EVENTS "weivel.events"

/** The same id as a function, for a binding that cannot read a macro; it answers a static NUL-terminated string. */
WEIVEL_STANDARD_API const char *weivel_standard_service_events(void);

/**
 * The most nodes one payload may hold, counting every node reached from its root, so a tree whose nodes share a
 * subtree, which value.h forbids and a copy would otherwise expand exponentially, is refused at once.
 */
#define WEIVEL_STANDARD_EVENT_PAYLOAD_NODE_LIMIT 65536u
/** The most bytes the copy of one payload may take, its nodes and texts together. */
#define WEIVEL_STANDARD_EVENT_PAYLOAD_BYTE_LIMIT (16u * 1024u * 1024u)

/** One subscription the bus made, opaque, alive until the definition's `release_subscription` frees it. */
typedef struct weivel_standard_event_subscription weivel_standard_event_subscription;

/**
 * One event as a listener hears it, read during `hear` only. `topic` is the topic it was published on, `publisher` the
 * identity of the plugin that published it, filled by the bus and never by the publisher, so a listener can ignore a
 * publisher it does not trust. `payload` is what was published, of kind NONE when nothing was. `dropped` is how many
 * events of this subscription its full queue dropped since the event heard before this one. First shape ends at
 * `dropped`.
 */
typedef struct weivel_standard_event {
    uint32_t size;
    const char *topic;
    const char *publisher;
    weivel_standard_value payload;
    uint64_t dropped;
} weivel_standard_event;

/**
 * What a plugin hands `subscribe`, made in the plugin's own language. The bus copies the struct; `context` is the
 * plugin's, and stays valid until the subscription's release has returned. First shape ends at `hear`.
 */
typedef struct weivel_standard_event_listener {
    uint32_t size;
    void *context;
    /**
     * Hears one event, on the host program's thread. It may publish, subscribe and release, its own subscription
     * included; an event it publishes is heard on the bus's next delivery, never during this one.
     *
     * @param event Required.
     * @return OK. The answer is advisory: the bus acts on none, and the subscription goes on whatever it is.
     */
    weivel_status (*hear)(void *context, const weivel_standard_event *event);
} weivel_standard_event_listener;

/**
 * One plugin's events, served under WEIVEL_STANDARD_SERVICE_EVENTS. A topic is NUL-terminated UTF-8. A plugin publishes
 * only on a topic its manifest lists in `events.publishes`, and subscribes only to one it lists in
 * `events.subscribes`. Once the host program closes the plugin's events, with its scope, every subscription it holds
 * hears nothing more, and `publish` and `subscribe` answer REFUSED. First shape ends at `release_refusal`.
 *
 * @revision 1
 */
typedef struct weivel_standard_events {
    uint32_t size;
    void *context;
    /**
     * Publishes one event to every subscription to `topic` open when it is called. It never waits for a listener.
     *
     * @param topic Required.
     * @param payload read during the call only, copied whole: of kind NONE for none. It must not change while the call
     * runs. Required.
     * @param refusal the consumer's empty refusal, or NULL for none.
     * @return OK; MALFORMED for a payload the bus cannot copy (a kind `weivel/value.h` does not publish, NONE below the
     * root, a NULL text, key or array beside a count above zero, a number that is not finite, a boolean other than 0
     * or 1, nesting past WEIVEL_STANDARD_VALUE_DEPTH_LIMIT, more nodes than WEIVEL_STANDARD_EVENT_PAYLOAD_NODE_LIMIT,
     * or a copy larger than WEIVEL_STANDARD_EVENT_PAYLOAD_BYTE_LIMIT); REFUSED, the refusal naming the topic, when the
     * plugin does not declare it among the events it publishes, or its events are closed.
     */
    weivel_status (*publish)(void *context, const char *topic, const weivel_standard_value *payload,
                             weivel_standard_service_refusal *refusal);
    /**
     * Subscribes `listener` to `topic`: it hears every event published on the topic from now on, none from before.
     *
     * @param topic Required.
     * @param listener copied; its `context` stays valid until the subscription's release has returned. Required.
     * @param subscription set to the new subscription. Required.
     * @param refusal the consumer's empty refusal, or NULL for none.
     * @return OK; MALFORMED for a listener below its first shape or with no `hear`; REFUSED, the refusal naming the
     * topic, when the plugin does not declare it among the events it subscribes to, or its events are closed.
     */
    weivel_status (*subscribe)(void *context, const char *topic, const weivel_standard_event_listener *listener,
                               weivel_standard_event_subscription **subscription,
                               weivel_standard_service_refusal *refusal);
    /**
     * Ends a subscription and frees it. Once it returns, the listener is never heard again: a release from another
     * thread while the listener is being heard waits for `hear` to return. A release from inside that listener's own
     * `hear` returns at once and takes effect when `hear` returns. Through a stand-in of a subscription received across
     * processes, a release made by a C caller waits the same way for the calls into the listener its subscribe lent,
     * but for two cases, in which it returns at once and the engine logs a warning: the release was made on a thread
     * marked as the engine's (spec 10.7), or it was made from a call running on a connection's reading thread and no
     * other thread could be had to read that connection meanwhile (no memory or thread, or the connection closing).
     * A subscription its plugin's closed events ended is
     * released the same way. A no-op for NULL and for a subscription this definition did not make, which a release
     * cannot answer as malformed; releasing one subscription twice is undefined.
     */
    void (*release_subscription)(void *context, weivel_standard_event_subscription *subscription);
    void (*release_refusal)(void *context, weivel_standard_service_refusal *refusal);
} weivel_standard_events;

#endif
