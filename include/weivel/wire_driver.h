#ifndef WEIVEL_STANDARD_WIRE_DRIVER_H
#define WEIVEL_STANDARD_WIRE_DRIVER_H

/**
 * @file
 * The standard's blocking driver of the wire engine (`weivel/wire_engine.h`) for a C host program, over the default
 * transport (`weivel/wire_endpoint.h`), so a C program writes no wire code of its own. It is the pump
 * (`weivel/wire_pump.h`), which reads and writes every connection and accepts on every listen, with one drain thread,
 * one timer thread, one release thread and the pool every run the pump does not make runs on, on top of it.
 * The host hands it a callback table, each callback's thread named on it: the drain thread calls MIRROR, LISTED,
 * WITHDRAWN, LOG and CONNECTED's; a pool thread SERVE's and RELEASE's; and the release thread LET_GO, PROVIDER_IDLE,
 * CANCELS_RAN and ENDED's. SERVE, RELEASE and LET_GO are the records of a provider the host serves HOST or HOST_NATIVE
 * (`weivel_standard_wire_engine_serving`); a C provider served by the engine never reaches the host.
 *
 * Order. The release thread takes RELEASE, LET_GO, PROVIDER_IDLE, CANCELS_RAN and ENDED as the engine queued them and
 * never blocks: it hands each RELEASE to the pool at once, and holds a record back while a record queued before it
 * that it waits for has not returned, never one queued after it. A LET_GO of a token waits for every earlier release
 * of that value and every earlier release by a provider of that token (an adopted definition is served as a provider
 * whose token is its own); a PROVIDER_IDLE for its provider's earlier releases and the earlier LET_GOs waiting for one
 * of them; an ENDED for its connection's earlier releases and the earlier LET_GOs waiting for one of them; a
 * CANCELS_RAN for nothing, so it comes before its connection's ENDED. So a drop never comes before or during a release
 * that may use its object, and a plugin is deactivated, or a connection reported ended, only after its releases; the
 * records of other providers and connections keep flowing, a provider's releases
 * run alongside each other, and no stream of later releases holds a record back. The lane holds every record the
 * drain hands it, bounded per connection by the holdings one side hands across (spec 9.7), so the drain never waits on
 * it; a record the lane has no memory for waits in the drain, the records behind it with it, while every
 * connection's writer and reader still hear from the engine directly (the pump's writing), so a `release` waiting for a
 * stand-in call's answer is never held up.
 *
 * Calls made where they are read (spec 10.6, the pump's reading). A non-blocking call (not `@blocking`) into a C definition the engine
 * serves, a provider's or one lent across, is made on the reading thread that read it, once its bytes were fed, and its
 * answer is written by that thread while the connection is idle; a frame reaches the writer thread only once a write
 * would wait. Blocking calls, releases, cancels and every SERVE of a HOST or HOST_NATIVE provider keep the pool. So a
 * C provider's non-blocking operation, which by its contract never blocks, holds its connection's reading for as long
 * as it runs: it must never wait for another thread, a lock held across a call, I/O or a time, and a long computation
 * delays every later frame of that connection. It may call a stand-in, a callback into what its caller lent included:
 * before that call waits, its thread lets go of the connection's reading, which another reading thread of the same
 * connection takes up, one started when none is idle; those threads are the connection's own, never the pool's, so
 * they count against no ceiling, and all are joined when the connection closes. An end of the connection under such a
 * call lets go of the reading the same way, so the other side hears the end at once. Only when no reading thread can
 * be had (no memory or thread, or the connection closing) is that stand-in call refused unsent, and a release through
 * a stand-in then returns without waiting for the calls into what its handle's call lent, the engine logging it.
 *
 * Writing without waiting. A socket is written with a send that does not wait. A pipe has no such write, so the pump
 * writes no more than the free room the pipe reports; while the other end has a read pending that the room cannot
 * fill, Windows reports none, and every frame then goes through the writer thread: correct, only slower.
 *
 * Threads. Every call here may come from any thread but the driver's own, and none may come from a callback but
 * through the engine's table, which a callback may call. A drain-thread or release-thread callback never blocks: it
 * never waits for another record, a call's answer or a plugin's outcome (the engine's rule for a record handler). The
 * release thread is marked as the engine's (`mark_thread`), so a handle it releases through a stand-in is released
 * without waiting for the peer, and a stand-in call it makes anyway is a marked thread's wait (spec 10.7): when the
 * peer's `serve`, entered into the SERVE that call made, calls back into this program, that call back carries the
 * release thread's call's cause and is refused here at once, as a call back from an engine-served C provider is. A
 * `serve` or `release` may block (spec 9.5), since each has a thread of its own and holds no record of another
 * provider behind it, but one blocked on something only a later SERVE can provide waits on the pool's ceiling, and a
 * `release` must never wait for a later record of any kind.
 *
 * The pool. Below its ceiling (`thread_ceiling`) each call and each release gets a thread at once; past it a call is
 * refused and a release, the host's or one the engine flags, waits for the pool's release worker, one thread beyond
 * the ceiling that runs only releases, or for the next thread that comes free, so a release never waits behind calls
 * blocked on something only a release frees. Only once the pool stopped, while destroy's last drain still hands
 * releases on, does a host's `release` run on the release thread itself: then it runs marked as the engine's, so a
 * handle it releases through a stand-in is released without waiting for the peer, and a stand-in call it makes is a
 * marked thread's wait (spec 10.7), refused when it calls this program's own HOST provider.
 */

#include <stddef.h>
#include <stdint.h>

#include "weivel/standard.h"
#include "weivel/standard_api.h"
#include "weivel/wire_engine.h"

typedef struct weivel_standard_wire_driver weivel_standard_wire_driver;

/** One capability a mirror stands for: the reference the engine's stand_in takes for it, and its id. */
typedef struct weivel_standard_wire_driver_capability {
    uint64_t entry;
    const char *capability;
} weivel_standard_wire_driver_capability;

/** What the driver calls per record; a NULL function ignores its record, but for `serve`. First shape ends at `log`. */
typedef struct weivel_standard_wire_driver_callbacks {
    uint32_t size;
    void *context;
    /**
     * On the drain thread: a provider another program lists, with every capability of it whose contract this side
     * holds alike: register one mirror plugin providing them all, start activating it, and report through `mirrored`.
     * A refused mirror is forgotten by that report.
     */
    void (*mirror)(void *context, uint64_t connection, uint64_t mirror, const char *import_name, const char *identity,
                   size_t count, const weivel_standard_wire_driver_capability *capabilities);
    /**
     * On the drain thread: the export withdrew a mirror, or its connection ended: release the mirror plugin, then
     * `forget`.
     */
    void (*withdrawn)(void *context, uint64_t mirror);
    /**
     * On the release thread, without blocking: a withdrawn provider is idle and every release of it queued before this
     * has returned: deactivate its plugin.
     */
    void (*provider_idle)(void *context, uint64_t provider);
    /**
     * On the release thread, without blocking: a connection ended, after every release of its holdings queued before
     * it returned; the driver already closed its transport. An accepted one comes with the export it served, an import
     * with 0, so a host knows an import's end that comes before its connect answered from an accepted one's.
     */
    void (*ended)(void *context, uint64_t connection, uint64_t export_id, uint32_t why, const char *detail);
    /** On the drain thread: an engine's LOG record, or what the driver itself warns of. */
    void (*log)(void *context, uint32_t level, const char *text);
    /**
     * On the drain thread: an import's list was read whole, after the `mirror` call of each of its `providers`; 0 for
     * an empty list.
     */
    void (*listed)(void *context, uint64_t connection, uint32_t providers);
    /**
     * On the drain thread: a connection passed its handshake: an accepted one with the export it serves, an import
     * with 0.
     */
    void (*connected)(void *context, uint64_t connection, uint64_t export_id);
    /**
     * A call into a HOST or HOST_NATIVE provider, on a pool thread of its own: make it, then answer `call` once with
     * the engine's `answer`, on this thread or any other, a connection's end included. `capability` is the index of the
     * capability called in the provider's list, and `operation` is that capability's. `native` is HOST_NATIVE's
     * arguments, the engine's until that `answer` returns; `inputs` is HOST's staged inputs, the driver's copy until
     * this returns. Every reference those inputs carry (a received handle, definition or description) is the host's
     * from here on, which ends its holding of each with the engine's `release`, as for any reference it is handed.
     * With no `serve`, no thread left under the ceiling or no memory, the driver answers REFUSED, naming why, and
     * the references the inputs carried are undone with it. The driver runs `serve` entered into its SERVE
     * (`enter_serve`), so every call this thread makes into a stand-in before `serve` returns carries the call's
     * cause, and a call back into a peer whose loop waits on it is refused there at once (spec 10.7); a call made
     * on another thread carries none. `serve` returns normally: a jump out of it skips the leave of its SERVE and
     * the driver's own accounting of the job.
     */
    void (*serve)(void *context, uint64_t call, uint64_t token, uint32_t capability, uint32_t operation,
                  uint32_t blocking, void *native, const uint8_t *inputs, size_t inputs_length);
    /**
     * On a pool thread, which it may block (spec 9.5): run the release `operation` of the capability at `capability`
     * in the provider `token`'s list on what it answered, `released` (HOST's adopted handle's token, HOST_NATIVE's
     * answer pointer), ending a holding of `connection`, never 0. Past the pool's ceiling it runs on the release
     * worker or the next pool thread that comes free (see "The pool" above, for the one case it runs on the release
     * thread); a release once drained is never dropped. Releases of one provider run alongside each other, and while
     * one runs the LET_GOs of `released` and of `token`, the PROVIDER_IDLE of `token` and the ENDED of `connection`
     * queued after it wait for it.
     */
    void (*release)(void *context, uint64_t token, uint64_t connection, uint32_t capability, uint32_t operation,
                    uint64_t released);
    /**
     * On the release thread, without blocking: drop the object adopted as `token` when `reference` and `generation`
     * are still its own, once every release of `token` and every release by a provider of `token` queued before it
     * returned. A call made from it into this program's own HOST provider is refused as a marked thread's wait (spec
     * 10.7), and a release on that thread does not wait for calls still running into ENGINE-served definitions lent
     * with the handle; the same holds for `provider_idle` and `ended`.
     */
    void (*let_go)(void *context, uint64_t token, uint64_t reference, uint64_t generation);
    /**
     * On the release thread, without blocking: every cancel the drop of `connection` queued (spec 9.12) has finished,
     * whatever it answered, one refused for want of a thread or answered REFUSED by `serve` included. Called once per
     * connection end, at once for a drop that queued none, after the last of those cancels and before that
     * connection's `ended`; a call a cancel did not stop may still be running. A host ending a run waits for this on
     * each connection it ended before it deactivates its plugins, and never for a time (rev 59).
     */
    void (*cancels_ran)(void *context, uint64_t connection);
} weivel_standard_wire_driver_callbacks;

/** What create takes. First shape ends at `callbacks`. */
typedef struct weivel_standard_wire_driver_options {
    uint32_t size;
    /** Copied. */
    const weivel_standard_wire_driver_callbacks *callbacks;
    /** The engine's limits and bounds, NULL for every default; copied. */
    const weivel_standard_wire_limits *limits;
    const weivel_standard_wire_engine_bounds *bounds;
    /** As the engine's option; 0 for 30000, UINT32_MAX for none. */
    uint32_t withdrawal_milliseconds;
    /**
     * The pool's thread ceiling for calls and releases alike; 0 for 1024 in a 64-bit process and 256 in a 32-bit one.
     * The release worker is one more thread.
     */
    uint32_t thread_ceiling;
} weivel_standard_wire_driver_options;

/** The pool thread's stack: four times what the deepest part needs (spec 10.6). */
#define WEIVEL_STANDARD_WIRE_DRIVER_STACK_BYTES (1024u * 1024u)

/**
 * Makes a driver and its engine, the engine's seed from the system's secure source.
 *
 * @return DONE; MALFORMED for NULL or a size below the first shape; BROKEN when the system gave no random bytes or no
 * thread; OUT_OF_MEMORY.
 */
WEIVEL_STANDARD_API weivel_standard_wire_engine_outcome weivel_standard_wire_driver_create(
    const weivel_standard_wire_driver_options *options, weivel_standard_wire_driver **driver);

/** The engine the driver drives, for its contracts, exports, providers, stand-ins and mirrors; NULL for NULL. */
WEIVEL_STANDARD_API weivel_standard_wire_engine *weivel_standard_wire_driver_engine(weivel_standard_wire_driver *driver);

/** The engine's calls, the table the driver uses. */
WEIVEL_STANDARD_API const weivel_standard_wire_engine_functions *weivel_standard_wire_driver_api(void);

/**
 * Listens at `endpoint` and serves `export_id` on every connection accepted, each proving `secret`.
 *
 * @return DONE; MALFORMED for a NULL argument or a secret not 32 to 256 bytes; NO_ENDPOINT when the endpoint is taken,
 * no name the platform takes, or refused by the system, NOT_TRUSTED when it is another user's or one can reach it, each
 * with `refusal` filled; OUT_OF_MEMORY.
 */
WEIVEL_STANDARD_API weivel_standard_wire_engine_outcome weivel_standard_wire_driver_listen(
    weivel_standard_wire_driver *driver, uint64_t export_id, const char *endpoint, const uint8_t *secret,
    size_t secret_length, weivel_standard_refusal *refusal);

/**
 * Connects to `endpoint` as an import proving `secret`; the handshake and the list follow on the driver's threads,
 * and each entry listed reaches `mirror`.
 *
 * @return DONE with `*connection`; MALFORMED; NO_ENDPOINT when nobody listens or the platform takes no such name,
 * NOT_TRUSTED when another user listens, REFUSED when the listener took no connection in time, each with `refusal`
 * filled; ENDED once weivel_standard_wire_driver_stop_connecting was called, `refusal` left empty; OUT_OF_MEMORY.
 */
WEIVEL_STANDARD_API weivel_standard_wire_engine_outcome weivel_standard_wire_driver_connect(
    weivel_standard_wire_driver *driver, const char *endpoint, const uint8_t *secret, size_t secret_length,
    uint64_t *connection, weivel_standard_refusal *refusal);

/**
 * Has every weivel_standard_wire_driver_connect answer ENDED from now on: one that waits for a busy endpoint within 50
 * milliseconds, one that starts later at once. It returns without waiting for them and leaves the connections made as
 * they are, so a host that stops calls it before it joins the threads its connects run on, and destroys the driver
 * after that. A connect that had opened just before still answers DONE, its connection the caller's to end. It takes a
 * lock, so it is never called from a POSIX signal handler. A no-op for NULL.
 */
WEIVEL_STANDARD_API void weivel_standard_wire_driver_stop_connecting(weivel_standard_wire_driver *driver);

/**
 * Ends a connection, an import's or one an export accepted: its transport is closed and the engine ends it in spec
 * 9.6's order.
 *
 * @return DONE; ENDED when the connection had ended, the closing of its transport among the causes, since its reader
 * may end it first; MALFORMED for an id the engine never made.
 */
WEIVEL_STANDARD_API weivel_standard_wire_engine_outcome weivel_standard_wire_driver_end(
    weivel_standard_wire_driver *driver, uint64_t connection);

/**
 * The connections the driver accepted for `export_id` and has not heard end, one whose handshake or CONNECTED record is
 * still to come included, so a host ending a run ends and waits on every one rather than only those `connected` told it
 * of. The first `capacity` ids go into `connections` and `*count` is how many there are.
 *
 * @return DONE; MALFORMED for a NULL driver or count, or NULL connections with a capacity.
 */
WEIVEL_STANDARD_API weivel_standard_wire_engine_outcome weivel_standard_wire_driver_accepted(
    weivel_standard_wire_driver *driver, uint64_t export_id, uint64_t *connections, size_t capacity, size_t *count);

/**
 * Stops listening, ends every connection, waits for every thread and destroys the engine. Every provider must have
 * been withdrawn and every mirror forgotten first, and every weivel_standard_wire_driver_connect and
 * weivel_standard_wire_driver_stop_connecting must have returned; no
 * call may be in flight, and no `serve` may still be running or unanswered. The releases the ending of the connections
 * causes still reach the host, in order, before it returns. A no-op for NULL.
 */
WEIVEL_STANDARD_API void weivel_standard_wire_driver_destroy(weivel_standard_wire_driver *driver);

#endif
