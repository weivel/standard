#ifndef WEIVEL_STANDARD_WIRE_STREAM_H
#define WEIVEL_STANDARD_WIRE_STREAM_H

#include "weivel/wire_endpoint.h"

#include <stddef.h>

/**
 * The byte stream a connection runs over, one implementation per platform, as the file module is split: a Unix
 * domain socket, or a named pipe. Each checks who is at the other end before it hands out a stream; frames, the HELLO
 * and the locks are `wire_endpoint.c`'s.
 */
typedef struct wire_stream wire_stream;
typedef struct wire_stream_listener wire_stream_listener;

/** Why a stream call did not end DONE: a sentence, and the system's error number, 0 when there is none. */
typedef struct wire_stream_error {
    const char *reason;
    long code;
} wire_stream_error;

weivel_standard_wire_outcome weivel_standard_wire_stream_listen(const char *endpoint, wire_stream_listener **listener,
                                                                wire_stream_error *error);

/** Waits for a connection from the listener's own user; REFUSED, the connection closed, for another user. */
weivel_standard_wire_outcome weivel_standard_wire_stream_accept(wire_stream_listener *listener, wire_stream **stream,
                                                                wire_stream_error *error);

weivel_standard_wire_outcome weivel_standard_wire_stream_connect(const char *endpoint, wire_stream **stream,
                                                                 wire_stream_error *error);

/**
 * Reads exactly `length` bytes. END_OF_STREAM when the other side closed, or the stream was interrupted, before any of
 * them arrived; BROKEN when it closed part way, `*received` saying how many came.
 */
weivel_standard_wire_outcome weivel_standard_wire_stream_receive(wire_stream *stream, void *bytes, size_t length,
                                                                 size_t *received);

/** Writes all `length` bytes; END_OF_STREAM when the other side has gone or the stream was interrupted. */
weivel_standard_wire_outcome weivel_standard_wire_stream_send(wire_stream *stream, const void *bytes, size_t length);

void weivel_standard_wire_stream_interrupt(wire_stream *stream);
void weivel_standard_wire_stream_close(wire_stream *stream);
void weivel_standard_wire_stream_listener_interrupt(wire_stream_listener *listener);
void weivel_standard_wire_stream_listener_close(wire_stream_listener *listener);

#endif
