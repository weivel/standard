#ifndef WEIVEL_STANDARD_WIRE_STREAM_H
#define WEIVEL_STANDARD_WIRE_STREAM_H

#include "weivel/wire_endpoint.h"

#include <stddef.h>
#include <stdint.h>

/**
 * The byte stream a connection runs over, one implementation per platform, as the file module is split: a Unix
 * domain socket, or a named pipe. Each checks who is at the other end before it hands out a stream, and supplies the
 * clock and the randomness the handshake needs; frames, the handshake, the counts and the locks are
 * `wire_endpoint.c`'s.
 */
typedef struct wire_stream wire_stream;
typedef struct wire_stream_listener wire_stream_listener;

/** Why a stream call did not end DONE: a sentence, and the system's error number, 0 when there is none. */
typedef struct wire_stream_error {
    const char *reason;
    long code;
} wire_stream_error;

/** A receive that ran past its wait, which only a handshake's reads give one. */
#define WIRE_STREAM_TIMED_OUT ((weivel_standard_wire_outcome)100)
/** A receive that waits as long as it takes. */
#define WIRE_STREAM_FOREVER UINT32_MAX

weivel_standard_wire_outcome weivel_standard_wire_stream_listen(const char *endpoint, wire_stream_listener **listener,
                                                                wire_stream_error *error);

/** Waits for a connection from the listener's own user; NOT_TRUSTED, the connection closed, for another user. */
weivel_standard_wire_outcome weivel_standard_wire_stream_accept(wire_stream_listener *listener, wire_stream **stream,
                                                                wire_stream_error *error);

/** Asked while a connect waits: 1 once it is to give up. */
typedef struct wire_stream_stop {
    int (*asked)(void *context);
    void *context;
} wire_stream_stop;

/** The longest a waiting connect goes without asking its `stop`, in milliseconds. */
#define WIRE_STREAM_CONNECT_STEP 50u

/** How long a connect that was turned away, or on Windows hung up on, waits before it tries again, in milliseconds. */
#define WIRE_STREAM_HUNG_UP_PAUSE 10u

/**
 * Connects within `milliseconds`: REFUSED when a listener that is alive took no connection in that time, its queue full
 * or its pipe busy, NO_ENDPOINT when none listens, NOT_TRUSTED when another user does, BROKEN when its user cannot be
 * read, END_OF_STREAM once `stop`, NULL for none, asked it to give up. A Windows listener that hangs up before its
 * user was read is tried again in that time; elsewhere the system still tells the user of a side that hung up.
 */
weivel_standard_wire_outcome weivel_standard_wire_stream_connect(const char *endpoint, uint32_t milliseconds,
                                                                 const wire_stream_stop *stop, wire_stream **stream,
                                                                 wire_stream_error *error);

/**
 * Reads exactly `length` bytes, waiting at most `milliseconds` for each piece, or for ever. END_OF_STREAM when the
 * other side closed, or the stream was interrupted, before any of them arrived; BROKEN when it closed part way,
 * `*received` saying how many came; WIRE_STREAM_TIMED_OUT when a wait ran out.
 */
weivel_standard_wire_outcome weivel_standard_wire_stream_receive(wire_stream *stream, void *bytes, size_t length,
                                                                 size_t *received, uint32_t milliseconds);

/**
 * Reads what has arrived, at least one byte and at most `capacity`, waiting as long as it takes; END_OF_STREAM when the
 * other side closed, or the stream was interrupted, before any arrived.
 */
weivel_standard_wire_outcome weivel_standard_wire_stream_receive_some(wire_stream *stream, void *bytes, size_t capacity,
                                                                      size_t *received);

/**
 * 1 when a receive would not wait: bytes arrived, or the stream ended. 0 on a stream a send found ended means the other
 * side stopped receiving and stayed, since one that left has its end here to read.
 */
int weivel_standard_wire_stream_has_arrived(wire_stream *stream);

/** Writes all `length` bytes; END_OF_STREAM when the other side has gone or the stream was interrupted. */
weivel_standard_wire_outcome weivel_standard_wire_stream_send(wire_stream *stream, const void *bytes, size_t length);

/**
 * Writes what the stream takes now, never waiting for the other end to read, and answers how many bytes; 0 when it
 * would wait, or once the stream ended or was interrupted.
 */
size_t weivel_standard_wire_stream_try_send(wire_stream *stream, const void *bytes, size_t length);

void weivel_standard_wire_stream_interrupt(wire_stream *stream);
void weivel_standard_wire_stream_close(wire_stream *stream);
void weivel_standard_wire_stream_listener_interrupt(wire_stream_listener *listener);
void weivel_standard_wire_stream_listener_close(wire_stream_listener *listener);

/** Milliseconds from a fixed point, never going back, for the handshake's deadline. */
uint64_t weivel_standard_wire_stream_now(void);

/** Where a connect calls `wire_stream_pause_at`: the endpoint opened, its listener's user not read yet. */
#define WIRE_STREAM_PAUSE_OPENED 1

/** NULL unless a test sets it, while nothing connects: called at each pause point, to act inside its window. */
extern void (*wire_stream_pause_at)(int point);

/** Fills `bytes` from the operating system's random source; 0 when it cannot. */
int weivel_standard_wire_stream_random(void *bytes, size_t length);

#endif
