#ifndef WEIVEL_STANDARD_WIRE_PUMP_H
#define WEIVEL_STANDARD_WIRE_PUMP_H

/**
 * @file
 * The standard's pump of the wire engine (`weivel/wire_engine.h`) over the default transport
 * (`weivel/wire_endpoint.h`): per connection, the threads that read it and feed the engine and the writer thread that
 * writes what would not go at once; per listen, an accepting thread. It drains no record, runs no pool and keeps no
 * time, so a host that drains records itself uses it alone: a TypeScript event loop woken by `wake` (spec 10.6), or a
 * test. The standard's driver (`weivel/wire_driver.h`) is this pump with a drain thread, a timer, a pool and the
 * release lane on top.
 *
 * Reading. A connection's reading is held by one of its reading threads at a time, which reads what arrived and feeds
 * it. A non-blocking call into a C definition the engine serves (`submit` flagged FED) is made by that thread once its
 * feed returned, so it never reaches the host's `submit`; when such a call must wait for what only its connection's
 * reading brings, the engine's `waits` lets go of the reading first and another of the connection's reading threads
 * takes it up, one started when none is idle. Those threads are the connection's own, never the host's, and all are
 * joined when the connection closes. While the engine holds a connection paused (spec 9.7), its reading waits, asking
 * the engine after every resume.
 *
 * Writing. A frame is written by the thread that made it while the transport takes it without waiting, and by the
 * connection's writer thread once it would wait. The engine tells the pump of both (a write handed to the writer, a
 * paused reading resumed) on the connection itself rather than through a record, so no record the host has yet to
 * drain ever holds up a connection's writing or reading: a host whose drain thread waits on a call's answer, as a
 * TypeScript event loop may (spec 10.7), still has that call's bytes written and its answer read.
 *
 * What the host does. It drains records (its `wake` tells it when), and hands two of them back: each CONNECTED to
 * `connected`, and each ENDED to `ended`, which closes the connection's transport and joins its threads. Every other
 * run the engine hands `submit` (a blocking call, a release, a cancel, a SERVE's run, a FED run that could not stay on
 * its reader) goes to the host's own `submit`, which runs it on a thread of its own (spec 10.6's pool). It advances the
 * engine's time from DEADLINE records or a timer of its own.
 *
 * Threads. Every call here may come from any thread but the pump's own, and none from inside `wake` or `submit`.
 */

#include <stddef.h>
#include <stdint.h>

#include "weivel/standard.h"
#include "weivel/standard_api.h"
#include "weivel/wire_engine.h"

typedef struct weivel_standard_wire_pump weivel_standard_wire_pump;

/** What create takes. First shape ends at `submit_context`. */
typedef struct weivel_standard_wire_pump_options {
    uint32_t size;
    /** The engine's limits and bounds, NULL for every default; copied. */
    const weivel_standard_wire_limits *limits;
    const weivel_standard_wire_engine_bounds *bounds;
    /** As the engine's option; 0 for 30000, UINT32_MAX for none. */
    uint32_t withdrawal_milliseconds;
    /** The engine's `wake`, called as the engine calls it. */
    weivel_standard_wire_engine_wake wake;
    void *wake_context;
    /** The engine's `submit` for every run the pump does not make on a connection's reading thread. */
    weivel_standard_wire_engine_submit submit;
    void *submit_context;
} weivel_standard_wire_pump_options;

/** A reading or writing thread's stack: as a pool thread's, since a reading thread makes calls (spec 10.6). */
#define WEIVEL_STANDARD_WIRE_PUMP_STACK_BYTES (1024u * 1024u)

/** The pump's calls, for a binding that reaches the standard through its function tables (spec 10.6, S8). */
typedef struct weivel_standard_wire_pump_functions {
    uint32_t size;
    /**
     * Makes a pump and its engine, the engine's seed from the system's secure source.
     *
     * @return DONE; MALFORMED for NULL, a size below the first shape or no `submit`; REFUSED when the system gave no
     * random bytes; OUT_OF_MEMORY.
     */
    weivel_standard_wire_engine_outcome (*create)(const weivel_standard_wire_pump_options *options,
                                                  weivel_standard_wire_pump **pump);
    /** The engine the pump feeds; NULL for NULL. */
    weivel_standard_wire_engine *(*engine)(weivel_standard_wire_pump *pump);
    /**
     * Listens at `endpoint` and serves `export_id` on every connection accepted, each proving `secret`.
     *
     * @return DONE; MALFORMED for a NULL argument or a secret not 32 to 256 bytes; NO_ENDPOINT when the endpoint is
     * taken, no name the platform takes, or refused by the system, NOT_TRUSTED when it is another user's or one can
     * reach it, each with `refusal` filled; ENDED once the pump is stopping; OUT_OF_MEMORY.
     */
    weivel_standard_wire_engine_outcome (*listen)(weivel_standard_wire_pump *pump, uint64_t export_id,
                                                  const char *endpoint, const uint8_t *secret, size_t secret_length,
                                                  weivel_standard_refusal *refusal);
    /**
     * Connects to `endpoint` as an import proving `secret`; the handshake and the list follow on the pump's threads.
     *
     * @return DONE with `*connection`; MALFORMED; NO_ENDPOINT when nobody listens or the platform takes no such name,
     * NOT_TRUSTED when another user listens, REFUSED when the listener took no connection in time, each with `refusal`
     * filled; ENDED once `stop_connecting` was called, `refusal` left empty; OUT_OF_MEMORY.
     */
    weivel_standard_wire_engine_outcome (*connect)(weivel_standard_wire_pump *pump, const char *endpoint,
                                                   const uint8_t *secret, size_t secret_length, uint64_t *connection,
                                                   weivel_standard_refusal *refusal);
    /**
     * Ends a connection, an import's or one an export accepted: the engine ends it in spec 9.6's order and its reading
     * is interrupted; its ENDED record follows.
     *
     * @return DONE; ENDED when the connection had ended; MALFORMED for an id the engine never made.
     */
    weivel_standard_wire_engine_outcome (*end)(weivel_standard_wire_pump *pump, uint64_t connection);
    /**
     * The connections the pump accepted for `export_id` and was not handed the end of, one whose handshake is still to
     * come included. The first `capacity` ids go into `connections` and `*count` is how many there are.
     *
     * @return DONE; MALFORMED for a NULL pump or count, or NULL connections with a capacity.
     */
    weivel_standard_wire_engine_outcome (*accepted)(weivel_standard_wire_pump *pump, uint64_t export_id,
                                                    uint64_t *connections, size_t capacity, size_t *count);
    /**
     * A CONNECTED record the host drained: the connection's transport counts as proven in its listener's census, and
     * `*export_id` is the export it serves, 0 for an import.
     *
     * @return DONE; NONE for a connection the pump no longer holds; MALFORMED for a NULL pump or export_id.
     */
    weivel_standard_wire_engine_outcome (*connected)(weivel_standard_wire_pump *pump, uint64_t connection,
                                                     uint64_t *export_id);
    /**
     * An ENDED record the host drained: closes the connection's transport, which gives its place in the listener's
     * census back, and joins its threads, so call it where waiting for a thread inside a provider is allowed.
     *
     * @return DONE; NONE for a connection the pump no longer holds; MALFORMED for a NULL pump.
     */
    weivel_standard_wire_engine_outcome (*ended)(weivel_standard_wire_pump *pump, uint64_t connection);
    /**
     * Stops listening, ends every connection and joins every thread of the pump. What a connection's threads used is
     * kept until destroy, since a run the host's `submit` holds may still write through it; the host stops its own
     * threads after this and before destroy. A no-op for NULL and once stopped.
     */
    void (*stop)(weivel_standard_wire_pump *pump);
    /**
     * Stops the pump if it was not, frees it and destroys the engine: every provider withdrawn, every mirror
     * forgotten, nothing in flight, every `connect` and `stop_connecting` returned, and nothing of the host's still
     * calling the engine. A no-op for NULL.
     */
    void (*destroy)(weivel_standard_wire_pump *pump);
    /**
     * Has every `connect` answer ENDED from now on: one that waits for a busy endpoint within 50 milliseconds, one that
     * starts later at once. It returns without waiting for them and leaves the connections made as they are, so a host
     * that stops calls it before it joins the threads its connects run on. A connect that had opened just before still
     * answers DONE, its connection the caller's to end. It takes a lock, so it is never called from a POSIX signal
     * handler. A no-op for NULL. Engine version 14.
     */
    void (*stop_connecting)(weivel_standard_wire_pump *pump);
} weivel_standard_wire_pump_functions;

/** The pump's calls for a binding built against engine `version`: NULL for a version above the library's or below 11. */
WEIVEL_STANDARD_API const weivel_standard_wire_pump_functions *weivel_standard_wire_pump_api(uint32_t version);

#endif
