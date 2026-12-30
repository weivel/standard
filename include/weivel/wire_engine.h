#ifndef WEIVEL_STANDARD_WIRE_ENGINE_H
#define WEIVEL_STANDARD_WIRE_ENGINE_H

/**
 * @file
 * The wire engine: everything that defines or decides calls between two host processes, written once, so a language
 * moves bytes with its own I/O and maps its values at the edge, and writes no codec, frame, table, count, cap,
 * handshake or list reader of its own. The design is weivel's records spec
 * `2026-12-10-calls-between-processes-design.md`, section 10.
 *
 * Sans-I/O. The engine opens no socket or pipe, starts no thread, reads no clock and no random source, and never
 * calls the core. Time comes from its caller (`advance`), randomness too (each opening's nonce and the seed of
 * causes, which the host reads from the system's secure source, as weivel_standard_wire_stream_random does for C).
 * What the host must act on is queued as records it drains. The engine calls out three ways, each outside every lock
 * and none of which may block: `wake`, when the record queue goes from empty to holding one; `submit`, handing a call
 * it must make to the host's pool; and a connection's `try_write`, which writes what the transport takes without
 * blocking. Two calls block, only on threads the host chose: `run`, which calls a C provider through libffi, and a
 * C caller's call into a stand-in, which waits for its answer.
 *
 * Conventions, the core's: every struct handed in or out begins with `uint32_t size`, fields are only appended, a
 * zero field or one beyond `size` is its default, and a size below the first shape is MALFORMED. Every id is a `u64`,
 * never 0 and never reused while the engine lives. Strings handed in are copied before the call returns. Staged
 * bytes the engine wrote stay valid until the next call on the same area. Enums travel as `uint32_t`. An outcome a
 * binding does not know reads as a failure, never as success.
 *
 * One standard per process. A binding reaches the engine only through the table weivel_standard_wire_engine_api
 * answers, and hands that table to whatever else in the process needs the engine, so one engine, one libffi and one
 * set of tables serve the process.
 *
 * Threads. feed and end of one connection: one thread at a time. take and writable: the connection's writer thread,
 * only after an OUTGOING record. records: the one drain thread. run: a pool thread `submit` handed it to, or a FED
 * run's feeding thread once its feed returned. destroy:
 * nothing else in flight or following. Every other call: any thread. No lock is held while a provider, a release,
 * `wake`, `submit` or `try_write` runs, nor while a thread waits.
 */

#include <stddef.h>
#include <stdint.h>

#include "weivel/core.h"
#include "weivel/description.h"
#include "weivel/host.h"
#include "weivel/standard.h"
#include "weivel/standard_api.h"
#include "weivel/wire.h"

/**
 * The version of the engine's surface, apart from WEIVEL_STANDARD_WIRE_VERSION, the bytes'. It rises with each call,
 * field, record kind, staged kind or outcome appended, and with each record or call that changes shape. While the
 * engine is pre-release only this version is served (spec 10.10): a binding built for an older or a newer one gets no
 * table of the engine, the pump or the pool, and no engine. Version 11 gave the staged `call` the SERVE it is made
 * within. Version 12 appends `enter_serve` and `leave_serve`, and version 13 lets `answer` take
 * WEIVEL_STATUS_OUTCOME_UNKNOWN and `take` drop what waits. Version 14 appends the pump's `stop_connecting`,
 * the outcomes NO_ENDPOINT and NOT_TRUSTED and the reason WHY_CLOSED. Version 15 appends the reason WHY_VERSION, which
 * WHY_HANDSHAKE told before, and the export to an ENDED record and to the driver's `ended`.
 */
#define WEIVEL_STANDARD_WIRE_ENGINE_VERSION 15u

/**
 * A bit of `submit`'s `flags`: the run is a release, which is never refused (spec 9.3), so a pool takes it past its
 * ceiling, running it on the next thread that comes free, and answers 0 for it only when it has no memory to note it.
 */
#define WEIVEL_STANDARD_WIRE_ENGINE_SUBMIT_RELEASE 2u

/**
 * A bit of `submit`'s `flags`: the run is a non-blocking call `feed` read on the calling thread, into a C definition the
 * engine serves, which a host may make on that thread once `feed` returned rather than on the pool (spec 10.6), saving
 * the hand-off. A host that does so keeps the thread off its reading for as long as the call runs, and answers `waits`.
 */
#define WEIVEL_STANDARD_WIRE_ENGINE_SUBMIT_FED 4u

/** The bytes of a nonce each opening hands in. */
#define WEIVEL_STANDARD_WIRE_ENGINE_NONCE_BYTES 32u

/** How a call ended. Append-only. */
typedef enum weivel_standard_wire_engine_outcome {
    WEIVEL_STANDARD_WIRE_ENGINE_DONE = 0,
    /** Nothing waits: no record, no bytes, no deadline. */
    WEIVEL_STANDARD_WIRE_ENGINE_NONE = 1,
    /** The area's out region cannot hold the next whole record or value; `needed` says how many bytes. */
    WEIVEL_STANDARD_WIRE_ENGINE_SPACE = 2,
    /** The connection or reference named has ended or been let go; the call did nothing. */
    WEIVEL_STANDARD_WIRE_ENGINE_ENDED = 3,
    /** A bound, a cap or a nonce refused it. */
    WEIVEL_STANDARD_WIRE_ENGINE_REFUSED = 4,
    /** A wrong call: NULL, a size below the first shape, an unknown id, staged bytes that are not the part. */
    WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED = 5,
    /** Nothing changed. */
    WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY = 6,
    /** feed only: done, and the connection's queues are past their high-water mark; stop reading until RESUME. */
    WEIVEL_STANDARD_WIRE_ENGINE_PAUSE = 7,
    /** The pump's `listen` and `connect` only: the endpoint could not be listened at or connected to. */
    WEIVEL_STANDARD_WIRE_ENGINE_NO_ENDPOINT = 8,
    /** The pump's `listen` and `connect` only: the endpoint is another user's, or another user can reach it. */
    WEIVEL_STANDARD_WIRE_ENGINE_NOT_TRUSTED = 9
} weivel_standard_wire_engine_outcome;

typedef struct weivel_standard_wire_engine weivel_standard_wire_engine;

/**
 * Memory the binding owns, which the engine reads and writes in place: the binding stages inputs and answers in `in`,
 * and the engine writes records and staged values into `out`, setting `out_length`. One area per thread that calls
 * with one. First shape ends at `out_length`.
 */
typedef struct weivel_standard_wire_engine_area {
    uint32_t size;
    const uint8_t *in;
    size_t in_capacity;
    uint8_t *out;
    size_t out_capacity;
    size_t out_length;
    /**
     * How many staged bytes `in` holds; 0 for `in_capacity`. A staged part must fill exactly these, and a length past
     * `in_capacity` is MALFORMED.
     */
    size_t in_length;
} weivel_standard_wire_engine_area;

/** The engine's bounds (spec section 9.7); zero, or a field beyond `size`, takes C's default. First shape: `size`. */
typedef struct weivel_standard_wire_engine_bounds {
    uint32_t size;
    /** Handles, definitions and held answers one side hands across on one connection; default 4096. */
    uint32_t entries;
    /** Stand-ins one side holds of one connection; default 4096. */
    uint32_t stand_ins;
    /** Answers with no release a mirror keeps; default 65536. */
    uint32_t kept_answers;
    /** Distinct received descriptions per connection; default 256. */
    uint32_t descriptions;
    /** Blocking calls served per connection; default 16. */
    uint32_t blocking_per_connection;
    /** Blocking calls served per export or import; default 64. */
    uint32_t blocking_per_export;
    /** Non-blocking calls served per connection; default 64. */
    uint32_t nonblocking_per_connection;
    /** Non-blocking calls served per export or import; default 256. */
    uint32_t nonblocking_per_export;
    /** Feed-made frames in a connection's outgoing queue: high water 48, bound 64. */
    uint32_t feed_frames_high;
    uint32_t feed_frames_bound;
    /** Records queued for one connection: high water 768, bound 1024. */
    uint32_t records_high;
    uint32_t records_bound;
    /** Stand-ins kept until destroy per program; default 16384. */
    uint32_t kept_stand_ins;
    /** Bytes of answers with no release a mirror keeps; default 16 MiB. */
    uint64_t kept_answer_bytes;
    /**
     * Every frame in a connection's outgoing queue, whoever made it. The high water is by default twice the blocking
     * and non-blocking calls per connection together (160), room for every call either side may have open; the bound is
     * eight fifths of that or of a larger high water given (256). A host that gives them keeps the high water at no
     * less than that, or two sides whose calls and answers wait for each other pause and wait for ever, and the bound
     * above the high water, or the connection ends where it should pause. A served call's answer, a refusal within the
     * connection's caps among them, holds its place among the connection's served calls until it is written, so a peer
     * that never reads stops being served, and one keeping to those caps never fills the queue of feed-made frames with
     * refusals. A frame giving back what the connection holds, a release or the answer to a withdrawal, is not counted:
     * what the connection holds bounds it, and two sides that paused for what they owe each other would wait for ever.
     */
    uint32_t frames_high;
    uint32_t frames_bound;
    /** Distinct received descriptions the program keeps; default 1024. */
    uint32_t program_descriptions;
} weivel_standard_wire_engine_bounds;

/** Called when the record queue goes from empty to holding one. Never blocks, never calls the engine back. */
typedef void (*weivel_standard_wire_engine_wake)(void *context);

/**
 * Hands the call `run` to a thread of the pool at once, which calls `run` with it. `flags` is 1 when the call may
 * block, plus WEIVEL_STANDARD_WIRE_ENGINE_SUBMIT_RELEASE for a release. Answers 1, or 0 at the pool's thread
 * ceiling, which the engine then answers REFUSED; a release answered 0 waits in the engine until another run ends or
 * the host calls `advance`. Never runs the call itself and never blocks.
 */
typedef int (*weivel_standard_wire_engine_submit)(void *context, uint64_t run, uint32_t flags);

/**
 * Called on a thread about to wait in the engine for what only a connection's reading can bring: a stand-in call's
 * answer, or a release's wait for the calls into what the handle's call lent. A host that makes FED runs on its reader
 * hands that reading to another thread here when the waiting thread is one, so the wait never waits on itself; it
 * answers 0 only when no thread can be had for it, and the call is then refused without being sent, or the release
 * does not wait and the engine logs a warning. Asked only when a wait is needed. It must not wait on the engine, a
 * record or a drain; it may take a lock of the host's own that is held only for a bounded time, and start a thread.
 * NULL answers 1 every time.
 */
typedef int (*weivel_standard_wire_engine_waits)(void *context);

/** Writes what the transport takes of `bytes` without blocking and answers how many, 0 when it would block. */
typedef size_t (*weivel_standard_wire_engine_try_write)(void *context, const uint8_t *bytes, size_t length);

/**
 * Tells a connection's host, in place of an OUTGOING or RESUME record, that its writer takes over or its paused reading
 * may read again: `kind` is that record's. Called on the thread that made it, holding no lock of the engine's, and
 * counted as a run in flight, so never after the connection's ENDED record, which waits for every call to return. The
 * end calls it once with OUTGOING, on which `take` answers ENDED; an OUTGOING or RESUME already on its way when the end
 * began may still arrive after that one. It must not wait on the engine, a record or a drain; it may take a lock of
 * the host's own that is held only for a bounded time.
 */
typedef void (*weivel_standard_wire_engine_signal)(void *context, uint32_t kind);

/** What create takes. First shape ends at `seed`. */
typedef struct weivel_standard_wire_engine_options {
    uint32_t size;
    /** WEIVEL_STANDARD_WIRE_ENGINE_VERSION as the binding was built. */
    uint32_t version;
    /** NULL for every default. Copied. */
    const weivel_standard_wire_limits *limits;
    /** NULL for every default. Copied. */
    const weivel_standard_wire_engine_bounds *bounds;
    weivel_standard_wire_engine_wake wake;
    void *wake_context;
    weivel_standard_wire_engine_submit submit;
    void *submit_context;
    /** From the system's secure source: the causes a call carries are drawn from it. */
    uint64_t seed;
    /**
     * How long a withdrawn provider waits for its importers before their connections are ended, in milliseconds; 0
     * for the default, 30000, and UINT32_MAX for none.
     */
    uint32_t withdrawal_milliseconds;
    weivel_standard_wire_engine_waits waits;
    void *waits_context;
} weivel_standard_wire_engine_options;

/** Which side of the handshake a connection is. */
typedef enum weivel_standard_wire_engine_role {
    WEIVEL_STANDARD_WIRE_ENGINE_ROLE_ACCEPTED = 1,
    WEIVEL_STANDARD_WIRE_ENGINE_ROLE_CONNECTED = 2
} weivel_standard_wire_engine_role;

/** What open takes. First shape ends at `try_write_context`. */
typedef struct weivel_standard_wire_engine_opening {
    uint32_t size;
    /** A weivel_standard_wire_engine_role. */
    uint32_t role;
    /** The export the connection serves, or 0 for an import, which reads a list. */
    uint64_t export_id;
    /** The session's secret, 32 to 256 bytes. Copied. */
    const uint8_t *secret;
    size_t secret_length;
    /** WEIVEL_STANDARD_WIRE_ENGINE_NONCE_BYTES from the system's secure source. Copied. */
    const uint8_t *nonce;
    /** How long the handshake, and an import's wait for the list, may take; 0 for 5000. */
    uint32_t deadline_milliseconds;
    int64_t now;
    weivel_standard_wire_engine_try_write try_write;
    void *try_write_context;
    /**
     * Called with `try_write_context`, so the connection's OUTGOING and RESUME never wait in the record queue for a
     * drain; NULL for those records. Engine version 10.
     */
    weivel_standard_wire_engine_signal signal;
} weivel_standard_wire_engine_opening;

/** How a provider is served. */
typedef enum weivel_standard_wire_engine_serving {
    /** `definition` is a C definition laid out by the contract; the engine calls it through libffi on the pool. */
    WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE = 1,
    /** Each call reaches the binding as a SERVE record with staged inputs, answered with `answer`. */
    WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST = 2,
    /**
     * As HOST, the call laid out in C memory: a SERVE record's native arguments are an array with one pointer per
     * parameter after the context, each pointing at that parameter's value as libffi passes it, inputs decoded and
     * every answer's pointer at an empty place the binding writes before `answer`. What it answered is released through
     * RELEASE records, the token released being the answer's pointer; a handle once the other side releases it.
     */
    WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST_NATIVE = 3
} weivel_standard_wire_engine_serving;

/**
 * One provider an export serves: a plugin's implementation of every capability of the export it provides, listed
 * together and withdrawn together, so an importer stands one mirror for it. First shape ends at `token`, which names one
 * capability in `capability` and `definition`; `capability_count` above 0 names `capabilities` and `definitions` in
 * their place. An export takes one provider per import name and identity until it is withdrawn.
 */
typedef struct weivel_standard_wire_engine_provider {
    uint32_t size;
    const char *capability;
    const char *import_name;
    const char *identity;
    /** A weivel_standard_wire_engine_serving. */
    uint32_t serving;
    /** ENGINE: the C definition. It must stay valid until PROVIDER_IDLE. */
    const void *definition;
    /** HOST: the binding's name for the provider, carried by its SERVE records. */
    uint64_t token;
    /** The capabilities, each once, every one of them the export's; read when `capability_count` is above 0. */
    const char *const *capabilities;
    /** ENGINE: the C definition of each capability, in `capabilities`' order; each must stay valid until PROVIDER_IDLE. */
    const void *const *definitions;
    size_t capability_count;
} weivel_standard_wire_engine_provider;

/** What adopt turns into a reference. */
typedef enum weivel_standard_wire_engine_adopted {
    WEIVEL_STANDARD_WIRE_ENGINE_ADOPT_DEFINITION = 1,
    WEIVEL_STANDARD_WIRE_ENGINE_ADOPT_HANDLE = 2
} weivel_standard_wire_engine_adopted;

/** An object of the binding's language a staged value can carry. First shape ends at `handle_type`. */
typedef struct weivel_standard_wire_engine_adoption {
    uint32_t size;
    /** A weivel_standard_wire_engine_adopted. */
    uint32_t kind;
    uint64_t token;
    /**
     * A DEFINITION's description, checked, which must outlive the reference. The definition is lent like a C one, and
     * each call into it from across reaches the binding as a SERVE record naming `token`.
     */
    const weivel_standard_description *description;
    /** A DEFINITION's offered operations, `ceil(n / 8)` bytes; NULL for every one. */
    const uint8_t *offered;
    size_t offered_length;
    /** A HANDLE's type, as the description names it. Copied. */
    const char *handle_type;
} weivel_standard_wire_engine_adoption;

/**
 * The records a binding drains (spec 10.4). Kinds are never reused; 4 is no kind. A record may grow at its end, so a
 * reader takes the fields it knows and ignores what follows them within the record's length.
 */
typedef enum weivel_standard_wire_engine_record_kind {
    /**
     * `u64` call, `u32` status, then on OK a `u64` reference for each answer that crosses with a held id, in order (the
     * held answer, which `release` releases across; 0 when the peer holds none), and the staged answers; the refusal on
     * REFUSED; nothing otherwise.
     */
    WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ANSWERED = 1,
    /**
     * `u64` call, `u64` token, `u32` capability, `u32` operation, `u32` blocking, `u64` native arguments or 0, then
     * staged inputs. The capability is its index in the provider's list (0 for a provider of one capability and for an
     * adopted definition), and the operation is that capability's. The call is what `answer` names; the binding answers
     * every SERVE it is handed, a connection's end included. When a connection drops, each call it served whose
     * operation a cancel of the description names is cancelled by a SERVE of the cancelling operation, never blocking,
     * its inputs copied from the running call's; the engine ignores its status and releases what it answered or
     * refused, and the drop waits out the running call as before.
     */
    WEIVEL_STANDARD_WIRE_ENGINE_RECORD_SERVE = 2,
    /**
     * `u64` token, `u64` connection, `u32` capability, `u32` operation, `u64` token released: run the release
     * `operation` of the provider's capability on what it answered. The connection is the one whose holding ends,
     * never 0: every RELEASE comes of a call served over a connection, its answer failing to cross or released by the
     * peer, or ended with the connection, and is queued before that connection's ENDED. The capability is its index in
     * the provider's list, as a SERVE's, so two capabilities of one provider answering the same handle number are told
     * apart. For a HOST provider the token released is the adopted handle's token, for HOST_NATIVE the answer's
     * pointer.
     */
    WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RELEASE = 3,
    /**
     * One provider another program lists, every capability of it this side holds a contract alike for: `u64`
     * connection, `u64` mirror, the import name and identity, `u32` count, then per capability `u64` entry (the
     * reference stand_in takes), the capability, `u32` n and the mask.
     */
    WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR = 5,
    /** `u64` mirror. */
    WEIVEL_STANDARD_WIRE_ENGINE_RECORD_WITHDRAWN = 6,
    /** `u64` token, `u64` reference, `u64` generation. */
    WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LET_GO = 7,
    /**
     * `u64` connection, `u32` why, the detail, a refused handshake's own with both versions when they differ, `u64` the
     * export an accepted connection served, 0 for an import.
     */
    WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ENDED = 8,
    /** `u64` provider. */
    WEIVEL_STANDARD_WIRE_ENGINE_RECORD_PROVIDER_IDLE = 9,
    /** `u32` set, `i64` at. */
    WEIVEL_STANDARD_WIRE_ENGINE_RECORD_DEADLINE = 10,
    /** `u32` level, the text. */
    WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LOG = 11,
    /** `u64` connection: frames wait to be written, or the connection began ending, which `take` then answers. */
    WEIVEL_STANDARD_WIRE_ENGINE_RECORD_OUTGOING = 12,
    /** `u64` connection. */
    WEIVEL_STANDARD_WIRE_ENGINE_RECORD_CONNECTED = 13,
    /** `u64` connection. */
    WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RESUME = 14,
    /**
     * `u64` connection, `u32` providers: the connection's list was read whole, after the MIRROR record of each of
     * those providers; queued for an empty list too, so a host waits for this and never for a time.
     */
    WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LISTED = 15,
    /**
     * `u64` connection: every cancel the connection's drop queued (spec 9.12) has finished, whatever it answered,
     * refused or let go unrun, a drop that queued none included. Queued once per end, after the last of those cancels
     * finished and before the connection's ENDED, so a host ending a run waits for this and never for a time (rev 59).
     * A call the drop cancelled may still run on: ENDED waits for it, this does not.
     */
    WEIVEL_STANDARD_WIRE_ENGINE_RECORD_CANCELS_RAN = 16
} weivel_standard_wire_engine_record_kind;

/** How an entry's contract compares with this side's; only an entry of OK reaches a MIRROR record, the rest are logged. */
typedef enum weivel_standard_wire_engine_verdict {
    WEIVEL_STANDARD_WIRE_ENGINE_VERDICT_OK = 0,
    /** No contract was handed in for the capability. */
    WEIVEL_STANDARD_WIRE_ENGINE_VERDICT_UNKNOWN = 1,
    /** The contract handed in has another fingerprint. */
    WEIVEL_STANDARD_WIRE_ENGINE_VERDICT_DIFFERENT = 2
} weivel_standard_wire_engine_verdict;

/** What the host made of a MIRROR record. */
typedef enum weivel_standard_wire_engine_mirror_outcome {
    WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_ACTIVE = 1,
    /** The mirror is forgotten at once: its stand-ins answer REFUSED without crossing, and it is never reported again. */
    WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_REFUSED = 2
} weivel_standard_wire_engine_mirror_outcome;

/**
 * Why a connection ended, an ENDED record's `why`. A published reason keeps its number, and none is reused. A reader
 * takes one it does not know as it takes WHY_PROTOCOL: the connection is over, and the detail says the rest for a log.
 */
typedef enum weivel_standard_wire_engine_why {
    /** This side ended it: its host, or the driver or pump that stops. */
    WEIVEL_STANDARD_WIRE_ENGINE_WHY_HOST = 1,
    /** The handshake refused the peer, for anything but its version. */
    WEIVEL_STANDARD_WIRE_ENGINE_WHY_HANDSHAKE = 2,
    /** The peer sent bytes the wire refuses. */
    WEIVEL_STANDARD_WIRE_ENGINE_WHY_PROTOCOL = 3,
    /** A deadline passed: the handshake's, the list's, or a withdrawn provider's. */
    WEIVEL_STANDARD_WIRE_ENGINE_WHY_DEADLINE = 4,
    /** A queue passed its hard bound. */
    WEIVEL_STANDARD_WIRE_ENGINE_WHY_BOUND = 5,
    /** Memory ran out for bytes the peer sent or for a frame it waits for, so no call waits for a lost answer. */
    WEIVEL_STANDARD_WIRE_ENGINE_WHY_MEMORY = 6,
    /** The other side closed the transport, or it broke. */
    WEIVEL_STANDARD_WIRE_ENGINE_WHY_CLOSED = 7,
    /** The two sides speak different versions of the wire. */
    WEIVEL_STANDARD_WIRE_ENGINE_WHY_VERSION = 8
} weivel_standard_wire_engine_why;

/** A LOG record's level. */
typedef enum weivel_standard_wire_engine_level {
    WEIVEL_STANDARD_WIRE_ENGINE_INFO = 1,
    WEIVEL_STANDARD_WIRE_ENGINE_WARNING = 2
} weivel_standard_wire_engine_level;

/** Every call of the engine, in spec 10.3's order. First shape ends at `forget`. */
typedef struct weivel_standard_wire_engine_functions {
    uint32_t size;
    /** The version the table was made for: the binding's, or the library's when that is lower. */
    uint32_t version;

    /**
     * Makes an engine.
     *
     * @return DONE; MALFORMED for NULL, a size below the first shape, a version above the library's, a NULL `submit`;
     * OUT_OF_MEMORY.
     */
    weivel_standard_wire_engine_outcome (*create)(const weivel_standard_wire_engine_options *options,
                                                  weivel_standard_wire_engine **engine);
    /**
     * Frees the engine and its stand-ins' closures: every connection ended, every provider idle, nothing in flight.
     * A run never made or answered is dropped, and no callback is called. While a connection has such a run its end
     * never finishes: no handle and no kept answer of that whole connection is released, those the other side
     * released before that the run held back included, and neither ENDED nor its provider's PROVIDER_IDLE comes. A
     * binding that wants its handles back answers or refuses every SERVE first.
     */
    weivel_standard_wire_engine_outcome (*destroy)(weivel_standard_wire_engine *engine);
    /** Takes the time, ending what ran past its deadline; `pending` the records queued after. */
    weivel_standard_wire_engine_outcome (*advance)(weivel_standard_wire_engine *engine, int64_t now,
                                                   uint32_t *pending);
    /** The earliest deadline, or NONE. */
    weivel_standard_wire_engine_outcome (*next_deadline)(weivel_standard_wire_engine *engine, int64_t *deadline);
    /** Marks the calling thread as an event loop of the engine (1), or unmarks it (0). */
    weivel_standard_wire_engine_outcome (*mark_thread)(weivel_standard_wire_engine *engine, uint32_t mark);
    /** Moves queued records, whole, into the area's out region; NONE when none waits. */
    weivel_standard_wire_engine_outcome (*records)(weivel_standard_wire_engine *engine,
                                                   weivel_standard_wire_engine_area *area, uint32_t *count,
                                                   uint32_t *pending);

    /** Hands in the contract a loaded library publishes for `capability`; it must outlive the engine. */
    weivel_standard_wire_engine_outcome (*contract)(weivel_standard_wire_engine *engine, const char *capability,
                                                    const weivel_standard_description *description,
                                                    weivel_standard_refusal *refusal);
    /** Registers one export of the plan. */
    weivel_standard_wire_engine_outcome (*export_capabilities)(weivel_standard_wire_engine *engine,
                                                               const weivel_standard_host_export *planned,
                                                               uint64_t *export_id);
    /** Adds an implementation to an export, listed on every connection from now on. */
    weivel_standard_wire_engine_outcome (*provide)(weivel_standard_wire_engine *engine, uint64_t export_id,
                                                   const weivel_standard_wire_engine_provider *provider,
                                                   uint64_t *provider_id);
    /** Stops new calls into the provider and withdraws it from every connection; PROVIDER_IDLE follows. */
    weivel_standard_wire_engine_outcome (*withdraw)(weivel_standard_wire_engine *engine, uint64_t provider_id);

    /** Starts a connection on a transport the host holds. */
    weivel_standard_wire_engine_outcome (*open)(weivel_standard_wire_engine *engine,
                                                const weivel_standard_wire_engine_opening *opening,
                                                uint64_t *connection);
    /**
     * Takes bytes as the transport read them, any piece of any number of frames, and does all they ask in wire
     * order. Records go to the area only while none is queued before them; `area` may be NULL.
     *
     * @return DONE; PAUSE; ENDED when the bytes ended the connection or it had ended; MALFORMED; OUT_OF_MEMORY.
     */
    weivel_standard_wire_engine_outcome (*feed)(weivel_standard_wire_engine *engine, uint64_t connection,
                                                const uint8_t *bytes, size_t length,
                                                weivel_standard_wire_engine_area *area, uint32_t *count,
                                                uint32_t *pending);
    /**
     * Copies what waits to be written into `to`; NONE when nothing does. A call any byte of which was copied counts as
     * begun to leave: it is answered OUTCOME_UNKNOWN when its connection ends unanswered, any other REFUSED. For a
     * transport the other side stopped reading, `to` NULL drops what waits as never sent and answers NONE. The writer
     * thread only.
     *
     * @return DONE; NONE; ENDED once the connection began ending, however it began, on which the binding ends its
     * transport at once (a POSIX shutdown, or its equivalent), so the other side hears the end while this side still
     * waits out the calls in flight before ENDED.
     */
    weivel_standard_wire_engine_outcome (*take)(weivel_standard_wire_engine *engine, uint64_t connection,
                                                uint8_t *to, size_t capacity, size_t *length, size_t *needed);
    /** The writer drained the transport: writing is combining again. */
    weivel_standard_wire_engine_outcome (*writable)(weivel_standard_wire_engine *engine, uint64_t connection);
    /** The transport closed or the host ends the connection: spec 9.6's order. */
    weivel_standard_wire_engine_outcome (*end)(weivel_standard_wire_engine *engine, uint64_t connection,
                                               uint32_t why, uint32_t *pending);

    /** Turns an object of the binding's language into a reference. */
    weivel_standard_wire_engine_outcome (*adopt)(weivel_standard_wire_engine *engine,
                                                 const weivel_standard_wire_engine_adoption *adoption,
                                                 uint64_t *reference, uint64_t *generation);
    /**
     * Calls `operation` of a mirror or a received definition with inputs staged in the area. `within` is the call of
     * the SERVE whose handler makes this call, so it carries that SERVE's cause (spec 10.7); 0 for a call the binding
     * starts on its own, or a SERVE already answered, which carry the calling thread's cause or a fresh one.
     */
    weivel_standard_wire_engine_outcome (*call)(weivel_standard_wire_engine *engine,
                                                weivel_standard_wire_engine_area *area, uint64_t target,
                                                uint32_t operation, uint64_t within, uint64_t *call);
    /** Calls `operation` of a local C definition with staged inputs, on the pool. */
    weivel_standard_wire_engine_outcome (*invoke)(weivel_standard_wire_engine *engine,
                                                  weivel_standard_wire_engine_area *area, const void *definition,
                                                  const weivel_standard_description *description,
                                                  uint32_t operation, uint64_t *call);
    /**
     * Answers a SERVE record with its status and the answers or refusal staged in the area. The answers may name only
     * handles the binding adopted. MALFORMED for a call no queued SERVE record named, and for an answer that does not
     * stage, which leaves the call waiting for a correct answer.
     */
    weivel_standard_wire_engine_outcome (*answer)(weivel_standard_wire_engine *engine,
                                                  weivel_standard_wire_engine_area *area, uint64_t call,
                                                  uint32_t status);
    /**
     * Ends the binding's holding of a reference it was handed: an adopted handle, a handle or a held answer the peer
     * answered (released across as its release operation), a description, or a received definition (ending what calls
     * into it answered). A description handed again on one connection is the same reference, released once per
     * handing. ENDED for a reference whose handle was freed by a forget or an end, as for one already released.
     *
     * A connection holds at most 4096 references made for it and the program 65536; a part that would pass either
     * bound does not stage.
     */
    weivel_standard_wire_engine_outcome (*release)(weivel_standard_wire_engine *engine, uint64_t reference,
                                                   uint32_t *pending);
    /** The laid-out description of a received DESCRIPTION reference, valid while the reference is held. */
    weivel_standard_wire_engine_outcome (*description)(weivel_standard_wire_engine *engine, uint64_t reference,
                                                       const weivel_standard_description **description);

    /** A C definition standing for `reference`, the same pointer every time, callable until destroy. */
    weivel_standard_wire_engine_outcome (*stand_in)(weivel_standard_wire_engine *engine, uint64_t reference,
                                                    const void **definition);
    /** 1 for a pointer stand_in made, else 0. */
    int (*is_stand_in)(weivel_standard_wire_engine *engine, const void *definition);
    /** Makes the call `submit` handed over, on the calling thread. */
    weivel_standard_wire_engine_outcome (*run)(weivel_standard_wire_engine *engine, uint64_t run,
                                               weivel_standard_wire_engine_area *area, uint32_t *pending);

    /** Reports what the host made of a MIRROR record: a weivel_standard_wire_engine_mirror_outcome. */
    weivel_standard_wire_engine_outcome (*mirrored)(weivel_standard_wire_engine *engine, uint64_t mirror,
                                                    uint32_t outcome);
    /** The host released a mirror plugin: what is still held of it is released across. */
    weivel_standard_wire_engine_outcome (*forget)(weivel_standard_wire_engine *engine, uint64_t mirror);
    /**
     * Before a SERVE's handler calls C synchronously: the calling thread's calls into stand-ins carry the cause of the
     * SERVE `call` names, as `within` gives a staged `call` its cause (spec 10.7), until `leave_serve` hands back
     * `*previous`, the thread's cause before. A SERVE answered after the enter keeps its cause on the thread until the
     * leave. For 0, a SERVE already answered or one never handed out, the thread's cause is left as it was. The enter
     * and its leave are made on the same thread. Engine version 12.
     *
     * @return DONE once the thread carries the SERVE's cause; NONE when its cause is left as it was; MALFORMED for
     * NULL.
     */
    weivel_standard_wire_engine_outcome (*enter_serve)(weivel_standard_wire_engine *engine, uint64_t call,
                                                       uint64_t *previous);
    /**
     * After the handler's C call returned, on the thread that entered: the thread carries `previous` again, as
     * `enter_serve` handed it out.
     */
    weivel_standard_wire_engine_outcome (*leave_serve)(weivel_standard_wire_engine *engine, uint64_t previous);
} weivel_standard_wire_engine_functions;

/**
 * The engine's calls, for a binding built against `version`: NULL for any version but the library's
 * own.
 */
WEIVEL_STANDARD_API const weivel_standard_wire_engine_functions *weivel_standard_wire_engine_api(uint32_t version);

#endif
