#ifndef WEIVEL_STANDARD_WIRE_ENDPOINT_H
#define WEIVEL_STANDARD_WIRE_ENDPOINT_H

/**
 * @file
 * The default transport `weivel/wire.h`'s frames travel over between two host processes of one user: a Unix domain
 * socket on Linux and macOS, a named pipe on Windows. A host may replace it with any transport that carries whole
 * frames in order; nothing in the codec depends on it.
 *
 * Who may connect. An endpoint is reachable by its own user alone, and each side checks the other before a frame
 * crosses:
 *
 * - POSIX: the endpoint is a socket path whose directory is a directory, not a link, owned by the user and open to no
 *   one else (no group or other permission at all, since some systems ignore a socket's own mode); the socket is made
 *   with mode 0600 before it listens, and each side reads the other's user from the kernel and refuses another.
 *   Nothing already at the path is replaced.
 * - Windows: the endpoint is a local pipe name, `\\.\pipe\<name>`. The listener makes the pipe as its first instance,
 *   owned by the user, with a security descriptor granting the user alone, in byte mode and refusing remote clients;
 *   the connecting side refuses a pipe another user owns.
 * - Both: the side that connects sends a HELLO frame with the wire version and the session's secret, which the
 *   listener compares in constant time before it answers its own HELLO; a wrong secret or another version is refused
 *   and the connection closed.
 *
 * Threads. One connection is safe for one thread reading and any number of threads writing at once: a frame is
 * written whole under the connection's own lock, so two frames never interleave. Reads are made by one thread at a
 * time. weivel_standard_wire_interrupt may be called from any thread, and makes a blocked read or accept return.
 * Every call blocks until it is done.
 */

#include <stddef.h>
#include <stdint.h>

#include "weivel/standard.h"
#include "weivel/standard_api.h"
#include "weivel/wire.h"

/** How a transport call ended. 0 is done. The outcomes are append-only. */
typedef enum weivel_standard_wire_outcome {
    WEIVEL_STANDARD_WIRE_DONE = 0,
    /** The other side closed the connection, or it was interrupted: no frame follows. */
    WEIVEL_STANDARD_WIRE_END_OF_STREAM = 1,
    /** The other side is not to be trusted: another user, a wrong secret, or another wire version. */
    WEIVEL_STANDARD_WIRE_REFUSED = 2,
    /** The system failed the call; the refusal, when given, says how. */
    WEIVEL_STANDARD_WIRE_BROKEN = 3,
    /** A malformed call, or a frame that is not one: shorter than a header, or past the frame limit. */
    WEIVEL_STANDARD_WIRE_MALFORMED = 4,
    WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY = 5
} weivel_standard_wire_outcome;

/** The longest secret a HELLO carries. */
#define WEIVEL_STANDARD_WIRE_SECRET_LIMIT 256u

/** An endpoint listening for connections, opaque, until weivel_standard_wire_listener_close. */
typedef struct weivel_standard_wire_listener weivel_standard_wire_listener;

/** One connection between two processes, opaque, until weivel_standard_wire_connection_close. */
typedef struct weivel_standard_wire_connection weivel_standard_wire_connection;

/**
 * Listens at `endpoint`, as the file doc says.
 *
 * @param endpoint NUL-terminated UTF-8: a socket path, or a local pipe name on Windows. Required.
 * @param listener set to the listener on DONE. Required.
 * @param refusal the caller's empty refusal, or NULL for none; filled on every outcome but DONE, saying why.
 * @return DONE; MALFORMED for a NULL argument, a refusal below its first shape or still holding one, or an endpoint
 * the platform cannot name (too long, not a local pipe name); REFUSED for a directory that is not the user's alone,
 * or anything already at the endpoint; BROKEN; OUT_OF_MEMORY.
 */
WEIVEL_STANDARD_API weivel_standard_wire_outcome weivel_standard_wire_listen(
    const char *endpoint, weivel_standard_wire_listener **listener, weivel_standard_refusal *refusal);

/**
 * Waits for one connection and checks it: the other side's user, then its HELLO.
 *
 * @param secret the session's secret, compared in constant time with the one the HELLO carries; 1 to
 * WEIVEL_STANDARD_WIRE_SECRET_LIMIT bytes. Required.
 * @param connection set to the connection on DONE. Required.
 * @param refusal the caller's empty refusal, or NULL for none; filled on every outcome but DONE.
 * @return DONE; END_OF_STREAM when interrupted, or when the other side closed before its HELLO; REFUSED for another
 * user, a wrong secret or another version, the connection then closed, so the caller accepts again; MALFORMED;
 * BROKEN; OUT_OF_MEMORY.
 */
WEIVEL_STANDARD_API weivel_standard_wire_outcome weivel_standard_wire_accept(
    weivel_standard_wire_listener *listener, const uint8_t *secret, size_t secret_length,
    weivel_standard_wire_connection **connection, weivel_standard_refusal *refusal);

/**
 * Connects to `endpoint`, checks the other side's user, sends the HELLO and waits for the listener's.
 *
 * @return DONE; REFUSED for another user at the endpoint, a directory not the user's alone, or a listener that closed
 * instead of answering, as it does for a wrong secret, or answered another version; BROKEN when nothing listens or
 * the system fails; MALFORMED; OUT_OF_MEMORY.
 */
WEIVEL_STANDARD_API weivel_standard_wire_outcome weivel_standard_wire_connect(
    const char *endpoint, const uint8_t *secret, size_t secret_length, weivel_standard_wire_connection **connection,
    weivel_standard_refusal *refusal);

/**
 * Reads one whole frame into `frame`, replacing what it held, its length prefix included, ready for
 * weivel_standard_wire_frame_parse. The buffer grows only as the frame's bytes arrive, so a length prefix alone makes
 * it allocate nothing.
 *
 * @param limits NULL for every default; a frame longer than its frame limit is refused before its bytes are read.
 * @return DONE; END_OF_STREAM when the other side closed between frames, or the connection was interrupted;
 * MALFORMED for a NULL argument, a frame shorter than a header or past the limit, after which the connection is not
 * read again; BROKEN for a frame cut off or a system failure; OUT_OF_MEMORY.
 */
WEIVEL_STANDARD_API weivel_standard_wire_outcome weivel_standard_wire_read_frame(
    weivel_standard_wire_connection *connection, const weivel_standard_wire_limits *limits,
    weivel_standard_wire_buffer *frame);

/**
 * Writes one whole frame, as weivel_standard_wire_frame_end finished it.
 *
 * @return DONE; MALFORMED for a NULL argument or bytes whose length prefix does not count the rest of them;
 * END_OF_STREAM when the other side has closed or the connection was interrupted; BROKEN.
 */
WEIVEL_STANDARD_API weivel_standard_wire_outcome weivel_standard_wire_write_frame(
    weivel_standard_wire_connection *connection, const uint8_t *frame, size_t length);

/**
 * Ends the connection's traffic from any thread: a blocked read answers END_OF_STREAM, and every later read and
 * write too. On POSIX the other side sees the end of the stream at once; on Windows when the connection is closed. A
 * no-op for NULL.
 */
WEIVEL_STANDARD_API void weivel_standard_wire_interrupt(weivel_standard_wire_connection *connection);

/** Makes a blocked accept, and every later one, answer END_OF_STREAM, from any thread. A no-op for NULL. */
WEIVEL_STANDARD_API void weivel_standard_wire_listener_interrupt(weivel_standard_wire_listener *listener);

/** Closes and frees the connection, once no other call on it runs. A no-op for NULL. */
WEIVEL_STANDARD_API void weivel_standard_wire_connection_close(weivel_standard_wire_connection *connection);

/**
 * Stops listening and frees the listener, once no other call on it runs; on POSIX it removes the socket it made. A
 * no-op for NULL.
 */
WEIVEL_STANDARD_API void weivel_standard_wire_listener_close(weivel_standard_wire_listener *listener);

#endif
