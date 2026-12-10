#include "wire_endpoint_internal.h"

#include "allocation.h"
#include "lock.h"
#include "report.h"
#include "wire_bytes.h"
#include "wire_stream.h"

#include <string.h>

#define LENGTH_PREFIX_SIZE 4u
#define HELLO_FIXED_SIZE 8u
#define HELLO_FRAME_LIMIT (WEIVEL_STANDARD_WIRE_HEADER_SIZE + HELLO_FIXED_SIZE + WEIVEL_STANDARD_WIRE_SECRET_LIMIT)
#define FIRST_READ_CHUNK ((size_t)64 * 1024)

struct weivel_standard_wire_listener {
    wire_stream_listener *stream;
};

struct weivel_standard_wire_connection {
    wire_stream *stream;
    weivel_standard_lock *write_lock;
};

static weivel_standard_wire_outcome refuse(weivel_standard_refusal *refusal, weivel_standard_wire_outcome outcome,
                                           const char *reason, long code) {
    weivel_standard_refusal_texts texts;
    if (refusal == NULL) {
        return outcome;
    }
    texts.path = weivel_standard_format_text("");
    texts.detail = code == 0 ? weivel_standard_format_text("%s", reason)
                             : weivel_standard_format_text("%s (system error %ld)", reason, code);
    texts.fix = weivel_standard_format_text("give an endpoint in a directory only this user can reach, and the same "
                                            "secret and wire version on both sides");
    if (!weivel_standard_fill_refusal(refusal, outcome == WEIVEL_STANDARD_WIRE_MALFORMED
                                                   ? WEIVEL_STANDARD_REFUSAL_MALFORMED_CALL
                                                   : WEIVEL_STANDARD_REFUSAL_UNREADABLE,
                                      texts)) {
        return WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY;
    }
    return outcome;
}

static weivel_standard_wire_outcome refuse_stream(weivel_standard_refusal *refusal,
                                                  weivel_standard_wire_outcome outcome,
                                                  const wire_stream_error *error) {
    if (outcome == WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY) {
        return outcome;
    }
    return refuse(refusal, outcome, error->reason == NULL ? "the system failed the call" : error->reason,
                  error->code);
}

static int refusal_is_unusable(const weivel_standard_refusal *refusal) {
    return refusal != NULL && weivel_standard_refusal_is_unusable(refusal);
}

static int secret_is_usable(const uint8_t *secret, size_t secret_length) {
    return secret != NULL && secret_length > 0 && secret_length <= WEIVEL_STANDARD_WIRE_SECRET_LIMIT;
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
    outcome = weivel_standard_wire_stream_listen(endpoint, &made->stream, &error);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        weivel_standard_memory_release(made);
        return refuse_stream(refusal, outcome, &error);
    }
    *listener = made;
    return WEIVEL_STANDARD_WIRE_DONE;
}

static weivel_standard_wire_outcome make_connection(wire_stream *stream,
                                                    weivel_standard_wire_connection **connection) {
    weivel_standard_wire_connection *made = weivel_standard_memory_allocate_zeroed(1, sizeof *made);
    if (made == NULL) {
        return WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY;
    }
    made->write_lock = weivel_standard_lock_create();
    if (made->write_lock == NULL) {
        weivel_standard_memory_release(made);
        return WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY;
    }
    made->stream = stream;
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

static weivel_standard_wire_outcome receive_rest(wire_stream *stream, weivel_standard_wire_buffer *frame,
                                                 size_t total) {
    while (frame->length < total) {
        size_t chunk;
        size_t received = 0;
        weivel_standard_wire_outcome outcome = grow_for_chunk(frame, total, &chunk);
        if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
            return outcome;
        }
        outcome = weivel_standard_wire_stream_receive(stream, frame->bytes + frame->length, chunk, &received);
        if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
            return outcome == WEIVEL_STANDARD_WIRE_END_OF_STREAM ? WEIVEL_STANDARD_WIRE_BROKEN : outcome;
        }
        frame->length += chunk;
    }
    return WEIVEL_STANDARD_WIRE_DONE;
}

static weivel_standard_wire_outcome read_frame_within(weivel_standard_wire_connection *connection, size_t limit,
                                                      weivel_standard_wire_buffer *frame) {
    uint8_t prefix[LENGTH_PREFIX_SIZE];
    size_t received = 0;
    size_t total;
    weivel_standard_wire_outcome outcome;
    if (connection == NULL || frame == NULL || frame->size < WIRE_ENDPOINT_BUFFER_FIRST_SHAPE) {
        return WEIVEL_STANDARD_WIRE_MALFORMED;
    }
    frame->length = 0;
    outcome = weivel_standard_wire_stream_receive(connection->stream, prefix, sizeof prefix, &received);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        return outcome;
    }
    total = (size_t)wire_get_u32(prefix) + LENGTH_PREFIX_SIZE;
    if (total < WEIVEL_STANDARD_WIRE_HEADER_SIZE || total > limit || total < LENGTH_PREFIX_SIZE) {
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
    return receive_rest(connection->stream, frame, total);
}

weivel_standard_wire_outcome weivel_standard_wire_read_frame(weivel_standard_wire_connection *connection,
                                                             const weivel_standard_wire_limits *limits,
                                                             weivel_standard_wire_buffer *frame) {
    weivel_standard_wire_limits read = weivel_standard_wire_limits_read(limits);
    return read_frame_within(connection, read.frame_bytes, frame);
}

weivel_standard_wire_outcome weivel_standard_wire_write_frame(weivel_standard_wire_connection *connection,
                                                              const uint8_t *frame, size_t length) {
    weivel_standard_wire_outcome outcome;
    if (connection == NULL || frame == NULL || length < WEIVEL_STANDARD_WIRE_HEADER_SIZE ||
        wire_get_u32(frame) != length - LENGTH_PREFIX_SIZE) {
        return WEIVEL_STANDARD_WIRE_MALFORMED;
    }
    weivel_standard_lock_acquire(connection->write_lock);
    outcome = weivel_standard_wire_stream_send(connection->stream, frame, length);
    weivel_standard_lock_release(connection->write_lock);
    return outcome;
}

static weivel_standard_wire_outcome write_hello(weivel_standard_wire_connection *connection, uint32_t version,
                                                const uint8_t *secret, size_t secret_length) {
    uint8_t hello[HELLO_FRAME_LIMIT];
    size_t length = WEIVEL_STANDARD_WIRE_HEADER_SIZE + HELLO_FIXED_SIZE + secret_length;
    memset(hello, 0, WEIVEL_STANDARD_WIRE_HEADER_SIZE);
    wire_put_u32(hello, (uint32_t)(length - LENGTH_PREFIX_SIZE));
    wire_put_u32(hello + 4, WEIVEL_STANDARD_WIRE_HELLO);
    wire_put_u32(hello + WEIVEL_STANDARD_WIRE_HEADER_SIZE, version);
    wire_put_u32(hello + WEIVEL_STANDARD_WIRE_HEADER_SIZE + 4, (uint32_t)secret_length);
    if (secret_length > 0) {
        memcpy(hello + WEIVEL_STANDARD_WIRE_HEADER_SIZE + HELLO_FIXED_SIZE, secret, secret_length);
    }
    return weivel_standard_wire_write_frame(connection, hello, length);
}

/** A HELLO as it arrived: 0 when the frame is not one. */
static int parse_hello(const weivel_standard_wire_buffer *frame, uint32_t *version, const uint8_t **secret,
                       size_t *secret_length) {
    weivel_standard_wire_header header;
    const uint8_t *payload;
    size_t payload_length;
    memset(&header, 0, sizeof header);
    header.size = (uint32_t)sizeof header;
    if (weivel_standard_wire_frame_parse(frame->bytes, frame->length, &header, &payload, &payload_length) !=
            WEIVEL_STATUS_OK ||
        header.kind != WEIVEL_STANDARD_WIRE_HELLO || payload_length < HELLO_FIXED_SIZE) {
        return 0;
    }
    *version = wire_get_u32(payload);
    *secret_length = wire_get_u32(payload + 4);
    *secret = payload + HELLO_FIXED_SIZE;
    return *secret_length == payload_length - HELLO_FIXED_SIZE;
}

/** Compares in time that depends on the lengths alone, so how much of a guess was right never shows. */
static int secrets_match(const uint8_t *expected, size_t expected_length, const uint8_t *given,
                         size_t given_length) {
    volatile uint8_t difference = 0;
    size_t at;
    if (expected_length != given_length) {
        return 0;
    }
    for (at = 0; at < expected_length; at++) {
        difference |= (uint8_t)(expected[at] ^ given[at]);
    }
    return difference == 0;
}

static weivel_standard_wire_outcome check_hello(weivel_standard_wire_connection *connection, const uint8_t *secret,
                                                size_t secret_length, weivel_standard_refusal *refusal) {
    weivel_standard_wire_buffer frame;
    weivel_standard_wire_outcome outcome;
    const uint8_t *given = NULL;
    size_t given_length = 0;
    uint32_t version = 0;
    memset(&frame, 0, sizeof frame);
    frame.size = (uint32_t)sizeof frame;
    outcome = read_frame_within(connection, HELLO_FRAME_LIMIT, &frame);
    if (outcome == WEIVEL_STANDARD_WIRE_DONE && !parse_hello(&frame, &version, &given, &given_length)) {
        outcome = refuse(refusal, WEIVEL_STANDARD_WIRE_REFUSED, "the first frame was not a HELLO", 0);
    } else if (outcome == WEIVEL_STANDARD_WIRE_DONE && version != WEIVEL_STANDARD_WIRE_VERSION) {
        write_hello(connection, WEIVEL_STANDARD_WIRE_VERSION, NULL, 0);
        outcome = refuse(refusal, WEIVEL_STANDARD_WIRE_REFUSED, "the other side speaks another wire version", 0);
    } else if (outcome == WEIVEL_STANDARD_WIRE_DONE && !secrets_match(secret, secret_length, given, given_length)) {
        outcome = refuse(refusal, WEIVEL_STANDARD_WIRE_REFUSED, "the other side sent a wrong secret", 0);
    } else if (outcome == WEIVEL_STANDARD_WIRE_DONE) {
        outcome = write_hello(connection, WEIVEL_STANDARD_WIRE_VERSION, NULL, 0);
    } else if (outcome == WEIVEL_STANDARD_WIRE_MALFORMED) {
        outcome = refuse(refusal, WEIVEL_STANDARD_WIRE_REFUSED, "the first frame was not a HELLO", 0);
    } else if (outcome != WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY) {
        outcome = refuse(refusal, outcome, "the other side closed before its HELLO", 0);
    }
    weivel_standard_wire_buffer_release(&frame);
    return outcome;
}

weivel_standard_wire_outcome weivel_standard_wire_accept(weivel_standard_wire_listener *listener,
                                                         const uint8_t *secret, size_t secret_length,
                                                         weivel_standard_wire_connection **connection,
                                                         weivel_standard_refusal *refusal) {
    wire_stream_error error = {NULL, 0};
    wire_stream *stream = NULL;
    weivel_standard_wire_connection *made = NULL;
    weivel_standard_wire_outcome outcome;
    if (refusal_is_unusable(refusal)) {
        return WEIVEL_STANDARD_WIRE_MALFORMED;
    }
    if (listener == NULL || connection == NULL || !secret_is_usable(secret, secret_length)) {
        return refuse(refusal, WEIVEL_STANDARD_WIRE_MALFORMED,
                      "the listener or the connection is NULL, or the secret is empty or too long", 0);
    }
    *connection = NULL;
    outcome = weivel_standard_wire_stream_accept(listener->stream, &stream, &error);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        return refuse_stream(refusal, outcome, &error);
    }
    outcome = make_connection(stream, &made);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        weivel_standard_wire_stream_close(stream);
        return outcome;
    }
    outcome = check_hello(made, secret, secret_length, refusal);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        weivel_standard_wire_connection_close(made);
        return outcome;
    }
    *connection = made;
    return WEIVEL_STANDARD_WIRE_DONE;
}

static weivel_standard_wire_outcome await_hello(weivel_standard_wire_connection *connection, uint32_t spoken,
                                                weivel_standard_refusal *refusal) {
    weivel_standard_wire_buffer frame;
    weivel_standard_wire_outcome outcome;
    const uint8_t *given = NULL;
    size_t given_length = 0;
    uint32_t version = 0;
    memset(&frame, 0, sizeof frame);
    frame.size = (uint32_t)sizeof frame;
    outcome = read_frame_within(connection, HELLO_FRAME_LIMIT, &frame);
    if (outcome == WEIVEL_STANDARD_WIRE_DONE && !parse_hello(&frame, &version, &given, &given_length)) {
        outcome = refuse(refusal, WEIVEL_STANDARD_WIRE_REFUSED, "the listener's first frame was not a HELLO", 0);
    } else if (outcome == WEIVEL_STANDARD_WIRE_DONE && version != spoken) {
        outcome = refuse(refusal, WEIVEL_STANDARD_WIRE_REFUSED, "the listener speaks another wire version", 0);
    } else if (outcome == WEIVEL_STANDARD_WIRE_END_OF_STREAM) {
        outcome = refuse(refusal, WEIVEL_STANDARD_WIRE_REFUSED,
                         "the listener closed instead of answering: a wrong secret, or another wire version", 0);
    } else if (outcome != WEIVEL_STANDARD_WIRE_DONE && outcome != WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY) {
        outcome = refuse(refusal, outcome == WEIVEL_STANDARD_WIRE_MALFORMED ? WEIVEL_STANDARD_WIRE_REFUSED : outcome,
                         "the listener's HELLO could not be read", 0);
    }
    weivel_standard_wire_buffer_release(&frame);
    return outcome;
}

weivel_standard_wire_outcome weivel_standard_wire_connect_speaking(const char *endpoint, uint32_t version,
                                                                   const uint8_t *secret, size_t secret_length,
                                                                   weivel_standard_wire_connection **connection,
                                                                   weivel_standard_refusal *refusal) {
    wire_stream_error error = {NULL, 0};
    wire_stream *stream = NULL;
    weivel_standard_wire_connection *made = NULL;
    weivel_standard_wire_outcome outcome;
    if (refusal_is_unusable(refusal)) {
        return WEIVEL_STANDARD_WIRE_MALFORMED;
    }
    if (endpoint == NULL || connection == NULL || !secret_is_usable(secret, secret_length)) {
        return refuse(refusal, WEIVEL_STANDARD_WIRE_MALFORMED,
                      "the endpoint or the connection is NULL, or the secret is empty or too long", 0);
    }
    *connection = NULL;
    outcome = weivel_standard_wire_stream_connect(endpoint, &stream, &error);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        return refuse_stream(refusal, outcome, &error);
    }
    outcome = make_connection(stream, &made);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        weivel_standard_wire_stream_close(stream);
        return outcome;
    }
    outcome = write_hello(made, version, secret, secret_length);
    if (outcome == WEIVEL_STANDARD_WIRE_DONE) {
        outcome = await_hello(made, version, refusal);
    } else if (outcome != WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY) {
        outcome = refuse(refusal, WEIVEL_STANDARD_WIRE_REFUSED, "the listener closed before the HELLO was sent", 0);
    }
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        weivel_standard_wire_connection_close(made);
        return outcome;
    }
    *connection = made;
    return WEIVEL_STANDARD_WIRE_DONE;
}

weivel_standard_wire_outcome weivel_standard_wire_connect(const char *endpoint, const uint8_t *secret,
                                                          size_t secret_length,
                                                          weivel_standard_wire_connection **connection,
                                                          weivel_standard_refusal *refusal) {
    return weivel_standard_wire_connect_speaking(endpoint, WEIVEL_STANDARD_WIRE_VERSION, secret, secret_length,
                                                 connection, refusal);
}

void weivel_standard_wire_interrupt(weivel_standard_wire_connection *connection) {
    if (connection != NULL) {
        weivel_standard_wire_stream_interrupt(connection->stream);
    }
}

void weivel_standard_wire_listener_interrupt(weivel_standard_wire_listener *listener) {
    if (listener != NULL) {
        weivel_standard_wire_stream_listener_interrupt(listener->stream);
    }
}

void weivel_standard_wire_connection_close(weivel_standard_wire_connection *connection) {
    if (connection == NULL) {
        return;
    }
    weivel_standard_wire_stream_close(connection->stream);
    weivel_standard_lock_destroy(connection->write_lock);
    weivel_standard_memory_release(connection);
}

void weivel_standard_wire_listener_close(weivel_standard_wire_listener *listener) {
    if (listener == NULL) {
        return;
    }
    weivel_standard_wire_stream_listener_close(listener->stream);
    weivel_standard_memory_release(listener);
}
