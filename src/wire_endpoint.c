#include "wire_endpoint_internal.h"

#include "allocation.h"
#include "hmac.h"
#include "lock.h"
#include "report.h"
#include "sized.h"
#include "wire_bytes.h"
#include "wire_stream.h"

#include <string.h>

#define LENGTH_PREFIX_SIZE 4u
#define FIRST_READ_CHUNK ((size_t)64 * 1024)
#define NONCE_BYTES 32u
#define PROOF_BYTES WEIVEL_STANDARD_SHA256_BYTES
#define HANDSHAKE_FRAME_LIMIT (WEIVEL_STANDARD_WIRE_HEADER_SIZE + 128u)
#define SESSION_FIRST_SHAPE (offsetof(weivel_standard_wire_session, deadline_milliseconds) + sizeof(uint32_t))

/** The steps of the handshake, each a HELLO frame whose payload begins with its step. */
typedef enum handshake_step {
    STEP_CHALLENGE = 1,
    STEP_LISTENER_PROOF = 2,
    STEP_CONNECTOR_PROOF = 3,
    STEP_WELCOME = 4,
    STEP_MISMATCH = 5
} handshake_step;

/** Why a listener refused before proving anything: which of the two the connecting side named differently. */
typedef enum mismatch_reason { MISMATCH_VERSION = 1, MISMATCH_CONTRACT = 2 } mismatch_reason;

static const char LISTENER_LABEL[] = "weivel wire listener proof";
static const char CONNECTOR_LABEL[] = "weivel wire connector proof";

/** What a listener and every connection it accepted share: how many are alive and how many await their handshake. */
typedef struct listener_census {
    weivel_standard_lock *lock;
    size_t references;
    size_t live;
    size_t pending;
} listener_census;

struct weivel_standard_wire_listener {
    wire_stream_listener *stream;
    listener_census *census;
    weivel_standard_lock *lock;
    size_t references;
};

typedef enum connection_side { SIDE_ACCEPTED = 1, SIDE_CONNECTED = 2 } connection_side;

struct weivel_standard_wire_connection {
    wire_stream *stream;
    weivel_standard_lock *write_lock;
    weivel_standard_lock *reference_lock;
    size_t references;
    connection_side side;
    int handshaken;
    int awaiting_handshake;
    listener_census *census;
};

/** A handshake's session as read within its size, and when it must be done by. */
typedef struct handshake_terms {
    const uint8_t *secret;
    size_t secret_length;
    uint8_t fingerprint[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES];
    uint32_t version;
    uint32_t wait;
    uint64_t deadline;
} handshake_terms;

static weivel_standard_wire_outcome refuse(weivel_standard_refusal *refusal, weivel_standard_wire_outcome outcome,
                                           const char *reason, long code) {
    weivel_standard_refusal_texts texts;
    if (refusal == NULL || outcome == WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY) {
        return outcome;
    }
    texts.path = weivel_standard_format_text("");
    texts.detail = code == 0 ? weivel_standard_format_text("%s", reason)
                             : weivel_standard_format_text("%s (system error %ld)", reason, code);
    texts.fix = weivel_standard_format_text("give an endpoint in a directory only this user can reach, and the same "
                                            "secret, wire version and contracts on both sides");
    if (!weivel_standard_fill_refusal(refusal, outcome == WEIVEL_STANDARD_WIRE_MALFORMED
                                                   ? WEIVEL_STANDARD_REFUSAL_MALFORMED_CALL
                                                   : WEIVEL_STANDARD_REFUSAL_UNREADABLE,
                                      texts)) {
        return WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY;
    }
    return outcome;
}

void (*wire_stream_pause_at)(int point);

static weivel_standard_wire_outcome refuse_stream(weivel_standard_refusal *refusal,
                                                  weivel_standard_wire_outcome outcome,
                                                  const wire_stream_error *error) {
    return refuse(refusal, outcome, error->reason == NULL ? "the system failed the call" : error->reason,
                  error->code);
}

static int refusal_is_unusable(const weivel_standard_refusal *refusal) {
    return refusal != NULL && weivel_standard_refusal_is_unusable(refusal);
}

static listener_census *make_census(void) {
    listener_census *census = weivel_standard_memory_allocate_zeroed(1, sizeof *census);
    if (census == NULL) {
        return NULL;
    }
    census->lock = weivel_standard_lock_create();
    if (census->lock == NULL) {
        weivel_standard_memory_release(census);
        return NULL;
    }
    census->references = 1;
    return census;
}

static void release_census(listener_census *census) {
    int last;
    weivel_standard_lock_acquire(census->lock);
    last = --census->references == 0;
    weivel_standard_lock_release(census->lock);
    if (last) {
        weivel_standard_lock_destroy(census->lock);
        weivel_standard_memory_release(census);
    }
}

/** Counts one more accepted connection awaiting its handshake; 0 when the listener holds all it takes. */
static int admit_to_census(listener_census *census) {
    int admitted;
    weivel_standard_lock_acquire(census->lock);
    admitted = census->live < WEIVEL_STANDARD_WIRE_CONNECTION_LIMIT &&
               census->pending < WEIVEL_STANDARD_WIRE_PENDING_LIMIT;
    if (admitted) {
        census->live++;
        census->pending++;
        census->references++;
    }
    weivel_standard_lock_release(census->lock);
    return admitted;
}

static void end_awaiting(weivel_standard_wire_connection *connection) {
    if (connection->census == NULL || !connection->awaiting_handshake) {
        return;
    }
    weivel_standard_lock_acquire(connection->census->lock);
    connection->census->pending--;
    weivel_standard_lock_release(connection->census->lock);
    connection->awaiting_handshake = 0;
}

static void leave_census(weivel_standard_wire_connection *connection) {
    if (connection->census == NULL) {
        return;
    }
    end_awaiting(connection);
    weivel_standard_lock_acquire(connection->census->lock);
    connection->census->live--;
    weivel_standard_lock_release(connection->census->lock);
    release_census(connection->census);
    connection->census = NULL;
}

static void free_listener(weivel_standard_wire_listener *listener) {
    if (listener->stream != NULL) {
        weivel_standard_wire_stream_listener_close(listener->stream);
    }
    if (listener->census != NULL) {
        release_census(listener->census);
    }
    weivel_standard_lock_destroy(listener->lock);
    weivel_standard_memory_release(listener);
}

weivel_standard_wire_outcome weivel_standard_wire_listen(const char *endpoint,
                                                         weivel_standard_wire_listener **listener,
                                                         weivel_standard_refusal *refusal) {
    wire_stream_error error = {NULL, 0};
    weivel_standard_wire_listener *made;
    weivel_standard_wire_outcome outcome;
    if (refusal_is_unusable(refusal)) {
        return WEIVEL_STANDARD_WIRE_MALFORMED;
    }
    if (endpoint == NULL || listener == NULL) {
        return refuse(refusal, WEIVEL_STANDARD_WIRE_MALFORMED, "the endpoint or the listener is NULL", 0);
    }
    *listener = NULL;
    made = weivel_standard_memory_allocate_zeroed(1, sizeof *made);
    if (made == NULL) {
        return WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY;
    }
    made->references = 1;
    made->lock = weivel_standard_lock_create();
    made->census = make_census();
    if (made->lock == NULL || made->census == NULL) {
        free_listener(made);
        return WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY;
    }
    outcome = weivel_standard_wire_stream_listen(endpoint, &made->stream, &error);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        made->stream = NULL;
        free_listener(made);
        return refuse_stream(refusal, outcome, &error);
    }
    *listener = made;
    return WEIVEL_STANDARD_WIRE_DONE;
}

static weivel_standard_wire_outcome make_connection(wire_stream *stream, connection_side side,
                                                    weivel_standard_wire_connection **connection) {
    weivel_standard_wire_connection *made = weivel_standard_memory_allocate_zeroed(1, sizeof *made);
    if (made == NULL) {
        weivel_standard_wire_stream_close(stream);
        return WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY;
    }
    made->write_lock = weivel_standard_lock_create();
    made->reference_lock = weivel_standard_lock_create();
    if (made->write_lock == NULL || made->reference_lock == NULL) {
        weivel_standard_lock_destroy(made->write_lock);
        weivel_standard_lock_destroy(made->reference_lock);
        weivel_standard_memory_release(made);
        weivel_standard_wire_stream_close(stream);
        return WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY;
    }
    made->stream = stream;
    made->side = side;
    made->references = 1;
    *connection = made;
    return WEIVEL_STANDARD_WIRE_DONE;
}

/** Grows the frame's buffer to take the next chunk of a frame `total` bytes long. */
static weivel_standard_wire_outcome grow_for_chunk(weivel_standard_wire_buffer *frame, size_t total, size_t *chunk) {
    size_t wanted;
    uint8_t *grown;
    *chunk = frame->length < FIRST_READ_CHUNK ? FIRST_READ_CHUNK : frame->length;
    if (*chunk > total - frame->length) {
        *chunk = total - frame->length;
    }
    wanted = frame->length + *chunk;
    if (wanted <= frame->capacity) {
        return WEIVEL_STANDARD_WIRE_DONE;
    }
    grown = weivel_standard_memory_reallocate(frame->bytes, wanted);
    if (grown == NULL) {
        return WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY;
    }
    frame->bytes = grown;
    frame->capacity = wanted;
    return WEIVEL_STANDARD_WIRE_DONE;
}

static uint32_t remaining_wait(uint64_t deadline) {
    uint64_t now;
    if (deadline == 0) {
        return WIRE_STREAM_FOREVER;
    }
    now = weivel_standard_wire_stream_now();
    return now >= deadline ? 0 : (uint32_t)(deadline - now > UINT32_MAX - 1 ? UINT32_MAX - 1 : deadline - now);
}

static weivel_standard_wire_outcome receive_rest(wire_stream *stream, weivel_standard_wire_buffer *frame,
                                                 size_t total, uint64_t deadline) {
    while (frame->length < total) {
        size_t chunk;
        size_t received = 0;
        weivel_standard_wire_outcome outcome = grow_for_chunk(frame, total, &chunk);
        if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
            return outcome;
        }
        outcome = weivel_standard_wire_stream_receive(stream, frame->bytes + frame->length, chunk, &received,
                                                      remaining_wait(deadline));
        if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
            return outcome == WEIVEL_STANDARD_WIRE_END_OF_STREAM ? WEIVEL_STANDARD_WIRE_BROKEN : outcome;
        }
        frame->length += chunk;
    }
    return WEIVEL_STANDARD_WIRE_DONE;
}

/** Reads one frame no longer than `limit`, by `deadline` when it is not 0. */
static weivel_standard_wire_outcome read_frame_by(weivel_standard_wire_connection *connection, size_t limit,
                                                  uint64_t deadline, weivel_standard_wire_buffer *frame) {
    uint8_t prefix[LENGTH_PREFIX_SIZE];
    size_t received = 0;
    size_t total;
    weivel_standard_wire_outcome outcome;
    frame->length = 0;
    outcome = weivel_standard_wire_stream_receive(connection->stream, prefix, sizeof prefix, &received,
                                                  remaining_wait(deadline));
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        return outcome;
    }
    total = (size_t)wire_get_u32(prefix) + LENGTH_PREFIX_SIZE;
    if (total < WEIVEL_STANDARD_WIRE_HEADER_SIZE || total > limit) {
        weivel_standard_wire_stream_interrupt(connection->stream);
        return WEIVEL_STANDARD_WIRE_MALFORMED;
    }
    if (frame->capacity < LENGTH_PREFIX_SIZE) {
        outcome = grow_for_chunk(frame, LENGTH_PREFIX_SIZE, &received);
        if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
            return outcome;
        }
    }
    memcpy(frame->bytes, prefix, sizeof prefix);
    frame->length = sizeof prefix;
    return receive_rest(connection->stream, frame, total, deadline);
}

weivel_standard_wire_outcome weivel_standard_wire_read_frame(weivel_standard_wire_connection *connection,
                                                             const weivel_standard_wire_limits *limits,
                                                             weivel_standard_wire_buffer *frame) {
    weivel_standard_wire_limits read = weivel_standard_wire_limits_read(limits);
    if (connection == NULL || !connection->handshaken || frame == NULL ||
        frame->size < WIRE_ENDPOINT_BUFFER_FIRST_SHAPE) {
        return WEIVEL_STANDARD_WIRE_MALFORMED;
    }
    return read_frame_by(connection, read.frame_bytes, 0, frame);
}

static weivel_standard_wire_outcome write_whole(weivel_standard_wire_connection *connection, const uint8_t *frame,
                                                size_t length) {
    weivel_standard_wire_outcome outcome;
    weivel_standard_lock_acquire(connection->write_lock);
    outcome = weivel_standard_wire_stream_send(connection->stream, frame, length);
    weivel_standard_lock_release(connection->write_lock);
    return outcome;
}

/**
 * @implNote The interrupt comes before the lock is let go, or a writer waiting for it would start its frame inside this
 * one. An end of the stream needs none: every later send ends so too, and macOS and Windows would drop what arrived
 * unread.
 */
weivel_standard_wire_outcome weivel_standard_wire_write_frame(weivel_standard_wire_connection *connection,
                                                              const uint8_t *frame, size_t length) {
    weivel_standard_wire_outcome outcome;
    if (connection == NULL || !connection->handshaken || frame == NULL ||
        length < WEIVEL_STANDARD_WIRE_HEADER_SIZE || wire_get_u32(frame) != length - LENGTH_PREFIX_SIZE) {
        return WEIVEL_STANDARD_WIRE_MALFORMED;
    }
    weivel_standard_lock_acquire(connection->write_lock);
    outcome = weivel_standard_wire_stream_send(connection->stream, frame, length);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE && outcome != WEIVEL_STANDARD_WIRE_END_OF_STREAM) {
        weivel_standard_wire_stream_interrupt(connection->stream);
    }
    weivel_standard_lock_release(connection->write_lock);
    return outcome;
}

/** Sends one handshake frame: its step, then `body`. */
static weivel_standard_wire_outcome send_step(weivel_standard_wire_connection *connection, handshake_step step,
                                              const uint8_t *body, size_t body_length) {
    uint8_t frame[HANDSHAKE_FRAME_LIMIT];
    size_t length = WEIVEL_STANDARD_WIRE_HEADER_SIZE + 4 + body_length;
    memset(frame, 0, WEIVEL_STANDARD_WIRE_HEADER_SIZE);
    wire_put_u32(frame, (uint32_t)(length - LENGTH_PREFIX_SIZE));
    wire_put_u32(frame + 4, WEIVEL_STANDARD_WIRE_HELLO);
    wire_put_u32(frame + WEIVEL_STANDARD_WIRE_HEADER_SIZE, (uint32_t)step);
    if (body_length > 0) {
        memcpy(frame + WEIVEL_STANDARD_WIRE_HEADER_SIZE + 4, body, body_length);
    }
    return write_whole(connection, frame, length);
}

/**
 * Receives one handshake frame of `step`, its body exactly `body_length` bytes into `body`. A peer that runs past the
 * deadline is REFUSED, one that sends anything else NOT_TRUSTED and one that leaves BROKEN, never END_OF_STREAM, so a
 * listener's loop never reads a peer's departure as its own interrupt.
 */
static weivel_standard_wire_outcome receive_step(weivel_standard_wire_connection *connection,
                                                 const handshake_terms *terms, handshake_step step, uint8_t *body,
                                                 size_t body_length, handshake_step *arrived,
                                                 weivel_standard_refusal *refusal) {
    weivel_standard_wire_buffer frame;
    weivel_standard_wire_header header;
    const uint8_t *payload = NULL;
    size_t payload_length = 0;
    weivel_standard_wire_outcome outcome;
    memset(&frame, 0, sizeof frame);
    frame.size = (uint32_t)sizeof frame;
    memset(&header, 0, sizeof header);
    header.size = (uint32_t)sizeof header;
    outcome = read_frame_by(connection, HANDSHAKE_FRAME_LIMIT, terms->deadline, &frame);
    if (outcome == WEIVEL_STANDARD_WIRE_DONE &&
        (weivel_standard_wire_frame_parse(frame.bytes, frame.length, &header, &payload, &payload_length) !=
             WEIVEL_STATUS_OK ||
         header.kind != WEIVEL_STANDARD_WIRE_HELLO || payload_length < 4)) {
        outcome = WEIVEL_STANDARD_WIRE_MALFORMED;
    }
    if (outcome == WEIVEL_STANDARD_WIRE_DONE) {
        *arrived = (handshake_step)wire_get_u32(payload);
        if (*arrived != step && *arrived != STEP_MISMATCH) {
            outcome = WEIVEL_STANDARD_WIRE_MALFORMED;
        } else if (payload_length - 4 != (*arrived == STEP_MISMATCH ? 4 : body_length)) {
            outcome = WEIVEL_STANDARD_WIRE_MALFORMED;
        } else {
            memcpy(body, payload + 4, payload_length - 4);
        }
    }
    weivel_standard_wire_buffer_release(&frame);
    if (outcome == WEIVEL_STANDARD_WIRE_DONE || outcome == WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY) {
        return outcome;
    }
    if (outcome == WIRE_STREAM_TIMED_OUT) {
        return refuse(refusal, WEIVEL_STANDARD_WIRE_REFUSED, "the other side did not finish its handshake in time",
                      0);
    }
    return outcome == WEIVEL_STANDARD_WIRE_MALFORMED
               ? refuse(refusal, WEIVEL_STANDARD_WIRE_NOT_TRUSTED,
                        "the other side sent no handshake this wire knows", 0)
               : refuse(refusal, WEIVEL_STANDARD_WIRE_BROKEN, "the other side left during its handshake", 0);
}

static void prove(const handshake_terms *terms, const char *label, const uint8_t *connector_nonce,
                  const uint8_t *listener_nonce, uint8_t proof[PROOF_BYTES]) {
    weivel_standard_hmac_context context;
    uint8_t version[4];
    wire_put_u32(version, terms->version);
    weivel_standard_hmac_begin(&context, terms->secret, terms->secret_length);
    weivel_standard_hmac_add(&context, label, strlen(label));
    weivel_standard_hmac_add(&context, version, sizeof version);
    weivel_standard_hmac_add(&context, terms->fingerprint, sizeof terms->fingerprint);
    weivel_standard_hmac_add(&context, connector_nonce, NONCE_BYTES);
    weivel_standard_hmac_add(&context, listener_nonce, NONCE_BYTES);
    weivel_standard_hmac_finish(&context, proof);
}

/** Reads the caller's session within its size; 0 for a session the handshake cannot run with. */
static int read_terms(const weivel_standard_wire_session *session, uint32_t version, handshake_terms *terms) {
    weivel_standard_wire_session read;
    uint32_t wait;
    if (session == NULL || session->size < SESSION_FIRST_SHAPE) {
        return 0;
    }
    weivel_standard_sized_read(&read, sizeof read, session);
    if (read.secret == NULL || read.secret_length < WEIVEL_STANDARD_WIRE_SECRET_MINIMUM ||
        read.secret_length > WEIVEL_STANDARD_WIRE_SECRET_LIMIT) {
        return 0;
    }
    terms->secret = read.secret;
    terms->secret_length = read.secret_length;
    memset(terms->fingerprint, 0, sizeof terms->fingerprint);
    if (read.fingerprint != NULL) {
        memcpy(terms->fingerprint, read.fingerprint, sizeof terms->fingerprint);
    }
    terms->version = version;
    wait = read.deadline_milliseconds == 0 ? WEIVEL_STANDARD_WIRE_HANDSHAKE_DEADLINE : read.deadline_milliseconds;
    terms->wait = wait;
    terms->deadline = weivel_standard_wire_stream_now() + wait;
    return 1;
}

static weivel_standard_wire_outcome refuse_session(weivel_standard_refusal *refusal) {
    return refuse(refusal, WEIVEL_STANDARD_WIRE_MALFORMED,
                  "the session is NULL, below its first shape, or its secret is not 32 to 256 bytes", 0);
}

/**
 * Waits, within the deadline, for the other side to close after reading the mismatch, since a named pipe discards
 * what its client has not read yet when the listener disconnects it.
 */
static void await_departure(weivel_standard_wire_connection *connection, const handshake_terms *terms) {
    uint8_t ignored;
    size_t received = 0;
    weivel_standard_wire_stream_receive(connection->stream, &ignored, 1, &received, remaining_wait(terms->deadline));
}

static weivel_standard_wire_outcome send_mismatch(weivel_standard_wire_connection *connection,
                                                  const handshake_terms *terms, mismatch_reason reason,
                                                  weivel_standard_refusal *refusal) {
    uint8_t body[4];
    wire_put_u32(body, (uint32_t)reason);
    if (send_step(connection, STEP_MISMATCH, body, sizeof body) == WEIVEL_STANDARD_WIRE_DONE) {
        await_departure(connection, terms);
    }
    return refuse(refusal, WEIVEL_STANDARD_WIRE_NOT_TRUSTED,
                  reason == MISMATCH_VERSION ? "the connecting side speaks another wire version"
                                             : "the connecting side crosses other contracts",
                  0);
}

/** The challenge: version, fingerprint and the connecting side's nonce. */
#define CHALLENGE_BYTES (4u + WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES + NONCE_BYTES)

static weivel_standard_wire_outcome answer_challenge(weivel_standard_wire_connection *connection,
                                                     const handshake_terms *terms, uint8_t *connector_nonce,
                                                     uint8_t *listener_nonce, weivel_standard_refusal *refusal) {
    uint8_t challenge[CHALLENGE_BYTES];
    uint8_t answer[NONCE_BYTES + PROOF_BYTES];
    handshake_step arrived = STEP_CHALLENGE;
    weivel_standard_wire_outcome outcome =
        receive_step(connection, terms, STEP_CHALLENGE, challenge, sizeof challenge, &arrived, refusal);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        return outcome;
    }
    if (arrived != STEP_CHALLENGE) {
        return refuse(refusal, WEIVEL_STANDARD_WIRE_NOT_TRUSTED, "the other side sent no handshake this wire knows", 0);
    }
    if (wire_get_u32(challenge) != terms->version) {
        return send_mismatch(connection, terms, MISMATCH_VERSION, refusal);
    }
    if (memcmp(challenge + 4, terms->fingerprint, sizeof terms->fingerprint) != 0) {
        return send_mismatch(connection, terms, MISMATCH_CONTRACT, refusal);
    }
    memcpy(connector_nonce, challenge + 4 + WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES, NONCE_BYTES);
    if (!weivel_standard_wire_stream_random(listener_nonce, NONCE_BYTES)) {
        return refuse(refusal, WEIVEL_STANDARD_WIRE_BROKEN, "the system gave no random bytes", 0);
    }
    memcpy(answer, listener_nonce, NONCE_BYTES);
    prove(terms, LISTENER_LABEL, connector_nonce, listener_nonce, answer + NONCE_BYTES);
    outcome = send_step(connection, STEP_LISTENER_PROOF, answer, sizeof answer);
    return outcome == WEIVEL_STANDARD_WIRE_DONE
               ? outcome
               : refuse(refusal, WEIVEL_STANDARD_WIRE_BROKEN, "the other side left during its handshake", 0);
}

static weivel_standard_wire_outcome check_connector_proof(weivel_standard_wire_connection *connection,
                                                          const handshake_terms *terms,
                                                          const uint8_t *connector_nonce,
                                                          const uint8_t *listener_nonce,
                                                          weivel_standard_refusal *refusal) {
    uint8_t given[PROOF_BYTES];
    uint8_t expected[PROOF_BYTES];
    uint8_t version[4];
    handshake_step arrived = STEP_CONNECTOR_PROOF;
    weivel_standard_wire_outcome outcome =
        receive_step(connection, terms, STEP_CONNECTOR_PROOF, given, sizeof given, &arrived, refusal);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        return outcome;
    }
    prove(terms, CONNECTOR_LABEL, connector_nonce, listener_nonce, expected);
    if (arrived != STEP_CONNECTOR_PROOF ||
        !weivel_standard_bytes_equal_in_constant_time(given, expected, sizeof expected)) {
        return refuse(refusal, WEIVEL_STANDARD_WIRE_NOT_TRUSTED, "the other side could not prove the session's secret",
                      0);
    }
    wire_put_u32(version, terms->version);
    outcome = send_step(connection, STEP_WELCOME, version, sizeof version);
    return outcome == WEIVEL_STANDARD_WIRE_DONE
               ? outcome
               : refuse(refusal, WEIVEL_STANDARD_WIRE_BROKEN, "the other side left during its handshake", 0);
}

static weivel_standard_wire_outcome run_listener_side(weivel_standard_wire_connection *connection,
                                                      const handshake_terms *terms,
                                                      weivel_standard_refusal *refusal) {
    uint8_t connector_nonce[NONCE_BYTES];
    uint8_t listener_nonce[NONCE_BYTES];
    weivel_standard_wire_outcome outcome =
        answer_challenge(connection, terms, connector_nonce, listener_nonce, refusal);
    if (outcome == WEIVEL_STANDARD_WIRE_DONE) {
        outcome = check_connector_proof(connection, terms, connector_nonce, listener_nonce, refusal);
    }
    return outcome;
}

weivel_standard_wire_outcome weivel_standard_wire_handshake(weivel_standard_wire_connection *connection,
                                                            const weivel_standard_wire_session *session,
                                                            weivel_standard_refusal *refusal) {
    handshake_terms terms;
    weivel_standard_wire_outcome outcome;
    if (refusal_is_unusable(refusal)) {
        return WEIVEL_STANDARD_WIRE_MALFORMED;
    }
    if (connection == NULL || connection->side != SIDE_ACCEPTED || connection->handshaken ||
        !connection->awaiting_handshake) {
        return refuse(refusal, WEIVEL_STANDARD_WIRE_MALFORMED,
                      "the connection is NULL, was connected rather than accepted, or its handshake already ran", 0);
    }
    if (!read_terms(session, WEIVEL_STANDARD_WIRE_VERSION, &terms)) {
        return refuse_session(refusal);
    }
    outcome = run_listener_side(connection, &terms, refusal);
    end_awaiting(connection);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        weivel_standard_wire_stream_interrupt(connection->stream);
        return outcome;
    }
    connection->handshaken = 1;
    return WEIVEL_STANDARD_WIRE_DONE;
}

weivel_standard_wire_outcome weivel_standard_wire_accept(weivel_standard_wire_listener *listener,
                                                         weivel_standard_wire_connection **connection,
                                                         weivel_standard_refusal *refusal) {
    wire_stream_error error = {NULL, 0};
    wire_stream *stream = NULL;
    weivel_standard_wire_connection *made = NULL;
    weivel_standard_wire_outcome outcome;
    if (refusal_is_unusable(refusal)) {
        return WEIVEL_STANDARD_WIRE_MALFORMED;
    }
    if (listener == NULL || connection == NULL) {
        return refuse(refusal, WEIVEL_STANDARD_WIRE_MALFORMED, "the listener or the connection is NULL", 0);
    }
    *connection = NULL;
    outcome = weivel_standard_wire_stream_accept(listener->stream, &stream, &error);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        return refuse_stream(refusal, outcome, &error);
    }
    if (!admit_to_census(listener->census)) {
        weivel_standard_wire_stream_close(stream);
        return refuse(refusal, WEIVEL_STANDARD_WIRE_REFUSED,
                      "the listener holds all the connections it takes, or all that may await a handshake", 0);
    }
    outcome = make_connection(stream, SIDE_ACCEPTED, &made);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        weivel_standard_lock_acquire(listener->census->lock);
        listener->census->live--;
        listener->census->pending--;
        weivel_standard_lock_release(listener->census->lock);
        release_census(listener->census);
        return outcome;
    }
    made->census = listener->census;
    made->awaiting_handshake = 1;
    *connection = made;
    return WEIVEL_STANDARD_WIRE_DONE;
}

static weivel_standard_wire_outcome refuse_mismatch(const uint8_t *body, weivel_standard_refusal *refusal) {
    return refuse(refusal, WEIVEL_STANDARD_WIRE_NOT_TRUSTED,
                  wire_get_u32(body) == MISMATCH_VERSION ? "the listener says it speaks another wire version"
                                                         : "the listener says it crosses other contracts",
                  0);
}

static weivel_standard_wire_outcome send_challenge(weivel_standard_wire_connection *connection,
                                                   const handshake_terms *terms, uint8_t *connector_nonce,
                                                   weivel_standard_refusal *refusal) {
    uint8_t challenge[CHALLENGE_BYTES];
    if (!weivel_standard_wire_stream_random(connector_nonce, NONCE_BYTES)) {
        return refuse(refusal, WEIVEL_STANDARD_WIRE_BROKEN, "the system gave no random bytes", 0);
    }
    wire_put_u32(challenge, terms->version);
    memcpy(challenge + 4, terms->fingerprint, sizeof terms->fingerprint);
    memcpy(challenge + 4 + WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES, connector_nonce, NONCE_BYTES);
    return send_step(connection, STEP_CHALLENGE, challenge, sizeof challenge) == WEIVEL_STANDARD_WIRE_DONE
               ? WEIVEL_STANDARD_WIRE_DONE
               : refuse(refusal, WEIVEL_STANDARD_WIRE_BROKEN, "the listener closed before the handshake began", 0);
}

/** Checks the listener's proof before this side sends anything that depends on the secret. */
static weivel_standard_wire_outcome check_listener_proof(weivel_standard_wire_connection *connection,
                                                         const handshake_terms *terms,
                                                         const uint8_t *connector_nonce, uint8_t *listener_nonce,
                                                         weivel_standard_refusal *refusal) {
    uint8_t answer[NONCE_BYTES + PROOF_BYTES];
    uint8_t expected[PROOF_BYTES];
    handshake_step arrived = STEP_LISTENER_PROOF;
    weivel_standard_wire_outcome outcome =
        receive_step(connection, terms, STEP_LISTENER_PROOF, answer, sizeof answer, &arrived, refusal);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        return outcome;
    }
    if (arrived == STEP_MISMATCH) {
        return refuse_mismatch(answer, refusal);
    }
    memcpy(listener_nonce, answer, NONCE_BYTES);
    prove(terms, LISTENER_LABEL, connector_nonce, listener_nonce, expected);
    if (!weivel_standard_bytes_equal_in_constant_time(answer + NONCE_BYTES, expected, sizeof expected)) {
        return refuse(refusal, WEIVEL_STANDARD_WIRE_NOT_TRUSTED,
                      "the listener could not prove the session's secret: it is not the program this session started",
                      0);
    }
    return WEIVEL_STANDARD_WIRE_DONE;
}

static weivel_standard_wire_outcome await_welcome(weivel_standard_wire_connection *connection,
                                                  const handshake_terms *terms, weivel_standard_refusal *refusal) {
    uint8_t version[4];
    handshake_step arrived = STEP_WELCOME;
    weivel_standard_refusal ignored;
    weivel_standard_wire_outcome outcome;
    memset(&ignored, 0, sizeof ignored);
    ignored.size = (uint32_t)sizeof ignored;
    outcome = receive_step(connection, terms, STEP_WELCOME, version, sizeof version, &arrived, &ignored);
    weivel_standard_refusal_release(&ignored);
    if (outcome == WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY) {
        return outcome;
    }
    if (outcome == WEIVEL_STANDARD_WIRE_REFUSED) {
        return refuse(refusal, outcome, "the other side did not finish its handshake in time", 0);
    }
    if (outcome != WEIVEL_STANDARD_WIRE_DONE || arrived != STEP_WELCOME) {
        return refuse(refusal, WEIVEL_STANDARD_WIRE_NOT_TRUSTED,
                      "the listener did not welcome this side's proof: the secrets differ", 0);
    }
    return WEIVEL_STANDARD_WIRE_DONE;
}

static weivel_standard_wire_outcome run_connector_side(weivel_standard_wire_connection *connection,
                                                       const handshake_terms *terms,
                                                       weivel_standard_refusal *refusal) {
    uint8_t connector_nonce[NONCE_BYTES];
    uint8_t listener_nonce[NONCE_BYTES];
    uint8_t proof[PROOF_BYTES];
    weivel_standard_wire_outcome outcome = send_challenge(connection, terms, connector_nonce, refusal);
    if (outcome == WEIVEL_STANDARD_WIRE_DONE) {
        outcome = check_listener_proof(connection, terms, connector_nonce, listener_nonce, refusal);
    }
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        return outcome;
    }
    prove(terms, CONNECTOR_LABEL, connector_nonce, listener_nonce, proof);
    if (send_step(connection, STEP_CONNECTOR_PROOF, proof, sizeof proof) != WEIVEL_STANDARD_WIRE_DONE) {
        return refuse(refusal, WEIVEL_STANDARD_WIRE_BROKEN, "the listener left during the handshake", 0);
    }
    return await_welcome(connection, terms, refusal);
}

weivel_standard_wire_outcome weivel_standard_wire_connect_speaking(const char *endpoint, uint32_t version,
                                                                   const weivel_standard_wire_session *session,
                                                                   weivel_standard_wire_connection **connection,
                                                                   weivel_standard_refusal *refusal) {
    wire_stream_error error = {NULL, 0};
    wire_stream *stream = NULL;
    weivel_standard_wire_connection *made = NULL;
    weivel_standard_wire_outcome outcome;
    handshake_terms terms;
    if (refusal_is_unusable(refusal)) {
        return WEIVEL_STANDARD_WIRE_MALFORMED;
    }
    if (endpoint == NULL || connection == NULL) {
        return refuse(refusal, WEIVEL_STANDARD_WIRE_MALFORMED, "the endpoint or the connection is NULL", 0);
    }
    *connection = NULL;
    if (!read_terms(session, version, &terms)) {
        return refuse_session(refusal);
    }
    outcome = weivel_standard_wire_stream_connect(endpoint, terms.wait, NULL, &stream, &error);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        return refuse_stream(refusal, outcome == WIRE_STREAM_TIMED_OUT ? WEIVEL_STANDARD_WIRE_REFUSED : outcome,
                             &error);
    }
    terms.deadline = weivel_standard_wire_stream_now() + terms.wait;
    outcome = make_connection(stream, SIDE_CONNECTED, &made);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        return outcome;
    }
    outcome = run_connector_side(made, &terms, refusal);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        weivel_standard_wire_connection_close(made);
        return outcome;
    }
    made->handshaken = 1;
    *connection = made;
    return WEIVEL_STANDARD_WIRE_DONE;
}

weivel_standard_wire_outcome weivel_standard_wire_connect(const char *endpoint,
                                                          const weivel_standard_wire_session *session,
                                                          weivel_standard_wire_connection **connection,
                                                          weivel_standard_refusal *refusal) {
    return weivel_standard_wire_connect_speaking(endpoint, WEIVEL_STANDARD_WIRE_VERSION, session, connection,
                                                 refusal);
}

weivel_standard_wire_outcome weivel_standard_wire_connect_unproven(const char *endpoint, uint32_t milliseconds,
                                                                   const wire_stream_stop *stop,
                                                                   weivel_standard_wire_connection **connection,
                                                                   weivel_standard_refusal *refusal) {
    wire_stream_error error = {NULL, 0};
    wire_stream *stream = NULL;
    weivel_standard_wire_outcome outcome;
    if (refusal_is_unusable(refusal)) {
        return WEIVEL_STANDARD_WIRE_MALFORMED;
    }
    if (endpoint == NULL || connection == NULL) {
        return refuse(refusal, WEIVEL_STANDARD_WIRE_MALFORMED, "the endpoint or the connection is NULL", 0);
    }
    *connection = NULL;
    outcome = weivel_standard_wire_stream_connect(
        endpoint, milliseconds == 0 ? WEIVEL_STANDARD_WIRE_HANDSHAKE_DEADLINE : milliseconds, stop,
        &stream, &error);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        return refuse_stream(refusal, outcome == WIRE_STREAM_TIMED_OUT ? WEIVEL_STANDARD_WIRE_REFUSED : outcome,
                             &error);
    }
    return make_connection(stream, SIDE_CONNECTED, connection);
}

void weivel_standard_wire_proven(weivel_standard_wire_connection *connection) {
    if (connection != NULL && connection->awaiting_handshake) {
        end_awaiting(connection);
    }
}

weivel_standard_wire_outcome weivel_standard_wire_receive(weivel_standard_wire_connection *connection, void *bytes,
                                                          size_t length) {
    size_t received = 0;
    if (connection == NULL || (bytes == NULL && length > 0)) {
        return WEIVEL_STANDARD_WIRE_MALFORMED;
    }
    return weivel_standard_wire_stream_receive(connection->stream, bytes, length, &received, WIRE_STREAM_FOREVER);
}

weivel_standard_wire_outcome weivel_standard_wire_send(weivel_standard_wire_connection *connection,
                                                       const void *bytes, size_t length) {
    if (connection == NULL || (bytes == NULL && length > 0)) {
        return WEIVEL_STANDARD_WIRE_MALFORMED;
    }
    return write_whole(connection, bytes, length);
}

weivel_standard_wire_outcome weivel_standard_wire_receive_some(weivel_standard_wire_connection *connection, void *bytes,
                                                               size_t capacity, size_t *received) {
    if (connection == NULL || bytes == NULL || capacity == 0 || received == NULL) {
        return WEIVEL_STANDARD_WIRE_MALFORMED;
    }
    return weivel_standard_wire_stream_receive_some(connection->stream, bytes, capacity, received);
}

int weivel_standard_wire_has_arrived(weivel_standard_wire_connection *connection) {
    return weivel_standard_wire_stream_has_arrived(connection->stream);
}

size_t weivel_standard_wire_try_send(weivel_standard_wire_connection *connection, const void *bytes, size_t length) {
    size_t sent;
    if (connection == NULL || bytes == NULL || length == 0) {
        return 0;
    }
    weivel_standard_lock_acquire(connection->write_lock);
    sent = weivel_standard_wire_stream_try_send(connection->stream, bytes, length);
    weivel_standard_lock_release(connection->write_lock);
    return sent;
}

void weivel_standard_wire_connection_retain(weivel_standard_wire_connection *connection) {
    if (connection != NULL) {
        weivel_standard_lock_acquire(connection->reference_lock);
        connection->references++;
        weivel_standard_lock_release(connection->reference_lock);
    }
}

void weivel_standard_wire_interrupt(weivel_standard_wire_connection *connection) {
    if (connection != NULL) {
        weivel_standard_wire_stream_interrupt(connection->stream);
    }
}

void weivel_standard_wire_connection_close(weivel_standard_wire_connection *connection) {
    int last;
    if (connection == NULL) {
        return;
    }
    weivel_standard_lock_acquire(connection->reference_lock);
    last = --connection->references == 0;
    weivel_standard_lock_release(connection->reference_lock);
    if (!last) {
        return;
    }
    weivel_standard_wire_stream_interrupt(connection->stream);
    weivel_standard_wire_stream_close(connection->stream);
    leave_census(connection);
    weivel_standard_lock_destroy(connection->write_lock);
    weivel_standard_lock_destroy(connection->reference_lock);
    weivel_standard_memory_release(connection);
}

void weivel_standard_wire_listener_retain(weivel_standard_wire_listener *listener) {
    if (listener != NULL) {
        weivel_standard_lock_acquire(listener->lock);
        listener->references++;
        weivel_standard_lock_release(listener->lock);
    }
}

void weivel_standard_wire_listener_interrupt(weivel_standard_wire_listener *listener) {
    if (listener != NULL) {
        weivel_standard_wire_stream_listener_interrupt(listener->stream);
    }
}

void weivel_standard_wire_listener_close(weivel_standard_wire_listener *listener) {
    int last;
    if (listener == NULL) {
        return;
    }
    weivel_standard_lock_acquire(listener->lock);
    last = --listener->references == 0;
    weivel_standard_lock_release(listener->lock);
    if (last) {
        free_listener(listener);
    }
}
