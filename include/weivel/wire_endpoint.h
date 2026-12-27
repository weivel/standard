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
 *   one else (no group or other permission at all, since some systems ignore a socket's own mode); the directories
 *   above it are the provider's to choose. The socket is made with mode 0600 before it listens, and each side reads
 *   the other's user from the kernel and refuses another. The directory must be on a local file system. A listener
 *   holds an exclusive lock on `<endpoint>.lock`, a file of the user's alone with one name beside the socket, for its
 *   whole life, and a child it forks holds it too until the child exits or runs another program: a listen whose lock
 *   is held is refused at once, and one that takes it replaces a socket of this user's at the path, which a listener
 *   that died, or one from before the lock, left; anything else there is refused. The endpoint has one holder while
 *   nothing outside the listeners removes the lock file; if something does, a second listen takes the endpoint, and
 *   the first listener's close leaves the second's socket and lock file alone.
 * - Windows: the endpoint is a local pipe name, `\\.\pipe\<name>`. The listener makes the pipe as its first instance,
 *   owned by the user, makes its WEIVEL_STANDARD_WIRE_CONNECTION_LIMIT instances at once, then takes away the right
 *   to make more and the owner's right to change that, and counts the instances: a process of the same user that
 *   slipped one in while the listener was making its own is found by the count, and the listen refused, so a
 *   listener never stands beside an instance it did not make. It refuses remote clients, and the connecting side
 *   refuses a pipe another user owns.
 * - Both: a handshake proves the session's secret both ways without sending it. The connecting side sends a nonce;
 *   the listener answers its own nonce and an HMAC-SHA256 of both under the secret, which the connecting side checks
 *   before it sends anything else, then answers its own HMAC, which the listener checks. A process that does not hold
 *   the secret learns nothing it could use from either side, and neither can call nor stand in for the listener. The
 *   version and the contracts' fingerprint are part of what each HMAC covers.
 *
 * What is not kept out: a process of the same user that holds a connection to the listener could relay a connecting
 * side's handshake to it and then read the calls it relays, since frames are not encrypted; a process of the same
 * user can read either side's memory anyway. The secret is 32 to 256 bytes the provider takes from the operating
 * system's random source for each session, and an endpoint's name should be random per session too.
 *
 * Handshakes. weivel_standard_wire_accept hands out a connection as soon as the kernel vouches for its user, and
 * weivel_standard_wire_handshake then runs on it within a deadline; run each handshake on a thread of its own, since
 * one run inline on the accepting thread lets an idle peer hold up every client behind it for the deadline. A
 * listener holds at most WEIVEL_STANDARD_WIRE_PENDING_LIMIT connections whose handshake has not ended and
 * WEIVEL_STANDARD_WIRE_CONNECTION_LIMIT connections in all, and refuses the next. weivel_standard_wire_connect waits
 * at most the session's deadline for the listener to take the connection, then runs its side of the handshake within
 * a deadline of its own. A write has no deadline: a program that writes to a peer that stopped
 * reading waits, so it never answers a call on the thread that reads the connection.
 *
 * Threads and lifetime. One connection is safe for one thread reading and any number of threads writing at once: a
 * frame is written whole under the connection's own lock, so two frames never interleave. A connection and a
 * listener are counted: each thread that will call one holds a reference, taken with its retain call while another
 * reference is held, and gives it back with its close call; the last close frees it. So an interrupt from one thread
 * is safe however it races another thread's close. weivel_standard_wire_interrupt makes a blocked read return, and
 * weivel_standard_wire_listener_interrupt a blocked accept. Every other call blocks until it is done.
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
    /** Not in time or not now: a deadline passed, or the listener holds all the connections it takes. */
    WEIVEL_STANDARD_WIRE_REFUSED = 2,
    /** The connection broke, or the system failed the call; the refusal, when given, says how. */
    WEIVEL_STANDARD_WIRE_BROKEN = 3,
    /** A malformed call, or a frame that is not one: shorter than a header, or past the frame limit. */
    WEIVEL_STANDARD_WIRE_MALFORMED = 4,
    WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY = 5,
    /** Nobody listens at the endpoint, it is taken, or the system refused it. */
    WEIVEL_STANDARD_WIRE_NO_ENDPOINT = 6,
    /**
     * The other side is not to be trusted: another user, or an endpoint one can reach, a wrong secret, another wire
     * version or contract, or no handshake this wire knows.
     */
    WEIVEL_STANDARD_WIRE_NOT_TRUSTED = 7
} weivel_standard_wire_outcome;

/** The shortest secret a session takes: 32 bytes from the operating system's random source. */
#define WEIVEL_STANDARD_WIRE_SECRET_MINIMUM 32u
/** The longest secret a session takes. */
#define WEIVEL_STANDARD_WIRE_SECRET_LIMIT 256u
/** How long a handshake may take, in milliseconds, when the session names no deadline. */
#define WEIVEL_STANDARD_WIRE_HANDSHAKE_DEADLINE 5000u
/** The most connections a listener holds whose handshake has not ended. */
#define WEIVEL_STANDARD_WIRE_PENDING_LIMIT 8u
/**
 * The most connections a listener holds at once; on Windows, the pipe instances it makes. A Windows listener keeps at
 * least 32 instances for as long as it lives, by which a connect tells it from a closed one: the number may grow, never
 * fall.
 */
#define WEIVEL_STANDARD_WIRE_CONNECTION_LIMIT 32u
/**
 * How long, in milliseconds, a listener's close on Windows waits for the other side to read what was written before
 * it hands the pipe instance back, which discards whatever is still unread.
 */
#define WEIVEL_STANDARD_WIRE_DRAIN_DEADLINE 5000u

/**
 * What both sides of a connection share for a session. Every field is read during the call only. First shape ends at
 * `deadline_milliseconds`.
 */
typedef struct weivel_standard_wire_session {
    uint32_t size;
    /** The session's secret, WEIVEL_STANDARD_WIRE_SECRET_MINIMUM to WEIVEL_STANDARD_WIRE_SECRET_LIMIT bytes. */
    const uint8_t *secret;
    size_t secret_length;
    /**
     * WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES naming the contracts the connection carries, which both sides must hold
     * alike, or NULL for none, read as zeros. One contract's is weivel_standard_wire_fingerprint's; for several, the
     * provider combines theirs the same way on both sides.
     */
    const uint8_t *fingerprint;
    /** How long the handshake may take, in milliseconds; 0 means WEIVEL_STANDARD_WIRE_HANDSHAKE_DEADLINE. */
    uint32_t deadline_milliseconds;
} weivel_standard_wire_session;

/** An endpoint listening for connections, opaque, counted as the file doc says. */
typedef struct weivel_standard_wire_listener weivel_standard_wire_listener;

/** One connection between two processes, opaque, counted as the file doc says. */
typedef struct weivel_standard_wire_connection weivel_standard_wire_connection;

/**
 * Listens at `endpoint`, as the file doc says, holding one reference for the caller.
 *
 * @param endpoint NUL-terminated UTF-8: a socket path, or a local pipe name on Windows. Required.
 * @param listener set to the listener on DONE. Required.
 * @param refusal the caller's empty refusal, or NULL for none; filled on every outcome but DONE, saying why.
 * @return DONE; MALFORMED for a NULL argument, a refusal below its first shape or still holding one, or an endpoint
 * the platform cannot name (too long, not a local pipe name); NOT_TRUSTED for a directory that is not the user's alone,
 * a lock file that is not a file of the user's alone with one name, or another user's file or pipe at the endpoint, a
 * pipe that does not even let this user read whose it is included; NO_ENDPOINT
 * when a listener that is alive holds the endpoint, anything but a socket is there, or the system refused it, also when
 * the lock file kept being replaced while the listen took it, or a Windows pipe there has every instance taken, which
 * hides whose it is; OUT_OF_MEMORY.
 */
WEIVEL_STANDARD_API weivel_standard_wire_outcome weivel_standard_wire_listen(
    const char *endpoint, weivel_standard_wire_listener **listener, weivel_standard_refusal *refusal);

/**
 * Waits for one connection from the listener's user and hands it out, holding one reference for the caller, before
 * any handshake: the caller runs weivel_standard_wire_handshake on it, on any thread. One thread accepts at a time.
 *
 * @param connection set to the connection on DONE. Required.
 * @param refusal the caller's empty refusal, or NULL for none; filled on every outcome but DONE.
 * @return DONE; END_OF_STREAM only when the listener was interrupted; NOT_TRUSTED for a process of another user, or
 * REFUSED when the listener already holds WEIVEL_STANDARD_WIRE_PENDING_LIMIT connections awaiting their handshake or
 * WEIVEL_STANDARD_WIRE_CONNECTION_LIMIT in all, that connection closed, so the caller accepts again; MALFORMED;
 * BROKEN; OUT_OF_MEMORY.
 */
WEIVEL_STANDARD_API weivel_standard_wire_outcome weivel_standard_wire_accept(
    weivel_standard_wire_listener *listener, weivel_standard_wire_connection **connection,
    weivel_standard_refusal *refusal);

/**
 * Runs the listener's side of the handshake on a connection accept handed out, within the session's deadline. On any
 * outcome but DONE the connection's traffic is ended and the caller closes it.
 *
 * @param session Required, with a secret of the accepted length.
 * @return DONE; NOT_TRUSTED for a wrong secret, another wire version or contract, or bytes that are no handshake;
 * REFUSED for a peer that did not finish before the deadline; BROKEN for one that left; MALFORMED for a NULL
 * argument, a session below its first shape or with a secret of another length, a connection that connected rather than
 * accepted, or one already through its handshake; OUT_OF_MEMORY.
 */
WEIVEL_STANDARD_API weivel_standard_wire_outcome weivel_standard_wire_handshake(
    weivel_standard_wire_connection *connection, const weivel_standard_wire_session *session,
    weivel_standard_refusal *refusal);

/**
 * Connects to `endpoint`, checks the other side's user and runs the connecting side of the handshake within the
 * session's deadline, holding one reference for the caller. A listener that is alive and takes no connection within the
 * deadline is REFUSED, its queue full or its pipe busy, on every system. So is a Windows one that hangs up each time
 * before its user could be read, which is tried again until then.
 *
 * @return DONE; NO_ENDPOINT when nothing listens, though a connection a closed listener accepted may still be open, or
 * the system refused the endpoint; NOT_TRUSTED for another user at the endpoint, a pipe that does not even let this user
 * read whose it is, a directory not the user's alone, or a listener that could not prove the secret, speaks another
 * version or contract, or answered this side's proof with anything but its welcome; REFUSED for one that did not finish
 * before the deadline; BROKEN for one that left during the handshake, also in place of its welcome; MALFORMED;
 * OUT_OF_MEMORY.
 */
WEIVEL_STANDARD_API weivel_standard_wire_outcome weivel_standard_wire_connect(
    const char *endpoint, const weivel_standard_wire_session *session, weivel_standard_wire_connection **connection,
    weivel_standard_refusal *refusal);

/**
 * Reads one whole frame into `frame`, replacing what it held, its length prefix included, ready for
 * weivel_standard_wire_frame_parse. The buffer grows only as the frame's bytes arrive, so a length prefix alone makes
 * it allocate nothing.
 *
 * @param limits NULL for every default; a frame longer than its frame limit is refused before its bytes are read.
 * @return DONE; END_OF_STREAM when the other side closed between frames, or the connection was interrupted;
 * MALFORMED for a NULL argument, a connection whose handshake has not succeeded, or a frame shorter than a header or
 * past the limit, after which the connection is not read again; BROKEN for a frame cut off or a system failure;
 * OUT_OF_MEMORY.
 */
WEIVEL_STANDARD_API weivel_standard_wire_outcome weivel_standard_wire_read_frame(
    weivel_standard_wire_connection *connection, const weivel_standard_wire_limits *limits,
    weivel_standard_wire_buffer *frame);

/**
 * Writes one whole frame, as weivel_standard_wire_frame_end finished it.
 *
 * @return DONE; MALFORMED for a NULL argument, a connection whose handshake has not succeeded, or bytes whose length
 * prefix does not count the rest of them; END_OF_STREAM when the other side has closed or the connection was
 * interrupted; BROKEN for a system failure, which may have sent a part of the frame and interrupts the connection.
 */
WEIVEL_STANDARD_API weivel_standard_wire_outcome weivel_standard_wire_write_frame(
    weivel_standard_wire_connection *connection, const uint8_t *frame, size_t length);

/** Takes one more reference, for a thread that will call the connection; the caller must already hold one. */
WEIVEL_STANDARD_API void weivel_standard_wire_connection_retain(weivel_standard_wire_connection *connection);

/**
 * Ends the connection's traffic, from any thread holding a reference: a blocked read answers END_OF_STREAM, and every
 * later read and write too. The other side sees the end of the stream once it has read what was written: at once on
 * POSIX and for a connection a listener accepted on Windows, whose instance is disconnected then, though it goes back
 * to the listener only when the last reference is given back. A connection made by connecting on Windows has no half
 * close, so its other side sees the end when the last reference is given back. A no-op for NULL.
 */
WEIVEL_STANDARD_API void weivel_standard_wire_interrupt(weivel_standard_wire_connection *connection);

/**
 * Gives back one reference; the last one ends the traffic, closes the connection and frees it. A no-op for NULL.
 *
 * @implNote On Windows a connection the listener accepted hands its pipe instance back for the next client, which
 * would discard whatever the other side has not read yet, so the instance is handed back on the system's thread pool
 * once the other side has read it or left, or WEIVEL_STANDARD_WIRE_DRAIN_DEADLINE has passed; the close itself
 * returns at once.
 */
WEIVEL_STANDARD_API void weivel_standard_wire_connection_close(weivel_standard_wire_connection *connection);

/** Takes one more reference, for a thread that will call the listener; the caller must already hold one. */
WEIVEL_STANDARD_API void weivel_standard_wire_listener_retain(weivel_standard_wire_listener *listener);

/**
 * Makes a blocked accept, and every later one, answer END_OF_STREAM, from any thread holding a reference. A no-op for
 * NULL.
 */
WEIVEL_STANDARD_API void weivel_standard_wire_listener_interrupt(weivel_standard_wire_listener *listener);

/**
 * Gives back one reference; the last one stops listening, removes the socket on POSIX, and frees the listener, while
 * connections it accepted live on until their own last close. A no-op for NULL.
 */
WEIVEL_STANDARD_API void weivel_standard_wire_listener_close(weivel_standard_wire_listener *listener);

#endif
