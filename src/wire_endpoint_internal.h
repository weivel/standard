#ifndef WEIVEL_STANDARD_WIRE_ENDPOINT_INTERNAL_H
#define WEIVEL_STANDARD_WIRE_ENDPOINT_INTERNAL_H

#include "weivel/wire_endpoint.h"
#include "wire_stream.h"

#include <stddef.h>

#define WIRE_ENDPOINT_BUFFER_FIRST_SHAPE (offsetof(weivel_standard_wire_buffer, capacity) + sizeof(size_t))

/**
 * weivel_standard_wire_connect, its handshake speaking `version`, so a test can speak a version the library does
 * not.
 */
weivel_standard_wire_outcome weivel_standard_wire_connect_speaking(const char *endpoint, uint32_t version,
                                                                   const weivel_standard_wire_session *session,
                                                                   weivel_standard_wire_connection **connection,
                                                                   weivel_standard_refusal *refusal);

/**
 * Connects to `endpoint` within `milliseconds` and checks the other side's user, running no handshake: the wire
 * engine runs it over the bytes weivel_standard_wire_receive and weivel_standard_wire_send move. END_OF_STREAM once
 * `stop`, NULL for none, asked it to give up.
 */
weivel_standard_wire_outcome weivel_standard_wire_connect_unproven(const char *endpoint, uint32_t milliseconds,
                                                                   const wire_stream_stop *stop,
                                                                   weivel_standard_wire_connection **connection,
                                                                   weivel_standard_refusal *refusal);

/** An accepted connection whose handshake the wire engine ran passed it: it awaits none here any more. */
void weivel_standard_wire_proven(weivel_standard_wire_connection *connection);

/**
 * Reads exactly `length` bytes, waiting as long as it takes, on a connection the engine runs: END_OF_STREAM when the
 * other side closed or the connection was interrupted before any arrived, BROKEN when part way.
 */
weivel_standard_wire_outcome weivel_standard_wire_receive(weivel_standard_wire_connection *connection, void *bytes,
                                                          size_t length);

/**
 * Reads what has arrived, at least one byte and at most `capacity`, waiting as long as it takes, on a connection the
 * engine runs: END_OF_STREAM when the other side closed or the connection was interrupted before any arrived.
 */
weivel_standard_wire_outcome weivel_standard_wire_receive_some(weivel_standard_wire_connection *connection, void *bytes,
                                                               size_t capacity, size_t *received);

/** 1 when weivel_standard_wire_receive_some would not wait: bytes arrived, or the stream ended. */
int weivel_standard_wire_has_arrived(weivel_standard_wire_connection *connection);

/** Writes what the transport takes now without waiting, under the connection's write lock; answers how many bytes. */
size_t weivel_standard_wire_try_send(weivel_standard_wire_connection *connection, const void *bytes, size_t length);

/** Writes all `length` bytes under the connection's write lock, on a connection the engine runs. */
weivel_standard_wire_outcome weivel_standard_wire_send(weivel_standard_wire_connection *connection,
                                                       const void *bytes, size_t length);

#endif
