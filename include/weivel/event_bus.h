#ifndef WEIVEL_STANDARD_EVENT_BUS_H
#define WEIVEL_STANDARD_EVENT_BUS_H

/**
 * @file
 * The event bus a host program runs: it makes each plugin its own `weivel.events` (`weivel/events.h`), holds every
 * subscription's queue, and delivers what was published when the program asks, so the declaration check, the queue
 * bound, the dropped count and the order are decided once, in C, for every language. A program in another language
 * binds these calls as it binds the manifest reader, and translates only a payload and a listener.
 *
 * Threads. The bus owns no thread. `publish`, `subscribe` and `release_subscription` may be called from any thread;
 * the bus calls `wake` when a queue goes from empty to holding an event, on whichever thread published it, and the
 * program then calls weivel_standard_event_bus_deliver on its own thread, where every listener is heard. One internal
 * lock guards the bus, and no listener and no `wake` is called while it is held.
 */

#include <stdint.h>

#include "weivel/core.h"
#include "weivel/events.h"
#include "weivel/standard_api.h"

/** An event bus, opaque, alive until weivel_standard_event_bus_destroy. */
typedef struct weivel_standard_event_bus weivel_standard_event_bus;

/** How many events a subscription holds when the options name no capacity. */
#define WEIVEL_STANDARD_EVENT_QUEUE_CAPACITY 64u

/** How a bus is made. Zero, or a field beyond `size`, means the default. First shape ends at `wake_context`. */
typedef struct weivel_standard_event_bus_options {
    uint32_t size;
    /** How many events each subscription holds before its oldest is dropped. Default, and 0, mean 64. */
    uint32_t queue_capacity;
    /**
     * Called with `wake_context` when a subscription's queue goes from empty to holding an event, from the thread that
     * published it, outside the bus's lock. It must only signal the program's thread, never deliver. NULL for none.
     */
    void (*wake)(void *wake_context);
    void *wake_context;
} weivel_standard_event_bus_options;

/**
 * Makes a bus.
 *
 * @param options NULL for every default.
 * @param bus set to the new bus. Required.
 * @return OK; MALFORMED for a NULL `bus` or options below their first shape; OUT_OF_MEMORY.
 */
WEIVEL_STANDARD_API weivel_status weivel_standard_event_bus_create(const weivel_standard_event_bus_options *options,
                                                                   weivel_standard_event_bus **bus);

/**
 * Makes one plugin's `weivel.events`: every event it publishes carries `publisher`, and it publishes and subscribes only
 * on the topics `declarations` lists. Both are copied. The definition stays valid until the bus is destroyed, closed
 * or not, so a plugin calling it late is refused rather than reaching freed memory.
 *
 * @param publisher the plugin's identity, as the core registered it. Required, not empty.
 * @param declarations the events its manifest declares, as the core copied them. Required.
 * @param definition set to the plugin's definition. Required.
 * @return OK; MALFORMED for a NULL argument, an empty publisher, or a list holding NULL; OUT_OF_MEMORY.
 */
WEIVEL_STANDARD_API weivel_status weivel_standard_event_bus_open(weivel_standard_event_bus *bus, const char *publisher,
                                                                 const weivel_event_declarations *declarations,
                                                                 const weivel_standard_events **definition);

/**
 * Closes one plugin's events, as the program does with its scope: every subscription it holds is ended, its queue
 * emptied and its listener never heard again, as a release would, and its `publish` and `subscribe` answer REFUSED
 * from then on. The plugin's subscriptions stay allocated until it releases them or the bus is destroyed.
 *
 * @param definition one weivel_standard_event_bus_open made on this bus.
 * @return OK, also for a definition already closed; MALFORMED for a NULL argument or a definition of another bus.
 */
WEIVEL_STANDARD_API weivel_status weivel_standard_event_bus_close(weivel_standard_event_bus *bus,
                                                                  const weivel_standard_events *definition);

/**
 * Delivers, on the calling thread, every event queued when the call began, each subscription's in the order queued;
 * what a listener publishes meanwhile waits for the next call, so listeners publishing to each other cannot hold the
 * program. A second call from another thread waits for the first to end.
 *
 * @return OK; MALFORMED for a NULL bus, or a call from inside a listener.
 */
WEIVEL_STANDARD_API weivel_status weivel_standard_event_bus_deliver(weivel_standard_event_bus *bus);

/**
 * Frees the bus, every definition it made and every subscription and event it still holds. No call on the bus or on a
 * definition it made may run during it or follow it. A no-op for NULL.
 */
WEIVEL_STANDARD_API void weivel_standard_event_bus_destroy(weivel_standard_event_bus *bus);

#endif
