#ifndef WEIVEL_STANDARD_WIRE_ENGINE_INTERNAL_H
#define WEIVEL_STANDARD_WIRE_ENGINE_INTERNAL_H

/**
 * @file
 * What the engine's sources share. The lock order (spec 10.6): a connection's lock, then at most a leaf; the engine's
 * registry lock is never held with a connection's; the leaves (the record queue, the counts, the references, the
 * runs, a waiting call's slot) never take another lock. A leaf lock stands where the spec names an atomic.
 */

#include "weivel/wire_endpoint.h"
#include "weivel/wire_engine.h"

#include <ffi.h>

#include "closures_internal.h"
#include "lock.h"
#include "wire_contract.h"
#include "wire_staged_codec.h"

typedef weivel_standard_wire_engine_outcome engine_outcome;
typedef struct engine engine;
typedef struct engine_connection engine_connection;
typedef struct engine_stand_in engine_stand_in;

#define ENGINE_NONCE_HISTORY 64u
#define ENGINE_PROOF_BYTES 32u
#define ENGINE_HANDSHAKE_FRAME_LIMIT (WEIVEL_STANDARD_WIRE_HEADER_SIZE + 128u)
#define ENGINE_LOGS_PER_SECOND_UNPROVEN 16u
#define ENGINE_DEFAULT_DEADLINE 5000u
#define ENGINE_DEFAULT_WITHDRAWAL 30000u

/** The bounds with every default filled. */
typedef struct engine_bounds {
    uint32_t entries;
    uint32_t stand_ins;
    uint32_t kept_answers;
    uint32_t descriptions;
    uint32_t blocking_per_connection;
    uint32_t blocking_per_export;
    uint32_t nonblocking_per_connection;
    uint32_t nonblocking_per_export;
    uint32_t feed_frames_high;
    uint32_t feed_frames_bound;
    uint32_t records_high;
    uint32_t records_bound;
    uint32_t kept_stand_ins;
    uint64_t kept_answer_bytes;
    uint32_t frames_high;
    uint32_t frames_bound;
    uint32_t program_descriptions;
} engine_bounds;

/** One operation's C call shape, prepared once per description. */
typedef weivel_standard_signature engine_signature;

/**
 * A description made ready to call and stand in for: its wire contract and one signature per operation. Made once per
 * description and kept until destroy, since a stand-in made from it lives as long.
 */
typedef struct engine_shape {
    struct engine_shape *next;
    const weivel_standard_description *description;
    /** Owned when the shape made it from a received description; NULL for one a library publishes. */
    weivel_standard_description *owned_description;
    const weivel_standard_wire_contract *wire;
    /** Owned when this shape made the contract; NULL for a nested one its parent owns. */
    weivel_standard_wire_contract *owned_wire;
    const weivel_standard_described_type *definition;
    size_t context_offset;
    engine_signature *signatures;
    size_t operation_count;
    /** Stand-ins made of it and not yet freed, pooled ones aside; guarded by the counts lock. */
    uint32_t users;
} engine_shape;

/** A received description a connection's stand-ins use, and how many of them do. */
typedef struct engine_description_use {
    engine_shape *shape;
    uint32_t stand_ins;
} engine_description_use;

/** A contract handed in for a capability. */
typedef struct engine_contract {
    struct engine_contract *next;
    char *capability;
    engine_shape *shape;
    uint8_t fingerprint[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES];
    uint32_t operation_count;
} engine_contract;

typedef struct engine_export {
    struct engine_export *next;
    uint64_t id;
    /** Calls served on all its connections, guarded by the counts lock. */
    uint32_t served_blocking;
    uint32_t served_nonblocking;
    char **capabilities;
    size_t capability_count;
} engine_export;

/**
 * One provider an export serves, the id a host names it by: every capability one provide call handed in, listed
 * together and withdrawn together, its PROVIDER_IDLE queued once every one of them is idle.
 */
typedef struct engine_provider_group {
    uint64_t id;
    /** Guarded by the counts lock. */
    uint32_t idle_queued;
    struct engine_provider **members;
    size_t member_count;
} engine_provider_group;

/** One implementation an export serves: one capability of a provider group. */
typedef struct engine_provider {
    struct engine_provider *next;
    uint64_t id;
    engine_provider_group *group;
    engine_export *export;
    engine_contract *contract;
    char *import_name;
    char *identity;
    uint32_t serving;
    const void *definition;
    uint64_t token;
    /** Its index in the provider's list of capabilities, which its SERVE records carry. */
    uint32_t capability_index;
    uint8_t *offered;
    size_t offered_length;
    /** Guarded by the counts lock. */
    uint32_t withdrawn;
    uint32_t idle_queued;
    /** Calls into it in flight and releases it still owes, guarded by the counts lock. */
    uint64_t in_flight;
    /** Connections that listed it and have neither answered its withdrawal nor ended. */
    uint64_t listing;
    /** Guarded by the counts lock. */
    int64_t withdrawal_deadline;
} engine_provider;

/** What kind of thing an entry or a reference names. */
typedef enum engine_thing {
    THING_HANDLE = 1,
    THING_DEFINITION = 2,
    THING_HELD_ANSWER = 3
} engine_thing;

/**
 * A holding's call carries whose call it is, since both sides number their calls from 1: this side's own calls have
 * ENGINE_OWN_CALL set, the other side's do not. A RELEASE frame carries the bare id.
 */
#define ENGINE_OWN_CALL (UINT64_C(1) << 63)

/**
 * What a definition entry is as a target holdings are attached to: entry ids are per connection, so they are marked
 * apart from the engine-wide ids of providers, mirrors and stand-ins.
 */
#define ENGINE_ENTRY_TARGET(id) ((id) | (UINT64_C(1) << 62))

/** A RELEASE frame's byte saying which side numbered the call it names. */
typedef enum engine_numbered_by {
    NUMBERED_BY_RECEIVER = 1,
    NUMBERED_BY_SENDER = 2
} engine_numbered_by;

/** How many holdings of an entry or a stand-in came from one call. */
typedef struct engine_holding {
    struct engine_holding *next;
    uint64_t call;
    uint32_t count;
    /** For a definition lent to this side: the target it was handed to, or 0 when handles of the call keep it. */
    uint64_t attached_to;
    /** 1 once the binding released the handle of the lending call; calls are refused once every holding is. */
    uint32_t refused;
} engine_holding;

/**
 * What this side handed across on a connection, under an id of its own. A definition is one entry per pointer and
 * description, counted; a handle and a held answer one per occurrence.
 */
typedef struct engine_entry {
    struct engine_entry *next;
    uint64_t id;
    uint32_t thing;
    void *pointer;
    engine_shape *shape;
    /** A handle's type, the contract's own text. */
    const char *handle_type;
    /** The provider that answered it, which its release is called through; NULL for a definition of this side. */
    engine_provider *provider;
    /** The definition a handle's or a held answer's release is called through. */
    const void *definition;
    /** A definition entry's count. */
    uint32_t count;
    engine_holding *holdings;
    /** Calls in flight: into a definition, or handed a handle. */
    uint32_t calls;
    /** A handle: 1 once the other side released it, so no further call finds it and the last one releases it. */
    uint32_t released;
    /** A held answer: its operation's release, and the decoded storage blocks it keeps; a handle: its release. */
    size_t release;
    void **storages;
    size_t storage_count;
    /** The definitions a held answer's bytes carried, each subtracted at its release. */
    uint64_t *carried;
    size_t carried_count;
    /** A handle answered by a call that lent definitions: that call's id on the other side. */
    uint64_t lending_call;
    /** The target an answered definition or handle belongs to (an entry index or a definition id), for withdrawal. */
    uint64_t target;
} engine_entry;

/** The kinds of object a reference names. */
typedef enum engine_reference_kind {
    REFERENCE_MIRROR = 1,
    REFERENCE_STAND_IN = 2,
    REFERENCE_HANDLE = 3,
    REFERENCE_HELD_ANSWER = 4,
    REFERENCE_DESCRIPTION = 5,
    REFERENCE_ADOPTED = 6
} engine_reference_kind;

/** What a stand-in's calls go to. */
typedef enum engine_stand_in_backend {
    /** A mirror's capability: CALL into a list entry. */
    BACKEND_ENTRY = 1,
    /** A definition the other side handed across: DEFINITION_CALL into its id. */
    BACKEND_DEFINITION = 2,
    /** A definition the binding adopted: SERVE records. */
    BACKEND_HOST = 3
} engine_stand_in_backend;

/**
 * A C definition standing for something across: its struct, laid out by its shape, holds one libffi closure per
 * operation. Never freed before destroy (S10): let go, it answers REFUSED.
 */
struct engine_stand_in {
    struct engine_stand_in *next_kept;
    engine *engine;
    engine_shape *shape;
    void *definition;
    /** The definition's struct and its closures, laid out over the shape's signatures. */
    weivel_standard_closures *closures;
    uint32_t backend;
    uint64_t reference;
    /** Guarded by the counts lock: 1 while it may be called, and its calls in flight. */
    uint32_t held;
    uint32_t calls;
    /** Guarded by the connection's lock. */
    engine_connection *connection;
    uint64_t target;
    uint8_t *offered;
    uint32_t count;
    engine_holding *holdings;
    struct engine_stand_in *next_on_connection;
    /** Answers with no release the stand-in keeps until it is retired. */
    void **kept;
    size_t kept_count;
    size_t kept_capacity;
    uint64_t kept_bytes;
    /** 1 once its holdings reached 0 while a call into it was in flight: the last call out retires it. */
    uint32_t retire_when_idle;
    /** 1 while it lies in the engine's pool, its memory waiting to stand in again. */
    uint32_t pooled;
    /** 1 while it counts among its shape's users, as every stand-in but a pooled one does. */
    uint32_t counted_in_shape;
    uint64_t token;
    /** For a mirror's stand-in: the mirror. */
    struct engine_mirror *mirror;
    /** For a definition the binding adopted: the HOST provider its calls are served by, carrying its token. */
    engine_provider *host;
};

/** A handle the other side answered, as this side's consumers hold it: its address is the pointer they hold. */
typedef struct engine_received_handle {
    struct engine_received_handle *next;
    uint64_t id;
    const char *type;
    /** The local object that answered it (a mirror's or a stand-in's reference), which forget releases it with. */
    uint64_t target;
    /** This side's call that answered it, when that call lent definitions still held for it; else 0. */
    uint64_t lending_call;
    /** The entries that call lent, which a release waits on until no call into them is in flight either. */
    uint64_t *lent;
    size_t lent_count;
    /** The binding's reference naming it, guarded by the connection's lock; 0 for none. */
    uint64_t reference;
} engine_received_handle;

/** An answer the other side keeps under an id, as this side's consumer holds it. */
typedef struct engine_received_held {
    struct engine_received_held *next;
    uint64_t id;
    /** What its release is matched by: the consumer's answer, or a binding's held-answer reference. */
    const void *answer;
    uint64_t target;
    uint64_t call;
    size_t operation;
    /** The answering operation's parameter it was answered in, the context not counted. */
    size_t parameter;
    /** The stand-ins its bytes carried, each subtracted once at its release. */
    uint64_t *carried;
    size_t carried_count;
} engine_received_held;

/** A part crossing: what the codec's handles act on, and what they collect for 9.3's holdings. */
typedef struct engine_crossing {
    engine_connection *connection;
    engine_shape *shape;
    uint32_t part;
    size_t operation;
    /** The call the part crosses in: the lender's call for inputs, the consumer's for answers. */
    uint64_t call;
    /** The local object the call went to, which answered definitions and handles belong to. */
    uint64_t target;
    engine_provider *provider;
    /** The definition that answered, whose releases a handle and a held answer go through. */
    const void *definition;
    /** The definitions named or found whose the sender's, one id per occurrence. */
    uint64_t *ids;
    size_t count;
    size_t capacity;
    /** The handle entries an answer made, or an inputs part named, one id per occurrence; those found are counted. */
    uint64_t *handles;
    size_t handle_count;
    size_t handle_capacity;
    engine_entry *held;
    /** What `held` keeps, read once the answer left, when the peer's release may already have freed `held`. */
    const void *held_answer;
    engine_received_held *received_held;
    uint32_t refused_by_bound;
} engine_crossing;

struct engine_mirror;

/**
 * A mirror as the host stands it: every entry one list or list update names under one import name and identity,
 * reported in one MIRROR record, reported on, withdrawn and forgotten as one. Its members never change.
 */
typedef struct engine_mirror_group {
    struct engine_mirror_group *next;
    uint64_t id;
    /** The id of the connection whose list named it. */
    uint64_t connection;
    struct engine_mirror **members;
    size_t member_count;
    /** Guarded by the registry lock. */
    uint32_t state;
    /** Guarded by the counts lock. */
    uint32_t withdrawn;
} engine_mirror_group;

/** A mirror entry the import side stands for one list entry, a member of one mirror group. */
typedef struct engine_mirror {
    struct engine_mirror *next;
    uint64_t id;
    engine_connection *connection;
    uint32_t index;
    engine_contract *contract;
    uint32_t verdict;
    uint32_t state;
    char *capability;
    char *import_name;
    char *identity;
    uint8_t *offered;
    uint32_t operation_count;
    engine_stand_in *stand_in;
    engine_mirror_group *group;
    uint32_t withdrawn;
    uint32_t forgotten;
} engine_mirror;

/** A call this side made and waits for. */
typedef struct engine_waiting {
    struct engine_waiting *next;
    uint64_t call;
    uint64_t cause;
    /** Its frame's number: whether that had begun to leave says what the call is told when its connection ends. */
    uint64_t frame;
    weivel_standard_wire_engine *engine_handle;
    weivel_standard_lock *lock;
    uint32_t done;
    uint32_t status;
    uint32_t blocking;
    /** 1 when the connection ended before any of the call left. */
    uint32_t broken;
    /** 1 when the other side refused without a refusal this side could read, which it then fills itself. */
    uint32_t refusal_missing;
    /** The C caller's arguments the answer is decoded into, on the feeder. */
    engine_shape *shape;
    size_t operation;
    void *const *arguments;
    engine_stand_in *stand_in;
    /** The definitions the inputs lent, by id, each occurrence once. */
    uint64_t *lent;
    size_t lent_count;
    /** The handles of the other side the inputs named, by id. */
    uint64_t *handles;
    size_t handle_count;
    /** 1 for a binding's call, whose answer becomes an ANSWERED record. */
    uint32_t staged;
    void **storages;
    /** A binding's call: the run holding the arguments its inputs were decoded into and its answers are read from. */
    struct engine_run *container;
} engine_waiting;

/** A call the other side made into this side, in flight until answered. */
typedef struct engine_served {
    struct engine_served *next;
    uint64_t call;
    uint32_t blocking;
    uint32_t nested;
    /** The definitions its inputs carried, held for the call, each occurrence once. */
    uint64_t *received;
    size_t received_count;
} engine_served;

/** Whose doing a queued frame is, which says what bounds how many of them wait. */
typedef enum engine_frame_origin {
    /** A call, an answer or a list: bounded with every other frame. */
    FRAME_OF_CALLER = 0,
    /** Asked for by what the feeder read: bounded closest. */
    FRAME_OF_FEED = 1,
    /**
     * Gives back one thing the connection holds, so it neither pauses reading nor ends the connection. At most one
     * waits for each thing held when the transport stopped taking bytes, for each a served call waiting to be answered
     * was lent, and for each provider ever listed, since whatever would hold more waits behind it.
     */
    FRAME_OWED = 2
} engine_frame_origin;

/** A frame waiting to be written. */
typedef struct engine_frame {
    struct engine_frame *next;
    uint8_t *bytes;
    size_t length;
    size_t written;
    /** Its place among all the connection ever queued, from 1. */
    uint64_t number;
    engine_frame_origin origin;
    /** An answer to a served call, which counts the call out once written: one of engine_served_kind. */
    uint32_t served;
} engine_frame;

/**
 * What an answer frame's call counted against until it is written: the connection's served calls and the export's, or
 * the connection's alone for a call refused before it was served.
 */
typedef enum engine_served_kind {
    SERVED_NONE = 0,
    SERVED_NONBLOCKING = 1,
    SERVED_BLOCKING = 2,
    REFUSED_NONBLOCKING = 3,
    REFUSED_BLOCKING = 4
} engine_served_kind;

typedef enum connection_state {
    STATE_CHALLENGE = 1,
    STATE_LISTENER_PROOF = 2,
    STATE_CONNECTOR_PROOF = 3,
    STATE_WELCOME = 4,
    STATE_AWAITING_LIST = 5,
    STATE_OPEN = 6,
    STATE_ENDED = 7
} connection_state;

struct engine_connection {
    engine_connection *next;
    engine *engine;
    uint64_t id;
    uint32_t role;
    engine_export *export;
    weivel_standard_lock *lock;
    uint32_t state;
    uint8_t secret[WEIVEL_STANDARD_WIRE_SECRET_LIMIT];
    size_t secret_length;
    uint8_t own_nonce[WEIVEL_STANDARD_WIRE_ENGINE_NONCE_BYTES];
    uint8_t peer_nonce[WEIVEL_STANDARD_WIRE_ENGINE_NONCE_BYTES];
    int64_t deadline;
    uint32_t deadline_milliseconds;
    weivel_standard_wire_engine_try_write try_write;
    void *try_write_context;
    weivel_standard_wire_engine_signal signal;
    /** The frame being read: its bytes so far. */
    uint8_t *reading;
    size_t reading_length;
    size_t reading_capacity;
    /** Outgoing frames, written by combining. */
    engine_frame *outgoing;
    engine_frame *outgoing_tail;
    /** The number of the last frame queued, and of the last one a byte of which may have left. */
    uint64_t frames_numbered;
    uint64_t frames_begun;
    uint32_t writing;
    uint32_t handed_to_writer;
    uint32_t feed_frames;
    /** Every frame queued, whoever made it. */
    uint32_t queued_frames;
    uint32_t owed_frames;
    /** Guarded by the record queue's lock, as `paused` is too. */
    uint32_t records;
    uint32_t paused;
    /** What this side handed across, and what it stands in for. */
    engine_entry *entries;
    size_t entry_count;
    engine_stand_in *stand_ins;
    size_t stand_in_count;
    uint64_t last_id;
    uint64_t last_call;
    engine_waiting *waiting;
    uint32_t calls_blocking;
    uint32_t calls_nonblocking;
    engine_served *served;
    /** Guarded by its lock: every call served on it from CALL until it returns, which a drop cancels. */
    struct engine_run *serving_runs;
    uint32_t served_blocking;
    uint32_t served_nonblocking;
    /** Export side: the providers it listed, by index. */
    engine_provider **listed;
    uint32_t *listed_withdrawn;
    size_t listed_count;
    /** Import side: the mirrors, by index. */
    engine_mirror **mirrors;
    /** Per index: 1 once the export withdrew it. A slot of `mirrors` is NULL once nothing stands for its index. */
    uint8_t *mirror_withdrawn;
    size_t mirror_count;
    /** 1 once the export side queued its list, after which a provider added is sent as a LIST_UPDATE. */
    uint32_t list_sent;
    /** 1 when a provider was added since the list was last gathered, so it is gathered again before it is sent. */
    uint32_t list_stale;
    /** The distinct received descriptions its stand-ins use. */
    engine_description_use *descriptions;
    size_t description_count;
    engine_received_handle *received_handles;
    engine_received_held *received_held;
    /** Guarded by the references lock: the binding references made for it, its descriptions apart, and their count. */
    struct engine_reference *owned_references;
    struct engine_reference *owned_descriptions;
    uint32_t owned_count;
    /** Runs and releases into what this side handed across, which an end waits out. */
    uint32_t runs_in_flight;
    uint32_t end_finished;
    /** Guarded by its lock: the cancels its drop queued that have not finished, and 1 once CANCELS_RAN was queued. */
    uint32_t cancels_running;
    uint32_t cancels_reported;
    /** Guarded by the registry lock: 1 once the connection logged before its peer proved the secret. */
    uint32_t logged_unproven;
    int64_t log_window;
    uint32_t logs_in_window;
    /** 1 once taken off the engine's list, its stand-ins and mirrors no longer pointing at it. */
    uint32_t retired;
    /** Who holds the connection's memory: the engine's list while live, each lookup, record, run and call in flight. */
    uint32_t references;
    uint32_t why_ended;
    char detail_ended[160];
    /** Why this side refused the handshake, empty until it did; only the feeding thread uses it. */
    char handshake_refusal[160];
    /** 1 when it refused the handshake for the other side's version; only the feeding thread uses it. */
    int other_version;
};

/** A call the pool makes. */
typedef enum engine_run_kind {
    RUN_SERVE = 1,
    RUN_RELEASE = 2,
    RUN_INVOKE = 3,
    /** A cancel a drop runs (spec 9.12): served as a non-blocking call whose answer reaches no one. */
    RUN_CANCEL = 4
} engine_run_kind;

typedef struct engine_run {
    struct engine_run *next;
    uint64_t id;
    uint32_t kind;
    uint32_t blocking;
    engine_connection *connection;
    engine_provider *provider;
    engine_shape *shape;
    const void *definition;
    size_t operation;
    uint64_t call;
    uint64_t cause;
    /** For a call into a definition entry: its id, counted in until the run ends. */
    uint64_t entry;
    /** The decoded inputs: one variable per parameter after the context, and the blocks the decode allocated. */
    uint64_t *variables;
    void **arguments;
    void **storages;
    void **answers;
    /** A release: what it releases. */
    void *released;
    /** The definitions the inputs carried, for 9.3's holdings. */
    uint64_t *received;
    size_t received_count;
    /** The handle entries the inputs named, each occurrence counted in until the run ends. */
    uint64_t *held_handles;
    size_t held_handle_count;
    uint32_t nested;
    /** The local object the call went to: a provider's id or a definition entry's. */
    uint64_t target;
    /** A release: the entry it ends, unlinked when its frame was read. */
    engine_entry *ended;
    /** A call served HOST: the blocks the staged answers were decoded into. */
    void **answer_storages;
    /** A binding's invoke or call, which has no connection: its engine. */
    struct engine *invoker;
    /** A call served HOST: 1 once its SERVE record is queued, before which `answer` refuses its id. */
    uint32_t answerable;
    /** A call served HOST: the references its SERVE record handed, undone when the binding refuses it unread. */
    uint64_t *handed;
    size_t handed_count;
    /** A binding's invoke or call: the record answering it with a status alone when no memory is left for another. */
    struct engine_record *spare;
    /** A served call: its link on its connection's `serving_runs`, 1 while linked, and 1 once a drop cancelled it. */
    struct engine_run *serving_next;
    uint32_t serving;
    uint32_t cancel_queued;
    /** A cancel: the structs and texts its inputs were copied into. */
    void **blocks;
    size_t block_count;
    size_t block_capacity;
} engine_run;

/** A queued record. */
typedef struct engine_record {
    struct engine_record *next;
    /** The connection it counts against, NULL for none. */
    engine_connection *owner;
    size_t length;
    /** The record's bytes, allocated with it, right after it. */
    uint8_t *bytes;
    /** The handings staging it made, undone if it is dropped before the binding reads it. */
    uint64_t *made;
    size_t made_count;
} engine_record;

/** A chained hash of references on one key, its bucket count a power of two. */
typedef struct engine_reference_index {
    struct engine_reference **buckets;
    size_t bucket_count;
    size_t count;
} engine_reference_index;

/** A marked thread's wait on a call it made, linked for as long as it waits. */
typedef struct engine_loop_wait {
    struct engine_loop_wait *next;
    uint64_t cause;
} engine_loop_wait;

/** The binding references one connection may hold made for it, and the whole program (spec 10.3). */
#define ENGINE_REFERENCES_PER_CONNECTION 4096u
#define ENGINE_REFERENCES_PER_PROGRAM 65536u

/** Where the engine calls `engine_pause_at`: a SERVE's run stored, its record not yet queued. */
#define ENGINE_PAUSE_SERVE_STORED 1
/** A CALL read, its target found and its inputs decoded, not yet counted in. */
#define ENGINE_PAUSE_CALL_TARGETED 2
/** A served call's answer that holds an answer sent, what it answered not yet released. */
#define ENGINE_PAUSE_ANSWER_SENT 3
/** A connection's first list is gathered and not yet sent. */
#define ENGINE_PAUSE_LIST_GATHERED 4

/**
 * NULL unless a test sets it: called at each pause point, so a test can act inside a window no frame or record
 * marks. Set only while no engine runs.
 */
extern void (*engine_pause_at)(struct engine *engine, int point);

struct engine {
    weivel_standard_wire_limits limits;
    engine_bounds bounds;
    weivel_standard_wire_engine_wake wake;
    void *wake_context;
    weivel_standard_wire_engine_submit submit;
    void *submit_context;
    weivel_standard_wire_engine_waits waits;
    void *waits_context;
    uint64_t seed;
    uint32_t withdrawal_milliseconds;

    weivel_standard_lock *registry;
    engine_contract *contracts;
    engine_export *exports;
    engine_provider *providers;
    engine_shape *shapes;
    size_t received_shape_count;
    uint8_t nonces[ENGINE_NONCE_HISTORY][WEIVEL_STANDARD_WIRE_ENGINE_NONCE_BYTES];
    size_t nonce_count;
    engine_connection *connections;
    engine_mirror *all_mirrors;
    size_t mirror_count;
    engine_mirror_group *mirror_groups;
    int64_t now;
    int64_t announced_deadline;
    uint32_t deadline_announced;
    uint32_t unproven_logs;
    int64_t unproven_window;

    weivel_standard_lock *queue;
    engine_record *records;
    engine_record *records_tail;
    uint32_t record_count;

    weivel_standard_lock *counts;
    /** Calls served on all import connections, guarded by the counts lock. */
    uint32_t import_served_blocking;
    uint32_t import_served_nonblocking;
    engine_stand_in *kept_stand_ins;
    size_t kept_stand_in_count;
    /** Stand-ins retired under their contract's rules, kept to stand in again for a definition of the same shape. */
    engine_stand_in *pooled_stand_ins;
    size_t pooled_stand_in_count;

    weivel_standard_lock *runs_lock;
    engine_run *runs;
    engine_run *deferred_releases;

    weivel_standard_lock *ids;
    uint64_t last_id;
    uint64_t last_cause;
    /** What the binding adopted and was handed in the staged form, by reference id, and adopted by pointer and token. */
    weivel_standard_lock *references_lock;
    engine_reference_index references_by_id;
    engine_reference_index adopted_by_pointer;
    engine_reference_index adopted_by_token;
    /** The bounds on references, ENGINE_REFERENCES_PER_CONNECTION and _PER_PROGRAM unless a test lowers them. */
    uint32_t references_per_connection;
    uint32_t references_per_program;
    /** Guarded by the counts lock: the causes of the calls marked threads wait on, one per waiting thread. */
    struct engine_loop_wait *loop_waits;
};

/** The engine the table's calls take: the public handle is the internal struct. */
#define ENGINE_OF(handle) ((struct engine *)(void *)(handle))

/**
 * Something the binding adopted or was handed in the staged form, under an engine-wide reference: an adopted handle
 * (its `pointer` the reference itself, so the wire's tables can name it), a handle the other side answered, or a
 * description, copied so it lives as long as the reference.
 */
typedef struct engine_reference {
    /** The chains of the id index and of the adopted pointer and token indexes. */
    struct engine_reference *index_next[3];
    /** The owning connection's list, guarded by the references lock; `owner` is NULL once detached. */
    struct engine_reference *owned_previous;
    struct engine_reference *owned_next;
    engine_connection *owner;
    uint64_t id;
    /** An engine_reference_kind. */
    uint32_t kind;
    void *pointer;
    uint64_t token;
    uint64_t generation;
    char *handle_type;
    /** An adopted handle: the times a call answered it across and the peer has not released it yet. */
    uint32_t crossings;
    /** A held answer: the stand-in that answered it, and the release operation it is released through. */
    uint64_t answered_by;
    size_t release;
    /** 1 once what it names was freed: a release then answers ENDED and it names no handle. */
    uint32_t ended;
    /** A description: the times it was handed and not released. */
    uint32_t handings;
} engine_reference;

/** The staged form's handles and references for one part a binding stages or is handed. */
typedef struct engine_staging {
    engine *engine;
    /** The connection whose received handles and descriptions it names; NULL for none. */
    engine_connection *connection;
    /** 1 for a binding's answer, which may name only the handles it adopted, never one received across. */
    uint32_t adopted_handles_only;
    weivel_standard_wire_handles handles;
    wire_staged staged;
    /** The handings this staging made, undone when its record fails or is dropped. */
    uint64_t *made;
    size_t made_count;
    size_t made_capacity;
} engine_staging;

/* wire_engine.c */
uint64_t engine_next_id(engine *engine);
uint64_t engine_fresh_cause(engine *engine);
/** Queues a record; never with a connection's lock held, since it may call `wake`. */
void engine_queue_record(engine *engine, engine_connection *owner, const uint8_t *bytes, size_t length);
/**
 * Queues a record without calling `wake`, so it may run under a connection's lock; answers 1 when the caller must call
 * engine_wake once it holds no lock.
 */
int engine_queue_record_unwoken(engine *engine, engine_connection *owner, const uint8_t *bytes, size_t length);
/** A record of `bytes` not yet queued; NULL when out of memory. */
engine_record *engine_record_make(engine_connection *owner, const uint8_t *bytes, size_t length);
/** Queues a made record without waking, answering 1 when the caller must wake. */
int engine_record_link(engine *engine, engine_record *record);
void engine_wake(engine *engine);
void engine_resume_if_drained(engine *engine, engine_connection *connection);
/**
 * Hands the connection's host an OUTGOING or RESUME: through its `signal`, counted as a run in flight so its context
 * outlives the call, or as a record when it gave none. The caller holds a reference and no lock.
 */
void engine_signal(engine *engine, engine_connection *connection, uint32_t kind);
engine_outcome engine_end_connection(engine *engine, engine_connection *connection, uint32_t why,
                                     const char *detail);
void engine_log(engine *engine, uint32_t level, const char *text);
void engine_announce_deadline(engine *engine);
/** Finds a live connection and holds a reference on it, which the caller gives back with release. */
engine_connection *engine_find_connection(engine *engine, uint64_t id);
void engine_connection_retain(engine_connection *connection);
/** What a call naming no live connection answers: ENDED for an id this engine gave, MALFORMED otherwise. */
engine_outcome engine_no_connection(engine *engine, uint64_t id);
void engine_connection_release(engine_connection *connection);
/** Every live connection, or every one of `export` when it is not NULL, each held until the snapshot is released. */
engine_connection **engine_snapshot_connections(engine *engine, engine_export *export, size_t *count);
void engine_release_snapshot(engine_connection **snapshot, size_t count);
uint32_t engine_pending(engine *engine);

uint32_t engine_state_of(engine_connection *connection);
/** 1 when a log line about the connection is within its rate. */
int engine_may_log(engine_connection *connection);
void engine_run_returned(engine_connection *connection);
/**
 * 1 while the engine holds the connection's reading paused, its one record of a pause, so a host reading it waits on this
 * and no order of PAUSE and RESUME can strand it; 0 for a connection no longer known.
 */
int engine_reading_paused(weivel_standard_wire_engine *handle, uint64_t id);
int engine_is_paused(engine_connection *connection);
/** The queued frames that count to the bounds: every one but those owed. The caller holds the connection's lock. */
uint32_t engine_bounded_frames(const engine_connection *connection);
/** A cancel a drop queued finished, run or let go; the last one reports CANCELS_RAN. Before its run is counted out. */
void engine_cancel_finished(engine_connection *connection);

/* wire_engine_records.c */
void engine_record_u64(engine *engine, uint32_t kind, engine_connection *owner, uint64_t value);
void engine_record_ended(engine *engine, engine_connection *connection, uint32_t why, const char *detail);
/** Queue without waking, as engine_queue_record_unwoken does, setting `*wakes` when the caller must wake. */
void engine_record_mirror(engine *engine, engine_connection *connection, const engine_mirror_group *group, int *wakes);
void engine_record_listed(engine *engine, engine_connection *connection, uint32_t providers, int *wakes);
void engine_record_deadline(engine *engine, uint32_t set, int64_t at);
void engine_record_let_go(engine *engine, uint64_t token, uint64_t reference, uint64_t generation);

/* wire_engine_shape.c */
engine_shape *engine_shape_of(engine *engine, const weivel_standard_description *description,
                              const weivel_standard_wire_contract *wire, int copy_description);
engine_shape *engine_nested_shape(engine *engine, engine_shape *parent, const weivel_standard_description *nested);
/** The kept shape of a received description equal to `description`, or NULL; it makes none. */
engine_shape *engine_received_shape_find(engine *engine, const weivel_standard_description *description);
void engine_shapes_free(engine *engine);
const void *engine_function_of(const engine_shape *shape, const void *definition, size_t operation);
void *engine_context_of(const engine_shape *shape, const void *definition);
size_t engine_release_named(const engine_shape *shape, const char *release);
int engine_is_blocking(const engine_shape *shape, size_t operation);
int engine_takes_refusal(const engine_shape *shape, size_t operation);
weivel_status engine_call_definition(const engine_shape *shape, const void *definition, size_t operation,
                                     void **arguments);
void engine_call_release(const engine_shape *shape, const void *definition, size_t release, void *pointer);
void *engine_empty_answer(const engine_shape *shape, const weivel_standard_described_parameter *parameter);
void engine_free_answers(const engine_shape *shape, size_t operation, void **answers);
void engine_fill_refusal(const engine_shape *shape, size_t operation, void *refusal, const char *detail);
weivel_standard_description *engine_description_copy(const weivel_standard_description *description);
void engine_description_free(weivel_standard_description *description);

/* wire_engine_stand_in.c */
engine_stand_in *engine_stand_in_make(engine *engine, engine_shape *shape, uint32_t backend,
                                      const uint8_t *offered);
void engine_stand_in_let_go(engine_stand_in *stand_in);
/**
 * Retires a stand-in whose lifetime ended under its contract's rules, freeing what it kept and pooling its memory to
 * stand in again; the caller has unlinked it from its connection and no call into it is in flight.
 */
void engine_stand_in_retire(engine_stand_in *stand_in);
/** The stand-in's connection, held for the caller until it is released, or NULL once the connection is gone. */
engine_connection *engine_stand_in_connection(engine_stand_in *stand_in);
void engine_stand_ins_free(engine *engine);
/** Frees the pooled stand-ins made of `shape`, which is about to be freed. */
void engine_stand_ins_free_pooled(engine *engine, const engine_shape *shape);
int engine_stand_in_owns(engine *engine, const void *definition, engine_stand_in **found);

/* wire_engine_write.c */
typedef enum engine_queueing {
    /** Queued behind a thread that writes, or dropped as the connection ended. */
    FRAME_LEFT_TO_WRITER = 0,
    /** Queued, and the calling thread is the one to write it. */
    FRAME_TO_WRITE = 1,
    /** Memory ran out: the frame is gone. */
    FRAME_LOST = 2
} engine_queueing;

/** Finishes a frame and queues it under the lock the caller holds, who hands the answer to engine_queued after it. */
engine_queueing engine_send_locked(engine_connection *connection, weivel_standard_wire_buffer *frame,
                                   engine_frame_origin origin);
/**
 * Acts on what queueing a frame answered, the connection's lock no longer held: writes it, or ends the connection when
 * the frame was lost, since the other side would wait for it for ever.
 */
void engine_queued(engine_connection *connection, engine_queueing queueing);
int engine_frame_begin(weivel_standard_wire_buffer *buffer, uint32_t kind, uint64_t call, uint32_t operation,
                       uint32_t status);
int engine_frame_finish(engine *engine, weivel_standard_wire_buffer *buffer);
void engine_send(engine_connection *connection, weivel_standard_wire_buffer *frame, engine_frame_origin origin);
/** Sends a served call's answer, which counts the call out of the served caps once it is written. */
void engine_send_answer(engine_connection *connection, weivel_standard_wire_buffer *frame, uint32_t served);
void engine_count_served_out(engine_connection *connection, uint32_t served);
void engine_put_u32(weivel_standard_wire_buffer *buffer, uint32_t value);
void engine_put_u64(weivel_standard_wire_buffer *buffer, uint64_t value);
void engine_put_text(weivel_standard_wire_buffer *buffer, const char *text);
void engine_put_bytes(weivel_standard_wire_buffer *buffer, const void *bytes, size_t length);
void engine_free_outgoing(engine_connection *connection);

/* wire_engine_handshake.c */
engine_outcome engine_handshake_begin(engine_connection *connection);
engine_outcome engine_handshake_frame(engine_connection *connection, const uint8_t *payload, size_t length);

/* wire_engine_list.c */
void engine_send_list(engine_connection *connection);
void engine_send_list_update(engine *engine, engine_provider *provider, int added);
engine_outcome engine_read_list(engine_connection *connection, const uint8_t *payload, size_t length);
engine_outcome engine_read_list_update(engine_connection *connection, const uint8_t *payload, size_t length);
engine_outcome engine_read_withdrawn(engine_connection *connection, const uint8_t *payload, size_t length);
void engine_mirrors_end(engine_connection *connection);
void engine_check_idle(engine *engine, engine_provider *provider);
void engine_provider_count(engine *engine, engine_provider *provider, int64_t change);

/* wire_engine_tables.c */
void engine_crossing_begin(engine_crossing *crossing, engine_connection *connection, engine_shape *shape,
                           uint32_t part, size_t operation, uint64_t call, uint64_t target);
void engine_crossing_free(engine_crossing *crossing);
/** Undoes what an encode named before it was refused. */
void engine_crossing_undo(engine_crossing *crossing);
weivel_standard_wire_handles engine_handles_for(engine_crossing *crossing);
void engine_crossing_carry(engine_crossing *crossing);
void engine_attach_holdings(engine_connection *connection, uint64_t call, const uint64_t *ids, size_t count,
                            uint64_t target);
void engine_release_holdings_of_call(engine_connection *connection, uint64_t call);
engine_entry *engine_entry_find(engine_connection *connection, uint64_t id);
engine_stand_in *engine_stand_in_find(engine_connection *connection, uint64_t id);
void engine_entry_unlink(engine_connection *connection, engine_entry *entry);
void engine_entry_free(engine_entry *entry);
void engine_entry_call_returned(engine_connection *connection, engine_entry *entry);
void engine_release_entry(engine_connection *connection, engine_entry *entry);
engine_outcome engine_read_release(engine_connection *connection, const uint8_t *payload, size_t length);
void engine_end_holdings_of_call(engine_connection *connection, uint64_t call, const uint64_t *ids, size_t count,
                                 int lender);
void engine_send_release(engine_connection *connection, uint64_t id, uint64_t call, uint32_t count);
void engine_stand_in_subtract(engine_connection *connection, engine_stand_in *stand_in, uint64_t call,
                              uint32_t count, int send);
void engine_release_attached(engine_connection *connection, uint64_t target);
void engine_tables_end(engine_connection *connection);

/* wire_engine_serve.c */
engine_outcome engine_read_call(engine_connection *connection, const weivel_standard_wire_header *header,
                                const uint8_t *payload, size_t length, int into_definition);
engine_outcome engine_read_one_way(engine_connection *connection, const weivel_standard_wire_header *header,
                                   const uint8_t *payload, size_t length, int into_definition);
/** Frees a run and gives back the handles it holds, which submits or records each release that waited for it. */
void engine_run_free(engine_run *run);
/**
 * Frees a run nothing will finish, as the engine is destroyed: its handles stay unreleased.
 *
 * @implNote The host's pool has stopped and the queue's records are freed by then, so a release has nowhere to go.
 */
void engine_run_discard(engine_run *run);
/**
 * The binding released a handle `lending_call` answered: every SERVE record still queued for a definition in `lent`
 * is dropped and its call refused, and calls into them are refused while the other side holds them for that call.
 */
void engine_refuse_serves_lent_to(engine_connection *connection, uint64_t lending_call, const uint64_t *lent,
                                  size_t lent_count);
engine_run *engine_take_run(engine *engine, uint64_t id);
/** The cause of the host's SERVE `call` still unanswered, or 0. */
uint64_t engine_cause_of_serve(engine *engine, uint64_t call);
/** Hands each cancel run made at a drop to the pool or the binding, each linked by `next`. */
void engine_cancels_submit(engine *engine, engine_run *cancels);
/** 1 when the calling thread may wait for what a connection's reading brings: the host's `waits`, or 1 without one. */
int engine_may_wait(engine *engine);

/* wire_engine_cancel.c */
/**
 * For each call served on the connection, once only, whose operation a cancel of its description names: a run of the
 * cancelling operation with its inputs copied, counted in as a run, linked by `next`. The caller holds the lock.
 */
engine_run *engine_cancels_take_locked(engine_connection *connection);
void engine_submit_run(engine *engine, engine_run *run);
void engine_resubmit_releases(engine *engine);

/* wire_engine_calls.c */
engine_outcome engine_read_answer(engine_connection *connection, const weivel_standard_wire_header *header,
                                  const uint8_t *payload, size_t length);
weivel_status engine_stand_in_call(engine_stand_in *stand_in, engine_connection *connection, size_t operation,
                                   void **arguments);
/** Retires a stand-in its last call out found emptied, once no call into it is in flight. */
void engine_stand_in_retire_idle(engine_connection *connection, engine_stand_in *stand_in);
void engine_fail_waiting(engine_connection *connection);

/* wire_engine_references.c */
void engine_staging_begin(engine_staging *staging, engine *engine, engine_connection *connection);
/** Undoes every handing the staging made, for a part that failed or a record that will not reach the binding. */
void engine_staging_discard(engine_staging *staging);
/** The staging's handings, the caller's to keep with its record; the staging is left empty. */
uint64_t *engine_staging_take(engine_staging *staging, size_t *count);
/** Ends a staging whose handings reached the binding. */
void engine_staging_end(engine_staging *staging);
/** Undoes handings a dropped record kept. */
void engine_references_undo(engine *engine, const uint64_t *made, size_t count);
/** Ends the handle reference `id`, what it named being freed. */
void engine_reference_end(engine *engine, uint64_t id);
/** Detaches every reference made for a connection whose tables end, ending its handle references. */
void engine_references_detach(engine_connection *connection);
/** The references the engine holds for the binding. */
size_t engine_reference_count(engine *engine);
/** The references made for `connection`. */
uint32_t engine_connection_reference_count(engine *engine, engine_connection *connection);
void engine_references_free(engine *engine);
/** The token an adopted handle's pointer carries, and whether it is one. */
int engine_adopted_token(engine *engine, const void *pointer, uint64_t *token);
/** An adopted handle crossed (+1) or the peer released it (-1); at 0 released, it is let go. */
void engine_adopted_crossed(engine *engine, const void *pointer, int change);
engine_outcome engine_reference_release(engine *engine, uint64_t reference);
engine_outcome engine_reference_description(engine *engine, uint64_t reference,
                                            const weivel_standard_description **description);
engine_outcome engine_adopt(engine *engine, const weivel_standard_wire_engine_adoption *adoption, uint64_t *reference,
                            uint64_t *generation);

/* wire_engine_records.c, a record made in a buffer: begun with its kind, queued with its length filled. */
void engine_record_begin(weivel_standard_wire_buffer *buffer, uint32_t kind);
void engine_record_finish(engine *engine, weivel_standard_wire_buffer *buffer, engine_connection *owner);

/* wire_engine_serve.c, the staged calls served by a pool thread or the binding. */
engine_outcome engine_host_answer(engine *engine, weivel_standard_wire_engine_area *area, uint64_t call,
                                  uint32_t status);
/**
 * Answers a SERVE record REFUSED with the engine's own refusal naming `detail`, for a binding that will not make the
 * call: the standard's driver, which holds no contract's refusal layout. The references the record handed are undone,
 * since the binding never read them. MALFORMED for a call no queued SERVE named.
 */
engine_outcome engine_host_refuse(weivel_standard_wire_engine *handle, uint64_t call, const char *detail);
/**
 * Takes the record at the head of the queue out when it is longer than `limit`, undoing what it handed, and copies its
 * first `capacity` bytes into `head`; answers how many, 0 when the head was not such a record. A SERVE's handings are
 * left to its run, which `engine_host_refuse` undoes once. For a driver that has no room for a record past any bound
 * it holds, so nothing behind it waits.
 */
size_t engine_take_oversized_record(weivel_standard_wire_engine *handle, size_t limit, uint8_t *head, size_t capacity);
/**
 * The token of the provider a host names by `provider` (a PROVIDER_IDLE record's), into `*token`, so a driver orders
 * that record behind the RELEASE records naming the token; 0 for a provider the engine never made.
 */
int engine_provider_token(weivel_standard_wire_engine *handle, uint64_t provider, uint64_t *token);
engine_outcome engine_host_invoke(engine *engine, weivel_standard_wire_engine_area *area, const void *definition,
                                  const weivel_standard_description *description, uint32_t operation, uint64_t *call);
/** A run of `shape`'s `operation` with a variable per parameter and an empty place for each answer. */
engine_run *engine_run_prepare(engine *engine, engine_shape *shape, size_t operation);
/** Where an ANSWERED record holds its status, after its kind, its length and its call. */
#define ENGINE_ANSWERED_STATUS_AT 16u

/** As engine_run_prepare, for a call engine_record_answered answers, which then always can. */
engine_run *engine_run_prepare_recorded(engine *engine, engine_shape *shape, size_t operation);
/** The staged bytes the area's `in` holds, into `*length`; 0 when `in_length` passes `in_capacity`. */
int engine_area_in_length(const weivel_standard_wire_engine_area *area, size_t *length);

/* wire_engine_calls.c */
engine_outcome engine_staged_call(engine *engine, weivel_standard_wire_engine_area *area, uint64_t target,
                                  uint32_t operation, uint64_t within, uint64_t *call);
/** Releases across the received handle the binding's reference `reference` names, answered by the object `target`. */
engine_outcome engine_release_received_handle(engine *engine, uint64_t target, uint64_t reference, const char *type);
/** Frees the blocks a decode kept in answers' STORAGE members and trees, for answers no consumer will release. */
void engine_free_decoded_answers(const engine_shape *shape, size_t operation, void **answers);
/** Decodes a binding's staged inputs into a run's arguments. */
engine_outcome engine_stage_inputs(engine *engine, engine_run *run, const weivel_standard_wire_engine_area *area);
/**
 * Queues the ANSWERED record of a binding's call, its answers or refusal staged from `arguments` naming the handles
 * `connection` received (NULL for none), after one reference
 * per held answer the operation may answer (`held`, NULL for none held), and answers the status the record carries.
 */
uint32_t engine_record_answered(engine *engine, engine_connection *connection, engine_run *made, engine_shape *shape,
                                size_t operation, void *const *arguments, const uint64_t *held, uint32_t status);
/** The answers of `operation` that cross with a held id, as the ANSWERED record carries one reference for each. */
size_t engine_held_answer_count(const engine_shape *shape, size_t operation);
/**
 * Makes the reference a binding holds the answer of `call` in `parameter` under, the received held answer then matched
 * by it; 0 when none was received, as for an answer that holds no definition, or on OUT_OF_MEMORY.
 */
uint64_t engine_hold_received_answer(engine *engine, engine_connection *connection, uint64_t call, size_t parameter,
                                     uint64_t answered_by, size_t release);
/** Releases across a held answer a binding's reference names, through the stand-in that answered it. */
void engine_release_received_answer(engine *engine, uint64_t answered_by, size_t release, const void *key);
/** Ends what calls into a received definition's stand-in answered, as a C consumer's release of it would. */
engine_outcome engine_release_received_definition(engine *engine, uint64_t reference);
engine_outcome engine_stand_in_call_api(weivel_standard_wire_engine *handle, uint64_t reference,
                                        const void **definition);

/* Thread state. */
uint64_t engine_thread_cause(void);
void engine_set_thread_cause(uint64_t cause);
int engine_thread_marked(engine *engine);
/** Notes the definition entry the calling thread runs a call into, restored from `previous_*` when the run ends. */
void engine_thread_running(engine_connection *connection, uint64_t entry, engine_connection **previous_connection,
                           uint64_t *previous_entry);
/** 1 when the calling thread is running a call into that definition entry of that connection. */
int engine_thread_runs_into(const engine_connection *connection, uint64_t entry);
void engine_set_thread_marked(engine *engine, int marked);

#endif
