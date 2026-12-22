#include "wire_engine_internal.h"

#include "allocation.h"
#include "hmac.h"
#include "sized.h"
#include "wire_bytes.h"

#include <stdio.h>
#include <string.h>

/**
 * @file
 * A connection: its opening, the handshake's frames and proofs (moved here from the transport, so a whole handshake
 * is a pure function of its inputs), feeding, and its end in spec 9.6's order.
 */

#define OPENING_FIRST_SHAPE \
    (offsetof(weivel_standard_wire_engine_opening, try_write_context) + sizeof(void *))
#define NONCE WEIVEL_STANDARD_WIRE_ENGINE_NONCE_BYTES
#define CHALLENGE_BYTES (4u + WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES + NONCE)

typedef enum handshake_step {
    STEP_CHALLENGE = 1,
    STEP_LISTENER_PROOF = 2,
    STEP_CONNECTOR_PROOF = 3,
    STEP_WELCOME = 4,
    STEP_MISMATCH = 5
} handshake_step;

typedef enum mismatch_reason { MISMATCH_VERSION = 1, MISMATCH_CONTRACT = 2 } mismatch_reason;

static const char LISTENER_LABEL[] = "weivel wire listener proof";
static const char CONNECTOR_LABEL[] = "weivel wire connector proof";
static const uint8_t NO_FINGERPRINT[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES] = {0};

engine_export *engine_export_of(engine *engine, uint64_t id);
void engine_listings_end(engine_connection *connection);
engine_outcome engine_dispatch(engine_connection *connection, const weivel_standard_wire_header *header,
                               const uint8_t *payload, size_t length);
void engine_finish_runs_of(engine_connection *connection);

static void set_state(engine_connection *connection, uint32_t state) {
    weivel_standard_lock_acquire(connection->lock);
    if (connection->state != STATE_ENDED) {
        connection->state = state;
    }
    weivel_standard_lock_release(connection->lock);
}

uint32_t engine_state_of(engine_connection *connection) {
    uint32_t state;
    weivel_standard_lock_acquire(connection->lock);
    state = connection->state;
    weivel_standard_lock_release(connection->lock);
    return state;
}

/* Nonces. */

static int nonce_is_zero(const uint8_t *nonce) {
    size_t at;
    for (at = 0; at < NONCE; at++) {
        if (nonce[at] != 0) {
            return 0;
        }
    }
    return 1;
}

/** Remembers a nonce among the last 64 openings'; 0 when it is one of them. The caller holds the registry lock. */
static int remember_nonce(engine *engine, const uint8_t *nonce) {
    size_t at;
    size_t held = engine->nonce_count < ENGINE_NONCE_HISTORY ? engine->nonce_count : ENGINE_NONCE_HISTORY;
    for (at = 0; at < held; at++) {
        if (memcmp(engine->nonces[at], nonce, NONCE) == 0) {
            return 0;
        }
    }
    memcpy(engine->nonces[engine->nonce_count % ENGINE_NONCE_HISTORY], nonce, NONCE);
    engine->nonce_count++;
    return 1;
}

/* Logs: before a peer proved the secret, one per connection and sixteen a second for all; after, sixteen a second each. */

static int may_log_unproven(engine_connection *connection) {
    engine *engine = connection->engine;
    int may;
    weivel_standard_lock_acquire(engine->registry);
    if (engine->now - engine->unproven_window >= 1000) {
        engine->unproven_window = engine->now;
        engine->unproven_logs = 0;
    }
    may = engine->unproven_logs < ENGINE_LOGS_PER_SECOND_UNPROVEN && !connection->logged_unproven;
    engine->unproven_logs += (uint32_t)may;
    connection->logged_unproven |= (uint32_t)may;
    weivel_standard_lock_release(engine->registry);
    return may;
}

static int may_log_proven(engine_connection *connection) {
    int64_t now;
    int may;
    weivel_standard_lock_acquire(connection->engine->registry);
    now = connection->engine->now;
    weivel_standard_lock_release(connection->engine->registry);
    weivel_standard_lock_acquire(connection->lock);
    if (now - connection->log_window >= 1000) {
        connection->log_window = now;
        connection->logs_in_window = 0;
    }
    may = connection->logs_in_window < ENGINE_LOGS_PER_SECOND_UNPROVEN;
    connection->logs_in_window += (uint32_t)may;
    weivel_standard_lock_release(connection->lock);
    return may;
}

int engine_may_log(engine_connection *connection) {
    return engine_state_of(connection) >= STATE_AWAITING_LIST ? may_log_proven(connection)
                                                               : may_log_unproven(connection);
}

/* The handshake. */

static void prove(const engine_connection *connection, const char *label, uint32_t version,
                  const uint8_t *connector_nonce, const uint8_t *listener_nonce, uint8_t proof[ENGINE_PROOF_BYTES]) {
    weivel_standard_hmac_context context;
    uint8_t version_bytes[4];
    wire_put_u32(version_bytes, version);
    weivel_standard_hmac_begin(&context, connection->secret, connection->secret_length);
    weivel_standard_hmac_add(&context, label, strlen(label));
    weivel_standard_hmac_add(&context, version_bytes, sizeof version_bytes);
    weivel_standard_hmac_add(&context, NO_FINGERPRINT, sizeof NO_FINGERPRINT);
    weivel_standard_hmac_add(&context, connector_nonce, NONCE);
    weivel_standard_hmac_add(&context, listener_nonce, NONCE);
    weivel_standard_hmac_finish(&context, proof);
}

static void send_step(engine_connection *connection, uint32_t step, const uint8_t *body, size_t length) {
    weivel_standard_wire_buffer frame;
    engine_frame_begin(&frame, WEIVEL_STANDARD_WIRE_HELLO, 0, 0, WEIVEL_STATUS_OK);
    engine_put_u32(&frame, step);
    engine_put_bytes(&frame, body, length);
    engine_send(connection, &frame, 1);
}

static const uint8_t *connector_nonce_of(const engine_connection *connection) {
    return connection->role == (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_ROLE_CONNECTED ? connection->own_nonce : connection->peer_nonce;
}

static const uint8_t *listener_nonce_of(const engine_connection *connection) {
    return connection->role == (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_ROLE_CONNECTED ? connection->peer_nonce : connection->own_nonce;
}

engine_outcome engine_handshake_begin(engine_connection *connection) {
    uint8_t challenge[CHALLENGE_BYTES];
    if (connection->role != (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_ROLE_CONNECTED) {
        set_state(connection, STATE_CHALLENGE);
        return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    }
    wire_put_u32(challenge, WEIVEL_STANDARD_WIRE_VERSION);
    memcpy(challenge + 4, NO_FINGERPRINT, sizeof NO_FINGERPRINT);
    memcpy(challenge + 4 + sizeof NO_FINGERPRINT, connection->own_nonce, NONCE);
    set_state(connection, STATE_LISTENER_PROOF);
    send_step(connection, STEP_CHALLENGE, challenge, sizeof challenge);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/**
 * The handshake passed: the export lists, the import waits for the list. An end that came first, from this side's own
 * last step too, stays: CONNECTED is queued under the lock an end takes, so it is never queued after ENDED.
 */
static void handshake_passed(engine_connection *connection) {
    engine *engine = connection->engine;
    engine_record *connected =
        engine_record_make_u64(connection, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_CONNECTED, connection->id);
    int64_t now;
    int wakes;
    if (connected == NULL) {
        engine_end_for_memory(connection);
        return;
    }
    weivel_standard_lock_acquire(engine->registry);
    now = engine->now;
    weivel_standard_lock_release(engine->registry);
    weivel_standard_lock_acquire(connection->lock);
    if (connection->state == STATE_ENDED) {
        weivel_standard_lock_release(connection->lock);
        weivel_standard_memory_release(connected);
        return;
    }
    if (connection->export != NULL) {
        connection->state = STATE_OPEN;
    } else {
        connection->state = STATE_AWAITING_LIST;
        connection->deadline = now + (int64_t)connection->deadline_milliseconds;
    }
    wakes = engine_record_link(engine, connected);
    weivel_standard_lock_release(connection->lock);
    if (wakes) {
        engine_wake(engine);
    }
    if (connection->export != NULL) {
        if (engine_pause_at != NULL) {
            engine_pause_at(engine, ENGINE_PAUSE_LISTING);
        }
        engine_send_list(connection);
    }
    engine_announce_deadline(engine);
}

static engine_outcome refuse_handshake(engine_connection *connection, const char *detail) {
    if (engine_may_log(connection)) {
        engine_log(connection->engine, WEIVEL_STANDARD_WIRE_ENGINE_WARNING, detail);
    }
    return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
}

static engine_outcome send_mismatch(engine_connection *connection, uint32_t reason, uint32_t peer_version) {
    uint8_t body[8];
    char detail[160];
    wire_put_u32(body, reason);
    wire_put_u32(body + 4, WEIVEL_STANDARD_WIRE_VERSION);
    send_step(connection, STEP_MISMATCH, body, sizeof body);
    if (reason == MISMATCH_VERSION) {
        snprintf(detail, sizeof detail, "the connecting side speaks wire version %u and this program %u",
                 (unsigned)peer_version, (unsigned)WEIVEL_STANDARD_WIRE_VERSION);
    } else {
        snprintf(detail, sizeof detail, "the connecting side crosses other contracts");
    }
    return refuse_handshake(connection, detail);
}

static engine_outcome answer_challenge(engine_connection *connection, const uint8_t *body, size_t length) {
    uint8_t answer[NONCE + ENGINE_PROOF_BYTES];
    uint32_t version;
    if (length != CHALLENGE_BYTES) {
        return refuse_handshake(connection, "the other side sent no handshake this wire knows");
    }
    version = wire_get_u32(body);
    if (version != (uint32_t)WEIVEL_STANDARD_WIRE_VERSION) {
        return send_mismatch(connection, MISMATCH_VERSION, version);
    }
    if (memcmp(body + 4, NO_FINGERPRINT, sizeof NO_FINGERPRINT) != 0) {
        return send_mismatch(connection, MISMATCH_CONTRACT, version);
    }
    memcpy(connection->peer_nonce, body + 4 + sizeof NO_FINGERPRINT, NONCE);
    memcpy(answer, connection->own_nonce, NONCE);
    prove(connection, LISTENER_LABEL, WEIVEL_STANDARD_WIRE_VERSION, connector_nonce_of(connection),
          listener_nonce_of(connection), answer + NONCE);
    set_state(connection, STATE_CONNECTOR_PROOF);
    send_step(connection, STEP_LISTENER_PROOF, answer, sizeof answer);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

static engine_outcome check_connector_proof(engine_connection *connection, const uint8_t *body, size_t length) {
    uint8_t expected[ENGINE_PROOF_BYTES];
    uint8_t version[4];
    if (length != ENGINE_PROOF_BYTES) {
        return refuse_handshake(connection, "the other side sent no handshake this wire knows");
    }
    prove(connection, CONNECTOR_LABEL, WEIVEL_STANDARD_WIRE_VERSION, connector_nonce_of(connection),
          listener_nonce_of(connection), expected);
    if (!weivel_standard_bytes_equal_in_constant_time(body, expected, sizeof expected)) {
        return refuse_handshake(connection, "the other side could not prove the session's secret");
    }
    wire_put_u32(version, WEIVEL_STANDARD_WIRE_VERSION);
    send_step(connection, STEP_WELCOME, version, sizeof version);
    handshake_passed(connection);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

static engine_outcome refuse_mismatch(engine_connection *connection, const uint8_t *body, size_t length) {
    char detail[160];
    if (length == 8 && wire_get_u32(body) == MISMATCH_VERSION) {
        snprintf(detail, sizeof detail, "the listener speaks wire version %u and this program %u",
                 (unsigned)wire_get_u32(body + 4), (unsigned)WEIVEL_STANDARD_WIRE_VERSION);
    } else if (length >= 4 && wire_get_u32(body) == MISMATCH_VERSION) {
        snprintf(detail, sizeof detail, "the listener speaks another wire version than this program's %u",
                 (unsigned)WEIVEL_STANDARD_WIRE_VERSION);
    } else {
        snprintf(detail, sizeof detail, "the listener says it crosses other contracts");
    }
    return refuse_handshake(connection, detail);
}

static engine_outcome check_listener_proof(engine_connection *connection, const uint8_t *body, size_t length) {
    uint8_t expected[ENGINE_PROOF_BYTES];
    uint8_t proof[ENGINE_PROOF_BYTES];
    if (length != NONCE + ENGINE_PROOF_BYTES) {
        return refuse_handshake(connection, "the other side sent no handshake this wire knows");
    }
    memcpy(connection->peer_nonce, body, NONCE);
    prove(connection, LISTENER_LABEL, WEIVEL_STANDARD_WIRE_VERSION, connector_nonce_of(connection),
          listener_nonce_of(connection), expected);
    if (!weivel_standard_bytes_equal_in_constant_time(body + NONCE, expected, sizeof expected)) {
        return refuse_handshake(connection,
                                "the listener could not prove the session's secret: it is not the program this "
                                "session started");
    }
    prove(connection, CONNECTOR_LABEL, WEIVEL_STANDARD_WIRE_VERSION, connector_nonce_of(connection),
          listener_nonce_of(connection), proof);
    set_state(connection, STATE_WELCOME);
    send_step(connection, STEP_CONNECTOR_PROOF, proof, sizeof proof);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

engine_outcome engine_handshake_frame(engine_connection *connection, const uint8_t *payload, size_t length) {
    uint32_t step;
    if (length < 4) {
        return refuse_handshake(connection, "the other side sent no handshake this wire knows");
    }
    step = wire_get_u32(payload);
    payload += 4;
    length -= 4;
    if (step == STEP_MISMATCH && engine_state_of(connection) == STATE_LISTENER_PROOF) {
        return refuse_mismatch(connection, payload, length);
    }
    switch (engine_state_of(connection)) {
    case STATE_CHALLENGE:
        return step == STEP_CHALLENGE ? answer_challenge(connection, payload, length)
                                      : refuse_handshake(connection, "the other side sent no handshake this wire knows");
    case STATE_LISTENER_PROOF:
        return step == STEP_LISTENER_PROOF
                   ? check_listener_proof(connection, payload, length)
                   : refuse_handshake(connection, "the other side sent no handshake this wire knows");
    case STATE_CONNECTOR_PROOF:
        return step == STEP_CONNECTOR_PROOF
                   ? check_connector_proof(connection, payload, length)
                   : refuse_handshake(connection, "the other side could not prove the session's secret");
    case STATE_WELCOME:
        if (step != STEP_WELCOME || length != 4) {
            return refuse_handshake(connection, "the listener did not welcome this side's proof: the secrets differ");
        }
        handshake_passed(connection);
        return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    default:
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
}

/* Opening. */

static engine_outcome check_opening(engine *engine, const weivel_standard_wire_engine_opening *read,
                                    engine_export **export) {
    if ((read->role != (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_ROLE_ACCEPTED && read->role != (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_ROLE_CONNECTED) ||
        read->secret == NULL || read->secret_length < WEIVEL_STANDARD_WIRE_SECRET_MINIMUM ||
        read->secret_length > WEIVEL_STANDARD_WIRE_SECRET_LIMIT || read->nonce == NULL || read->try_write == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    *export = NULL;
    if (read->export_id != 0) {
        *export = engine_export_of(engine, read->export_id);
        if (*export == NULL) {
            return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
        }
    }
    if (nonce_is_zero(read->nonce)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_REFUSED;
    }
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

static void free_unopened(engine_connection *connection) {
    weivel_standard_lock_destroy(connection->lock);
    weivel_standard_memory_release(connection->ended_record);
    weivel_standard_memory_release(connection->cancels_ran_record);
    weivel_standard_memory_release(connection);
}

engine_outcome engine_open_call(weivel_standard_wire_engine *handle, const weivel_standard_wire_engine_opening *opening,
                                uint64_t *id) {
    engine *engine = ENGINE_OF(handle);
    weivel_standard_wire_engine_opening read;
    engine_connection *connection;
    engine_export *export;
    engine_outcome outcome;
    int fresh;
    if (engine == NULL || opening == NULL || id == NULL || opening->size < OPENING_FIRST_SHAPE) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    weivel_standard_sized_read(&read, sizeof read, opening);
    outcome = check_opening(engine, &read, &export);
    if (outcome != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        return outcome;
    }
    connection = weivel_standard_memory_allocate_zeroed(1, sizeof *connection);
    if (connection == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    connection->id = engine_next_id(engine);
    connection->lock = weivel_standard_lock_create();
    if (connection->lock == NULL || !engine_record_reserve_end(connection)) {
        free_unopened(connection);
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    connection->engine = engine;
    connection->role = read.role;
    connection->export = export;
    memcpy(connection->secret, read.secret, read.secret_length);
    connection->secret_length = read.secret_length;
    memcpy(connection->own_nonce, read.nonce, NONCE);
    connection->deadline_milliseconds =
        read.deadline_milliseconds == 0 ? ENGINE_DEFAULT_DEADLINE : read.deadline_milliseconds;
    connection->try_write = read.try_write;
    connection->try_write_context = read.try_write_context;
    connection->signal = read.signal;
    weivel_standard_lock_acquire(engine->registry);
    fresh = remember_nonce(engine, read.nonce);
    if (fresh) {
        if (read.now > engine->now) {
            engine->now = read.now;
        }
        connection->deadline = read.now + (int64_t)connection->deadline_milliseconds;
        connection->state = read.role == (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_ROLE_CONNECTED ? STATE_LISTENER_PROOF : STATE_CHALLENGE;
        connection->references = 1;
        engine_connection_retain(connection);
        connection->next = engine->connections;
        engine->connections = connection;
    }
    weivel_standard_lock_release(engine->registry);
    if (!fresh) {
        free_unopened(connection);
        return WEIVEL_STANDARD_WIRE_ENGINE_REFUSED;
    }
    *id = connection->id;
    engine_handshake_begin(connection);
    engine_connection_release(connection);
    engine_announce_deadline(engine);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/* Feeding. */

static size_t frame_limit(engine_connection *connection) {
    return engine_state_of(connection) < STATE_AWAITING_LIST ? ENGINE_HANDSHAKE_FRAME_LIMIT
                                                    : connection->engine->limits.frame_bytes;
}

/** Grows the frame being read to hold `length` bytes; 0 when memory ran out. */
static int grow_reading(engine_connection *connection, size_t length) {
    size_t capacity = connection->reading_capacity == 0 ? 64 : connection->reading_capacity;
    uint8_t *grown;
    if (length <= connection->reading_capacity) {
        return 1;
    }
    while (capacity < length) {
        capacity = capacity > SIZE_MAX / 2 ? length : capacity * 2;
    }
    grown = weivel_standard_memory_reallocate(connection->reading, capacity);
    if (grown == NULL) {
        return 0;
    }
    connection->reading = grown;
    connection->reading_capacity = capacity;
    return 1;
}

/**
 * Takes the bytes the frame being read still needs; answers how many it took, or SIZE_MAX for a length refused. The
 * frame's memory grows only as its bytes arrive, so a length prefix alone makes the engine allocate nothing.
 */
static size_t take_bytes(engine_connection *connection, const uint8_t *bytes, size_t length) {
    size_t wanted;
    size_t taken;
    if (connection->reading_length < 4) {
        wanted = 4 - connection->reading_length;
    } else {
        wanted = (size_t)wire_get_u32(connection->reading) + 4 - connection->reading_length;
    }
    taken = wanted < length ? wanted : length;
    if (!grow_reading(connection, connection->reading_length + taken)) {
        return SIZE_MAX;
    }
    memcpy(connection->reading + connection->reading_length, bytes, taken);
    connection->reading_length += taken;
    if (connection->reading_length == 4) {
        size_t total = (size_t)wire_get_u32(connection->reading) + 4;
        if (total < WEIVEL_STANDARD_WIRE_HEADER_SIZE || total > frame_limit(connection)) {
            return SIZE_MAX;
        }
    }
    return taken;
}

static int frame_is_whole(const engine_connection *connection) {
    return connection->reading_length >= 4 &&
           connection->reading_length == (size_t)wire_get_u32(connection->reading) + 4;
}

static engine_outcome act_on_frame(engine_connection *connection) {
    weivel_standard_wire_header header;
    const uint8_t *payload = NULL;
    size_t length = 0;
    uint32_t state;
    memset(&header, 0, sizeof header);
    header.size = (uint32_t)sizeof header;
    if (weivel_standard_wire_frame_parse(connection->reading, connection->reading_length, &header, &payload,
                                         &length) != WEIVEL_STATUS_OK) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    weivel_standard_lock_acquire(connection->lock);
    state = connection->state;
    weivel_standard_lock_release(connection->lock);
    if (state < STATE_AWAITING_LIST) {
        if (header.kind != (uint32_t)WEIVEL_STANDARD_WIRE_HELLO) {
            return refuse_handshake(connection, "the other side sent no handshake this wire knows");
        }
        return engine_handshake_frame(connection, payload, length);
    }
    if (state == STATE_AWAITING_LIST) {
        return header.kind == (uint32_t)WEIVEL_STANDARD_WIRE_LIST ? engine_read_list(connection, payload, length)
                                                        : WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    if (state != STATE_OPEN) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    return engine_dispatch(connection, &header, payload, length);
}

/** Past the hard bounds the connection ends; past the high-water marks feed answers PAUSE. */
static engine_outcome backpressure(engine_connection *connection) {
    engine *engine = connection->engine;
    uint32_t records;
    uint32_t frames;
    uint32_t queued;
    int high;
    weivel_standard_lock_acquire(connection->lock);
    weivel_standard_lock_acquire(engine->queue);
    records = connection->records;
    frames = connection->feed_frames;
    queued = connection->queued_frames;
    high = records > engine->bounds.records_high || frames > engine->bounds.feed_frames_high ||
           queued > engine->bounds.frames_high;
    if (high) {
        connection->paused = 1;
    }
    weivel_standard_lock_release(engine->queue);
    weivel_standard_lock_release(connection->lock);
    if (records > engine->bounds.records_bound || frames > engine->bounds.feed_frames_bound ||
        queued > engine->bounds.frames_bound) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    return high ? WEIVEL_STANDARD_WIRE_ENGINE_PAUSE : WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/**
 * 1, once per end, when the drop's cancels all finished; a call read after the end is refused, never served, so no
 * cancel follows. The caller holds the lock.
 */
static int takes_cancels_ran_locked(engine_connection *connection) {
    int reports = connection->state == STATE_ENDED && !connection->cancels_reported && connection->cancels_running == 0;
    connection->cancels_reported |= (uint32_t)reports;
    return reports;
}

static void report_cancels_ran_if_settled(engine_connection *connection) {
    engine_record *record = NULL;
    weivel_standard_lock_acquire(connection->lock);
    if (takes_cancels_ran_locked(connection)) {
        record = connection->cancels_ran_record;
        connection->cancels_ran_record = NULL;
    }
    weivel_standard_lock_release(connection->lock);
    if (record != NULL) {
        engine_record_queue(connection->engine, record);
    }
}

void engine_cancel_finished(engine_connection *connection) {
    weivel_standard_lock_acquire(connection->lock);
    connection->cancels_running--;
    weivel_standard_lock_release(connection->lock);
    report_cancels_ran_if_settled(connection);
}

static uint32_t why_of_feed(engine_connection *connection, engine_outcome outcome) {
    if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY) {
        return WEIVEL_STANDARD_WIRE_ENGINE_WHY_MEMORY;
    }
    return engine_state_of(connection) < STATE_AWAITING_LIST ? WEIVEL_STANDARD_WIRE_ENGINE_WHY_HANDSHAKE
                                                   : WEIVEL_STANDARD_WIRE_ENGINE_WHY_PROTOCOL;
}

engine_outcome engine_feed_call(weivel_standard_wire_engine *handle, uint64_t id, const uint8_t *bytes,
                                size_t length, weivel_standard_wire_engine_area *area, uint32_t *count,
                                uint32_t *pending) {
    engine *engine = ENGINE_OF(handle);
    engine_connection *connection;
    engine_outcome outcome = WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    (void)area;
    if (engine == NULL || (bytes == NULL && length > 0)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    if (count != NULL) {
        *count = 0;
    }
    connection = engine_find_connection(engine, id);
    if (connection == NULL) {
        return engine_no_connection(engine, id);
    }
    while (length > 0 && outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        size_t taken;
        if (engine_state_of(connection) == STATE_ENDED) {
            outcome = WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
            break;
        }
        taken = take_bytes(connection, bytes, length);
        if (taken == SIZE_MAX) {
            outcome = WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
            break;
        }
        bytes += taken;
        length -= taken;
        if (frame_is_whole(connection)) {
            outcome = act_on_frame(connection);
            connection->reading_length = 0;
            if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
                outcome = backpressure(connection);
                if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_PAUSE && length > 0) {
                    outcome = WEIVEL_STANDARD_WIRE_ENGINE_DONE;
                }
            }
        }
    }
    if (engine_state_of(connection) == STATE_ENDED) {
        outcome = WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    } else if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_ENDED || outcome == WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY) {
        engine_end_connection(engine, connection,
                              outcome == WEIVEL_STANDARD_WIRE_ENGINE_ENDED && backpressure(connection) ==
                                                                                 WEIVEL_STANDARD_WIRE_ENGINE_ENDED
                                  ? WEIVEL_STANDARD_WIRE_ENGINE_WHY_BOUND
                                  : why_of_feed(connection, outcome),
                              "the other side sent bytes this wire refuses");
        outcome = WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    engine_connection_release(connection);
    if (pending != NULL) {
        *pending = engine_pending(engine);
    }
    return outcome;
}

/* Ending. */

/** Wakes every call this side made that waits on the connection, as answered with the binding's error. */
void engine_fail_waiting(engine_connection *connection);

/** Lets go every stand-in of the connection, mirrors' included, as tombstones answering REFUSED until destroy. */
static void detach_stand_ins(engine_connection *connection) {
    engine *engine = connection->engine;
    engine_stand_in *stand_in;
    size_t at;
    weivel_standard_lock_acquire(connection->lock);
    stand_in = connection->stand_ins;
    connection->stand_ins = NULL;
    connection->stand_in_count = 0;
    weivel_standard_lock_acquire(engine->counts);
    for (; stand_in != NULL; stand_in = stand_in->next_on_connection) {
        stand_in->held = 0;
        stand_in->connection = NULL;
    }
    for (at = 0; at < connection->mirror_count; at++) {
        engine_mirror *mirror = connection->mirrors[at];
        if (mirror == NULL) {
            continue;
        }
        mirror->connection = NULL;
        if (mirror->stand_in != NULL) {
            mirror->stand_in->held = 0;
            mirror->stand_in->connection = NULL;
        }
    }
    weivel_standard_lock_release(engine->counts);
    weivel_standard_lock_release(connection->lock);
}

/** Takes an ended connection off the engine's list once nothing runs into it; its memory goes with its last holder. */
static void retire_if_done(engine_connection *connection) {
    engine *engine = connection->engine;
    engine_connection **link;
    int retires;
    weivel_standard_lock_acquire(connection->lock);
    retires = connection->state == STATE_ENDED && connection->end_finished && connection->runs_in_flight == 0 &&
              !connection->retired;
    connection->retired |= (uint32_t)retires;
    weivel_standard_lock_release(connection->lock);
    if (!retires) {
        return;
    }
    weivel_standard_lock_acquire(engine->registry);
    for (link = &engine->connections; *link != NULL; link = &(*link)->next) {
        if (*link == connection) {
            *link = connection->next;
            break;
        }
    }
    weivel_standard_lock_release(engine->registry);
    detach_stand_ins(connection);
    engine_connection_release(connection);
}

/** Releases what the connection held for the other side and closes it, once nothing runs into it any more. */
static void finish_end(engine_connection *connection) {
    engine *engine = connection->engine;
    engine_listings_end(connection);
    engine_mirrors_end(connection);
    engine_finish_runs_of(connection);
    engine_record_ended(connection);
    engine_announce_deadline(engine);
    retire_if_done(connection);
}

engine_outcome engine_end_connection(engine *engine, engine_connection *connection, uint32_t why,
                                     const char *detail) {
    engine_run *cancels;
    int finishes;
    int signals;
    weivel_standard_lock_acquire(connection->lock);
    if (connection->state == STATE_ENDED) {
        weivel_standard_lock_release(connection->lock);
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    connection->state = STATE_ENDED;
    connection->why_ended = why;
    snprintf(connection->detail_ended, sizeof connection->detail_ended, "%s", detail == NULL ? "" : detail);
    if (!connection->writing) {
        engine_free_outgoing(connection);
    }
    cancels = engine_cancels_take_locked(connection);
    signals = connection->signal != NULL;
    if (signals) {
        connection->runs_in_flight++;
    }
    finishes = connection->runs_in_flight == 0;
    connection->end_finished = finishes;
    weivel_standard_lock_release(connection->lock);
    if (signals) {
        connection->signal(connection->try_write_context, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_OUTGOING);
    } else {
        engine_record_u64(engine, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_OUTGOING, NULL, connection->id);
    }
    engine_fail_waiting(connection);
    weivel_standard_lock_wake_waiters(connection->lock);
    engine_cancels_submit(engine, cancels);
    report_cancels_ran_if_settled(connection);
    if (finishes) {
        finish_end(connection);
    } else if (signals) {
        engine_run_returned(connection);
    }
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/** A run into what this connection handed across returned; the last one after an end finishes it. */
void engine_run_returned(engine_connection *connection) {
    int finishes;
    weivel_standard_lock_acquire(connection->lock);
    connection->runs_in_flight--;
    finishes = connection->state == STATE_ENDED && connection->runs_in_flight == 0 && !connection->end_finished;
    if (finishes) {
        connection->end_finished = 1;
    }
    weivel_standard_lock_release(connection->lock);
    weivel_standard_lock_wake_waiters(connection->lock);
    if (finishes) {
        finish_end(connection);
    } else {
        retire_if_done(connection);
    }
}

engine_outcome engine_end_call(weivel_standard_wire_engine *handle, uint64_t id, uint32_t why, uint32_t *pending) {
    engine *engine = ENGINE_OF(handle);
    engine_connection *connection;
    engine_outcome outcome;
    if (engine == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    connection = engine_find_connection(engine, id);
    if (connection == NULL) {
        return engine_no_connection(engine, id);
    }
    outcome = engine_end_connection(engine, connection, why == 0 ? WEIVEL_STANDARD_WIRE_ENGINE_WHY_HOST : why,
                                    "the host ended the connection or its transport closed");
    engine_connection_release(connection);
    if (pending != NULL) {
        *pending = engine_pending(engine);
    }
    return outcome;
}
