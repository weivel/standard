#include "weivel/wire_pump.h"

#include "allocation.h"
#include "lock.h"
#include "sized.h"
#include "thread.h"
#include "wire_endpoint_internal.h"
#include "wire_engine_internal.h"
#include "wire_pump_internal.h"
#include "wire_stream.h"

#include <string.h>

/**
 * @file
 * The pump: a connection's reading and writing threads and a listener's accepting thread. A frame is written by the
 * thread that made it while the transport takes it without waiting, and by the connection's writer thread once it
 * would wait. A non-blocking call into a C definition the engine serves is made by the thread that read it, once its
 * feed returned (FED), so a round trip costs the transport's wakes and the engine's own work; when such a call is about
 * to wait for something only its connection's reading brings, its thread lets go of that reading first (`waits`), and
 * another of the connection's reading threads takes it up.
 */

#define OPTIONS_FIRST_SHAPE (offsetof(weivel_standard_wire_pump_options, submit_context) + sizeof(void *))
#define READ_CHUNK ((size_t)64 * 1024)
#define ACCEPT_RETRY_MILLISECONDS 50u
#define FED_RUNS 64u
#define OLDEST_PUMP_VERSION 11u

struct pump_reading;

typedef struct pump_connection {
    struct pump_connection *next;
    struct weivel_standard_wire_pump *pump;
    uint64_t id;
    /** The export an accepted connection serves; 0 for an import. */
    uint64_t export_id;
    /**
     * Guarded by the pump's lock, as `writer` while the threads start: NULL once the reader closed it, after which
     * nothing uses it. Only the reader closes it while the reader runs, so a thread holding the pump's lock may use it
     * without a reference of its own.
     */
    weivel_standard_wire_connection *transport;
    struct pump_reader *readers;
    weivel_standard_thread *writer;
    /** Set by the reader once it joined the writer, before it lets go of the transport. */
    int writer_joined;
    /** Guards the flags below, and `transport` beside the pump's lock. */
    weivel_standard_lock *lock;
    int write_wanted;
    int closing;
    /** Set once the transport was interrupted, so a reading the engine holds paused ends rather than wait on. */
    int interrupted;
    /** Set once a write found the other side gone: what it sent before is still read, and nothing is written. */
    int peer_gone;
    /**
     * The connection's reading: held by one of its reading threads at a time, the others idle, never by a host's
     * thread; ended once a holder's read failed and it ended the connection.
     */
    int reading_held;
    int reading_ended;
    uint32_t idle_readers;
    /** RESUMEs the engine signalled, and set when a feed answered PAUSE until a holder saw it end. */
    uint64_t resumes;
    int pause_seen;
    /** The holder's reading while it makes FED runs, so an end hands the reading on rather than wait for them. */
    struct pump_reading *running;
    /** What the holder of the reading reads into. */
    uint8_t *chunk;
} pump_connection;

typedef struct pump_listener {
    struct pump_listener *next;
    struct weivel_standard_wire_pump *pump;
    uint64_t export_id;
    weivel_standard_wire_listener *transport;
    weivel_standard_thread *accepting;
    uint8_t secret[WEIVEL_STANDARD_WIRE_SECRET_LIMIT];
    size_t secret_length;
} pump_listener;

/**
 * The reading a thread holds: its connection, the FED runs its last feed handed it, made once that feed returned, and
 * whether a run handed the reading on.
 */
typedef struct pump_reading {
    pump_connection *connection;
    uint64_t fed[FED_RUNS];
    size_t fed_count;
    /** The next FED run to make. */
    size_t next;
    /** Set under the connection's lock, and read by the holder once its runs returned. */
    int handed_on;
} pump_reading;

static WEIVEL_STANDARD_THREAD_LOCAL pump_reading *thread_reading;

void (*pump_pause_at)(weivel_standard_wire_pump *pump, int point);

struct weivel_standard_wire_pump {
    const weivel_standard_wire_engine_functions *api;
    weivel_standard_wire_engine *engine;
    weivel_standard_wire_engine_submit submit;
    void *submit_context;
    /** Guards the connections, the listeners, `stopping` and `connects_stopped`. */
    weivel_standard_lock *lock;
    pump_connection *connections;
    /** Connections stop stopped, their records freed only at destroy, once nothing of the host's runs. */
    pump_connection *stopped;
    pump_listener *listeners;
    int stopping;
    int connects_stopped;
};

/* Runs. */

/** Keeps a FED run for the thread reading its connection, which makes it once its feed returned; 0 when it cannot. */
static int keep_fed(weivel_standard_wire_pump *pump, uint64_t run) {
    pump_reading *reading = thread_reading;
    if (reading == NULL || reading->connection->pump != pump || reading->fed_count == FED_RUNS) {
        return 0;
    }
    reading->fed[reading->fed_count++] = run;
    return 1;
}

static int submit(void *context, uint64_t run, uint32_t flags) {
    weivel_standard_wire_pump *pump = context;
    if ((flags & WEIVEL_STANDARD_WIRE_ENGINE_SUBMIT_FED) != 0 && keep_fed(pump, run)) {
        return 1;
    }
    return pump->submit(pump->submit_context, run, flags & ~(uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_SUBMIT_FED);
}

/* Connections. */

/** The engine's `try_write`: what the transport takes now, written by the thread that made the frame. */
static size_t write_now(void *context, const uint8_t *bytes, size_t length) {
    pump_connection *connection = context;
    weivel_standard_wire_connection *transport;
    size_t written = 0;
    weivel_standard_lock_acquire(connection->lock);
    transport = connection->transport;
    weivel_standard_wire_connection_retain(transport);
    weivel_standard_lock_release(connection->lock);
    if (transport != NULL) {
        written = weivel_standard_wire_try_send(transport, bytes, length);
        weivel_standard_wire_connection_close(transport);
    }
    return written;
}

static void signal_connection(pump_connection *connection, int *flag, int value) {
    weivel_standard_lock_acquire(connection->lock);
    *flag = value;
    weivel_standard_lock_wake_waiters(connection->lock);
    weivel_standard_lock_release(connection->lock);
}

/** The engine's `signal`: wakes the writer for an OUTGOING, and a paused reading for a RESUME. */
static void signal_from_engine(void *context, uint32_t kind) {
    pump_connection *connection = context;
    if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_OUTGOING) {
        signal_connection(connection, &connection->write_wanted, 1);
    } else if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RESUME) {
        weivel_standard_lock_acquire(connection->lock);
        connection->resumes++;
        weivel_standard_lock_wake_waiters(connection->lock);
        weivel_standard_lock_release(connection->lock);
    }
}

/** One of a connection's reading threads, all joined when the connection closes. */
typedef struct pump_reader {
    struct pump_reader *next;
    pump_connection *connection;
    weivel_standard_thread *thread;
    /** Set under the connection's lock as the thread returns, so the next thread added joins it. */
    int finished;
} pump_reader;

static void read_connection(void *argument);

/** Joins the reading threads that returned once idle; the caller holds the connection's lock. */
static void join_finished_locked(pump_connection *connection) {
    pump_reader **link = &connection->readers;
    while (*link != NULL) {
        pump_reader *reader = *link;
        if (reader->finished) {
            *link = reader->next;
            weivel_standard_thread_join(reader->thread);
            weivel_standard_memory_release(reader);
        } else {
            link = &reader->next;
        }
    }
}

/** Starts one more reading thread for the connection, unless it is closing; the caller holds its lock. */
static int add_reader_locked(pump_connection *connection) {
    pump_reader *reader;
    if (connection->closing) {
        return 0;
    }
    join_finished_locked(connection);
    reader = weivel_standard_memory_allocate_zeroed(1, sizeof *reader);
    if (reader == NULL) {
        return 0;
    }
    reader->connection = connection;
    reader->thread = weivel_standard_thread_start(read_connection, reader, WEIVEL_STANDARD_WIRE_PUMP_STACK_BYTES);
    if (reader->thread == NULL) {
        weivel_standard_memory_release(reader);
        return 0;
    }
    reader->next = connection->readers;
    connection->readers = reader;
    return 1;
}

/**
 * Lets go of the reading of a holder making FED runs, unless it already did, so an idle reading thread of the
 * connection, or a new one, takes it up; the caller holds the connection's lock, so the holder cannot read meanwhile.
 * Answers 0 when there is no thread to take it, the reading then still the holder's.
 */
static int hand_on_locked(pump_connection *connection) {
    pump_reading *reading = connection->running;
    if (reading == NULL || reading->handed_on) {
        return 1;
    }
    if (connection->idle_readers == 0 && !add_reader_locked(connection)) {
        return 0;
    }
    reading->handed_on = 1;
    connection->running = NULL;
    connection->reading_held = 0;
    weivel_standard_lock_wake_waiters(connection->lock);
    return 1;
}

static void set_running(pump_connection *connection, pump_reading *reading, pump_reading *was) {
    weivel_standard_lock_acquire(connection->lock);
    if (connection->running == was) {
        connection->running = reading;
    }
    weivel_standard_lock_release(connection->lock);
}

/** Makes the FED runs the last feed handed this thread, in the order it read them. */
static void run_fed(pump_reading *reading) {
    weivel_standard_wire_pump *pump = reading->connection->pump;
    if (reading->fed_count == 0) {
        return;
    }
    set_running(reading->connection, reading, NULL);
    for (reading->next = 0; reading->next < reading->fed_count;) {
        pump->api->run(pump->engine, reading->fed[reading->next++], NULL, NULL);
    }
    reading->fed_count = 0;
    set_running(reading->connection, NULL, reading);
}

/**
 * Hands the FED runs still to make to the host's `submit` once the reading was handed on, so none waits behind the run
 * that is about to wait; one the host cannot take now is still made here.
 */
static void submit_the_rest(pump_reading *reading) {
    weivel_standard_wire_pump *pump = reading->connection->pump;
    size_t kept = reading->next;
    size_t at;
    for (at = reading->next; at < reading->fed_count; at++) {
        if (!pump->submit(pump->submit_context, reading->fed[at], 0)) {
            reading->fed[kept++] = reading->fed[at];
        }
    }
    reading->fed_count = kept;
}

/**
 * The engine's `waits`: a thread making a FED run lets go of its connection's reading before it waits, so what it waits
 * for is still read by another of the connection's reading threads; answers 0 only when no such thread could be had
 * (no memory or thread, or the connection closing), and 1 on any other thread.
 */
static int hand_reading_on(void *context) {
    weivel_standard_wire_pump *pump = context;
    pump_reading *reading = thread_reading;
    pump_connection *connection;
    int handed;
    if (reading == NULL || reading->connection->pump != pump) {
        return 1;
    }
    connection = reading->connection;
    weivel_standard_lock_acquire(connection->lock);
    handed = connection->running != reading || hand_on_locked(connection);
    weivel_standard_lock_release(connection->lock);
    if (handed && reading->handed_on) {
        submit_the_rest(reading);
    }
    return handed;
}

/**
 * Interrupts the connection's transport, letting go of its reading when its holder is making FED runs and waking it
 * when it waits out a pause, so the reading ends the connection at once, closing the transport the other side hears,
 * without waiting for those runs or a resume.
 */
static void interrupt_reading(pump_connection *connection, weivel_standard_wire_connection *transport) {
    weivel_standard_wire_interrupt(transport);
    weivel_standard_lock_acquire(connection->lock);
    connection->interrupted = 1;
    hand_on_locked(connection);
    weivel_standard_lock_wake_waiters(connection->lock);
    weivel_standard_lock_release(connection->lock);
}

/**
 * Keeps the reading to what the other side sent before it stopped receiving, letting go of it when its holder is making
 * FED runs; answers 0 when nothing of that is left, the reading then perhaps asleep in a receive.
 *
 * @implNote An interrupt while something is left would lose answers that arrived: macOS drops what a socket has not
 * read at its shutdown.
 */
static int read_out(pump_connection *connection) {
    weivel_standard_lock_acquire(connection->lock);
    connection->peer_gone = 1;
    hand_on_locked(connection);
    weivel_standard_lock_release(connection->lock);
    return weivel_standard_wire_has_arrived(connection->transport);
}

/** 0 once the other side is gone and all it sent was read, when a receive could wait for ever. */
static int may_bring_more(pump_connection *connection) {
    int gone;
    weivel_standard_lock_acquire(connection->lock);
    gone = connection->peer_gone;
    weivel_standard_lock_release(connection->lock);
    return !gone || weivel_standard_wire_has_arrived(connection->transport);
}

static int stops_reading_locked(const pump_connection *connection) {
    return connection->closing || connection->interrupted;
}

/**
 * Waits while the engine holds the connection's reading paused, asking the engine, the one record of a pause, after
 * every RESUME it signalled; answers 0 once the connection is closing or its transport was interrupted.
 */
static int await_resume(pump_connection *connection) {
    weivel_standard_wire_pump *pump = connection->pump;
    int open;
    weivel_standard_lock_acquire(connection->lock);
    for (;;) {
        uint64_t resumes = connection->resumes;
        int paused;
        if (stops_reading_locked(connection)) {
            break;
        }
        weivel_standard_lock_release(connection->lock);
        paused = engine_reading_paused(pump->engine, connection->id);
        weivel_standard_lock_acquire(connection->lock);
        if (!paused) {
            connection->pause_seen = 0;
            break;
        }
        if (connection->resumes == resumes && !stops_reading_locked(connection)) {
            weivel_standard_lock_wait(connection->lock);
        }
    }
    open = !stops_reading_locked(connection);
    weivel_standard_lock_release(connection->lock);
    return open;
}

/** Waits out a pause a feed answered, whichever thread fed it; answers 0 once the reading is to end. */
static int await_resume_if_paused(pump_connection *connection) {
    int seen;
    weivel_standard_lock_acquire(connection->lock);
    seen = connection->pause_seen;
    weivel_standard_lock_release(connection->lock);
    return !seen || await_resume(connection);
}

static void note_pause(pump_connection *connection) {
    weivel_standard_lock_acquire(connection->lock);
    connection->pause_seen = 1;
    weivel_standard_lock_release(connection->lock);
}

/**
 * Feeds bytes the transport read and makes the FED runs the feed handed this thread; answers 0 once the connection
 * ended or a run let go of the reading, after which the thread holding it waits out a pause.
 */
static int feed(pump_connection *connection, const uint8_t *bytes, size_t length) {
    weivel_standard_wire_pump *pump = connection->pump;
    weivel_standard_wire_engine_outcome outcome =
        pump->api->feed(pump->engine, connection->id, bytes, length, NULL, NULL, NULL);
    if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_PAUSE) {
        note_pause(connection);
    }
    run_fed(thread_reading);
    return (outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE || outcome == WEIVEL_STANDARD_WIRE_ENGINE_PAUSE) &&
           !thread_reading->handed_on;
}

/**
 * Reads what has arrived, any pieces of any number of frames, and feeds it, so frames that arrived together cost one
 * read; the engine refuses a frame's length before a byte of the frame is allocated.
 */
static int read_some(pump_connection *connection) {
    size_t received = 0;
    return weivel_standard_wire_receive_some(connection->transport, connection->chunk, READ_CHUNK, &received) ==
               WEIVEL_STANDARD_WIRE_DONE &&
           feed(connection, connection->chunk, received);
}

/**
 * Stops the writer and closes the transport as soon as reading ends, so the other side hears the end at once while
 * the engine still waits out the calls in flight before ENDED.
 *
 * @implNote The writer is joined before the transport is closed and the field is cleared under the pump's lock before
 * it is, so neither the writer nor a thread holding that lock can reach a closed handle; on Windows a connecting
 * side's pipe has no half close, so this close is the only way its other side hears the end.
 */
static void close_when_read(pump_connection *connection) {
    weivel_standard_wire_pump *pump = connection->pump;
    weivel_standard_wire_connection *transport;
    weivel_standard_thread *writer;
    weivel_standard_lock_acquire(pump->lock);
    transport = connection->transport;
    writer = connection->writer;
    weivel_standard_lock_release(pump->lock);
    weivel_standard_wire_interrupt(transport);
    signal_connection(connection, &connection->closing, 1);
    weivel_standard_thread_join(writer);
    weivel_standard_lock_acquire(pump->lock);
    weivel_standard_lock_acquire(connection->lock);
    connection->writer_joined = 1;
    connection->transport = NULL;
    weivel_standard_lock_release(connection->lock);
    weivel_standard_lock_release(pump->lock);
    weivel_standard_wire_connection_close(transport);
}

/** Ends the connection once its holder's read failed, and lets every reading thread know reading ended. */
static void end_reading(pump_connection *connection) {
    weivel_standard_wire_pump *pump = connection->pump;
    close_when_read(connection);
    pump->api->end(pump->engine, connection->id, WEIVEL_STANDARD_WIRE_ENGINE_WHY_CLOSED, NULL);
    weivel_standard_lock_acquire(connection->lock);
    connection->reading_ended = 1;
    connection->reading_held = 0;
    weivel_standard_lock_wake_waiters(connection->lock);
    weivel_standard_lock_release(connection->lock);
}

/**
 * Reads and feeds while this thread holds the connection's reading, until a FED run let go of it or a read failed,
 * when this thread ends the connection.
 */
static void read_while_held(pump_connection *connection) {
    pump_reading reading;
    memset(&reading, 0, sizeof reading);
    reading.connection = connection;
    thread_reading = &reading;
    for (;;) {
        int read = await_resume_if_paused(connection) && may_bring_more(connection) && read_some(connection);
        if (reading.handed_on) {
            break;
        }
        if (!read) {
            end_reading(connection);
            break;
        }
    }
    thread_reading = NULL;
}

/**
 * Waits, idle, until no thread holds the connection's reading and takes it; answers 0 once reading ended, or when
 * another reading thread is already idle, so a connection keeps one idle reading thread at most.
 */
static int take_reading(pump_connection *connection) {
    int taken = 0;
    weivel_standard_lock_acquire(connection->lock);
    for (;;) {
        if (connection->reading_ended) {
            break;
        }
        if (!connection->reading_held) {
            connection->reading_held = 1;
            taken = 1;
            break;
        }
        if (connection->idle_readers > 0) {
            break;
        }
        connection->idle_readers++;
        weivel_standard_lock_wait(connection->lock);
        connection->idle_readers--;
    }
    weivel_standard_lock_release(connection->lock);
    return taken;
}

static void finish_reader(pump_reader *reader) {
    weivel_standard_lock_acquire(reader->connection->lock);
    reader->finished = 1;
    weivel_standard_lock_release(reader->connection->lock);
}

/**
 * A reading thread of the connection: the first is started with it, and one more each time a FED run lets go of the
 * reading while no other is idle; one finding another idle returns, joined by the next thread added or when the
 * connection closes, so none outlives its record.
 */
static void read_connection(void *argument) {
    pump_reader *reader = argument;
    pump_connection *connection = reader->connection;
    if (connection->chunk == NULL) {
        end_reading(connection);
    }
    while (connection->chunk != NULL && take_reading(connection)) {
        read_while_held(connection);
    }
    finish_reader(reader);
}

/** Waits for an OUTGOING; answers 0 once the connection is closing. */
static int await_write(pump_connection *connection) {
    int open;
    weivel_standard_lock_acquire(connection->lock);
    while (!connection->write_wanted && !connection->closing) {
        weivel_standard_lock_wait(connection->lock);
    }
    connection->write_wanted = 0;
    open = !connection->closing;
    weivel_standard_lock_release(connection->lock);
    return open;
}

/**
 * Writes what the engine holds for the transport, or lets it go once the other side is gone, so a pause those frames
 * made still ends; answers 0 once the transport is to be interrupted.
 */
static int write_what_waits(pump_connection *connection, uint8_t *chunk) {
    weivel_standard_wire_pump *pump = connection->pump;
    weivel_standard_wire_engine_outcome taken;
    size_t length = 0;
    while ((taken = pump->api->take(pump->engine, connection->id, connection->peer_gone ? NULL : chunk, READ_CHUNK,
                                    &length, NULL)) == WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        weivel_standard_wire_outcome sent = weivel_standard_wire_send(connection->transport, chunk, length);
        if (sent != WEIVEL_STANDARD_WIRE_DONE &&
            (sent != WEIVEL_STANDARD_WIRE_END_OF_STREAM || !read_out(connection))) {
            return 0;
        }
    }
    return taken != WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
}

static void write_connection(void *argument) {
    pump_connection *connection = argument;
    weivel_standard_wire_pump *pump = connection->pump;
    uint8_t *chunk = weivel_standard_memory_allocate(READ_CHUNK);
    while (chunk != NULL && await_write(connection)) {
        if (!write_what_waits(connection, chunk)) {
            interrupt_reading(connection, connection->transport);
            break;
        }
        pump->api->writable(pump->engine, connection->id);
    }
    weivel_standard_memory_release(chunk);
}

static void free_connection_record(pump_connection *connection) {
    weivel_standard_lock_destroy(connection->lock);
    weivel_standard_memory_release(connection->chunk);
    weivel_standard_memory_release(connection);
}

static void fill_opening(weivel_standard_wire_engine_opening *opening, pump_connection *connection, uint32_t role,
                         const uint8_t *secret, size_t secret_length, const uint8_t *nonce) {
    memset(opening, 0, sizeof *opening);
    opening->size = (uint32_t)sizeof *opening;
    opening->role = role;
    opening->export_id = connection->export_id;
    opening->secret = secret;
    opening->secret_length = secret_length;
    opening->nonce = nonce;
    opening->now = (int64_t)weivel_standard_wire_stream_now();
    opening->try_write = write_now;
    opening->try_write_context = connection;
    opening->signal = signal_from_engine;
}

/** Lists the connection and starts its first reading thread and its writer; 0 when either could not start. */
static int start_connection_locked(weivel_standard_wire_pump *pump, pump_connection *connection) {
    int started;
    connection->next = pump->connections;
    pump->connections = connection;
    weivel_standard_lock_acquire(connection->lock);
    started = add_reader_locked(connection);
    weivel_standard_lock_release(connection->lock);
    connection->writer = weivel_standard_thread_start(write_connection, connection, 0);
    return started && connection->writer != NULL;
}

/**
 * Opens and starts a connection over `transport`, which it owns from here on.
 *
 * @implNote Once the pump's lock is let go the connection's reading may end it and the host's `ended` free its record,
 * so only the id copied under the lock is used after.
 */
static weivel_standard_wire_engine_outcome open_connection(weivel_standard_wire_pump *pump,
                                                           weivel_standard_wire_connection *transport, uint32_t role,
                                                           uint64_t export_id, const uint8_t *secret,
                                                           size_t secret_length, uint64_t *id) {
    weivel_standard_wire_engine_opening opening;
    uint8_t nonce[WEIVEL_STANDARD_WIRE_ENGINE_NONCE_BYTES];
    pump_connection *connection = weivel_standard_memory_allocate_zeroed(1, sizeof *connection);
    weivel_standard_wire_engine_outcome outcome;
    uint64_t opened = 0;
    int started = 0;
    if (connection == NULL || (connection->lock = weivel_standard_lock_create()) == NULL ||
        (connection->chunk = weivel_standard_memory_allocate(READ_CHUNK)) == NULL) {
        if (connection != NULL) {
            free_connection_record(connection);
        }
        weivel_standard_wire_connection_close(transport);
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    if (!weivel_standard_wire_stream_random(nonce, sizeof nonce)) {
        free_connection_record(connection);
        weivel_standard_wire_connection_close(transport);
        return WEIVEL_STANDARD_WIRE_ENGINE_NO_ENDPOINT;
    }
    connection->pump = pump;
    connection->transport = transport;
    connection->export_id = export_id;
    fill_opening(&opening, connection, role, secret, secret_length, nonce);
    weivel_standard_lock_acquire(pump->lock);
    outcome = pump->stopping || (role == (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_ROLE_CONNECTED && pump->connects_stopped)
                  ? WEIVEL_STANDARD_WIRE_ENGINE_ENDED
                  : pump->api->open(pump->engine, &opening, &connection->id);
    if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        opened = connection->id;
        started = start_connection_locked(pump, connection);
    }
    weivel_standard_lock_release(pump->lock);
    if (outcome != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        free_connection_record(connection);
        weivel_standard_wire_connection_close(transport);
        return outcome;
    }
    if (pump_pause_at != NULL) {
        pump_pause_at(pump, PUMP_PAUSE_OPENED);
    }
    if (id != NULL) {
        *id = opened;
    }
    if (!started) {
        pump->api->end(pump->engine, opened, WEIVEL_STANDARD_WIRE_ENGINE_WHY_MEMORY, NULL);
    }
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/** Takes the connection off the pump's list; NULL when it is not on it. */
static pump_connection *unlist_connection(weivel_standard_wire_pump *pump, uint64_t id) {
    pump_connection **link;
    pump_connection *found = NULL;
    weivel_standard_lock_acquire(pump->lock);
    for (link = &pump->connections; *link != NULL; link = &(*link)->next) {
        if ((*link)->id == id) {
            found = *link;
            *link = found->next;
            break;
        }
    }
    weivel_standard_lock_release(pump->lock);
    return found;
}

/** Interrupts the transport unless the reader already closed it. */
static void interrupt_transport(pump_connection *connection) {
    weivel_standard_lock_acquire(connection->pump->lock);
    interrupt_reading(connection, connection->transport);
    weivel_standard_lock_release(connection->pump->lock);
}

/** Joins every reading thread of the connection; none is added once it is closing. */
static void join_readers(pump_connection *connection) {
    for (;;) {
        pump_reader *reader;
        weivel_standard_lock_acquire(connection->lock);
        reader = connection->readers;
        if (reader != NULL) {
            connection->readers = reader->next;
        }
        weivel_standard_lock_release(connection->lock);
        if (reader == NULL) {
            return;
        }
        weivel_standard_thread_join(reader->thread);
        weivel_standard_memory_release(reader);
    }
}

/**
 * Joins an unlisted connection's threads, which a closing flag and an interrupted read end promptly, and closes the
 * transport where no reader did, which gives its place in the listener's census back. Never called holding the
 * pump's lock, which the reader takes on its way out.
 */
static void stop_connection_threads(pump_connection *connection) {
    weivel_standard_wire_connection *transport;
    interrupt_transport(connection);
    signal_connection(connection, &connection->closing, 1);
    join_readers(connection);
    if (!connection->writer_joined) {
        weivel_standard_thread_join(connection->writer);
    }
    weivel_standard_lock_acquire(connection->pump->lock);
    weivel_standard_lock_acquire(connection->lock);
    transport = connection->transport;
    connection->transport = NULL;
    connection->writer_joined = 1;
    weivel_standard_lock_release(connection->lock);
    weivel_standard_lock_release(connection->pump->lock);
    weivel_standard_wire_connection_close(transport);
}

static void close_connection(pump_connection *connection) {
    stop_connection_threads(connection);
    free_connection_record(connection);
}

/* Listening and connecting. */

static void accept_connections(void *argument) {
    pump_listener *listener = argument;
    for (;;) {
        weivel_standard_wire_connection *transport = NULL;
        weivel_standard_wire_outcome outcome = weivel_standard_wire_accept(listener->transport, &transport, NULL);
        if (outcome == WEIVEL_STANDARD_WIRE_END_OF_STREAM) {
            return;
        }
        if (outcome == WEIVEL_STANDARD_WIRE_DONE) {
            open_connection(listener->pump, transport, WEIVEL_STANDARD_WIRE_ENGINE_ROLE_ACCEPTED, listener->export_id,
                            listener->secret, listener->secret_length, NULL);
        } else if (outcome != WEIVEL_STANDARD_WIRE_REFUSED && outcome != WEIVEL_STANDARD_WIRE_NOT_TRUSTED) {
            weivel_standard_thread_sleep(ACCEPT_RETRY_MILLISECONDS);
        }
    }
}

static int secret_is_usable(const uint8_t *secret, size_t length) {
    return secret != NULL && length >= WEIVEL_STANDARD_WIRE_SECRET_MINIMUM && length <= WEIVEL_STANDARD_WIRE_SECRET_LIMIT;
}

static weivel_standard_wire_engine_outcome engine_outcome_of(weivel_standard_wire_outcome outcome) {
    switch (outcome) {
    case WEIVEL_STANDARD_WIRE_OUT_OF_MEMORY:
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    case WEIVEL_STANDARD_WIRE_REFUSED:
        return WEIVEL_STANDARD_WIRE_ENGINE_REFUSED;
    case WEIVEL_STANDARD_WIRE_NOT_TRUSTED:
        return WEIVEL_STANDARD_WIRE_ENGINE_NOT_TRUSTED;
    default:
        return WEIVEL_STANDARD_WIRE_ENGINE_NO_ENDPOINT;
    }
}

/** Starts the listener's accepting thread and lists it under the pump's lock, so a stop begun meanwhile sees it. */
static weivel_standard_wire_engine_outcome start_listener_locked(weivel_standard_wire_pump *pump,
                                                                 pump_listener *listener) {
    listener->accepting = weivel_standard_thread_start(accept_connections, listener, 0);
    if (listener->accepting == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    listener->next = pump->listeners;
    pump->listeners = listener;
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

static weivel_standard_wire_engine_outcome pump_listen(weivel_standard_wire_pump *pump, uint64_t export_id,
                                                       const char *endpoint, const uint8_t *secret,
                                                       size_t secret_length, weivel_standard_refusal *refusal) {
    pump_listener *listener;
    weivel_standard_wire_outcome listened;
    weivel_standard_wire_engine_outcome outcome;
    if (pump == NULL || endpoint == NULL || export_id == 0 || !secret_is_usable(secret, secret_length)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    listener = weivel_standard_memory_allocate_zeroed(1, sizeof *listener);
    if (listener == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    listened = weivel_standard_wire_listen(endpoint, &listener->transport, refusal);
    if (listened != WEIVEL_STANDARD_WIRE_DONE) {
        weivel_standard_memory_release(listener);
        return engine_outcome_of(listened);
    }
    listener->pump = pump;
    listener->export_id = export_id;
    memcpy(listener->secret, secret, secret_length);
    listener->secret_length = secret_length;
    weivel_standard_lock_acquire(pump->lock);
    outcome = pump->stopping ? WEIVEL_STANDARD_WIRE_ENGINE_ENDED : start_listener_locked(pump, listener);
    weivel_standard_lock_release(pump->lock);
    if (outcome != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        weivel_standard_wire_listener_close(listener->transport);
        weivel_standard_memory_release(listener);
    }
    return outcome;
}

static int stops_connecting(void *context) {
    weivel_standard_wire_pump *pump = context;
    int stops;
    weivel_standard_lock_acquire(pump->lock);
    stops = pump->stopping || pump->connects_stopped;
    weivel_standard_lock_release(pump->lock);
    return stops;
}

static weivel_standard_wire_engine_outcome pump_connect(weivel_standard_wire_pump *pump, const char *endpoint,
                                                        const uint8_t *secret, size_t secret_length,
                                                        uint64_t *connection, weivel_standard_refusal *refusal) {
    weivel_standard_wire_connection *transport = NULL;
    wire_stream_stop stop = {stops_connecting, pump};
    weivel_standard_wire_outcome outcome;
    if (pump == NULL || endpoint == NULL || connection == NULL || !secret_is_usable(secret, secret_length)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    outcome = weivel_standard_wire_connect_unproven(endpoint, 0, &stop, &transport, refusal);
    if (outcome != WEIVEL_STANDARD_WIRE_DONE && stops_connecting(pump)) {
        weivel_standard_refusal_release(refusal);
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    if (outcome != WEIVEL_STANDARD_WIRE_DONE) {
        return engine_outcome_of(outcome);
    }
    return open_connection(pump, transport, WEIVEL_STANDARD_WIRE_ENGINE_ROLE_CONNECTED, 0, secret, secret_length,
                           connection);
}

/** Ends the connection in the engine before interrupting it, so the reading the interrupt ends never ends it first. */
static weivel_standard_wire_engine_outcome pump_end(weivel_standard_wire_pump *pump, uint64_t id) {
    pump_connection *connection;
    weivel_standard_wire_engine_outcome outcome;
    if (pump == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    outcome = pump->api->end(pump->engine, id, WEIVEL_STANDARD_WIRE_ENGINE_WHY_HOST, NULL);
    weivel_standard_lock_acquire(pump->lock);
    for (connection = pump->connections; connection != NULL && connection->id != id; connection = connection->next) {
    }
    if (connection != NULL) {
        interrupt_reading(connection, connection->transport);
    }
    weivel_standard_lock_release(pump->lock);
    return outcome;
}

static weivel_standard_wire_engine_outcome pump_accepted(weivel_standard_wire_pump *pump, uint64_t export_id,
                                                         uint64_t *connections, size_t capacity, size_t *count) {
    pump_connection *connection;
    size_t found = 0;
    if (pump == NULL || count == NULL || (connections == NULL && capacity > 0)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    weivel_standard_lock_acquire(pump->lock);
    for (connection = pump->connections; connection != NULL; connection = connection->next) {
        if (export_id != 0 && connection->export_id == export_id) {
            if (found < capacity) {
                connections[found] = connection->id;
            }
            found++;
        }
    }
    weivel_standard_lock_release(pump->lock);
    *count = found;
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/** Under the pump's lock, so a stop closing the connection meanwhile waits. */
static weivel_standard_wire_engine_outcome pump_connected(weivel_standard_wire_pump *pump, uint64_t id,
                                                          uint64_t *export_id) {
    pump_connection *connection;
    if (pump == NULL || export_id == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    *export_id = 0;
    weivel_standard_lock_acquire(pump->lock);
    for (connection = pump->connections; connection != NULL && connection->id != id; connection = connection->next) {
    }
    if (connection != NULL) {
        weivel_standard_wire_proven(connection->transport);
        *export_id = connection->export_id;
    }
    weivel_standard_lock_release(pump->lock);
    return connection == NULL ? WEIVEL_STANDARD_WIRE_ENGINE_NONE : WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

static weivel_standard_wire_engine_outcome pump_ended(weivel_standard_wire_pump *pump, uint64_t id) {
    pump_connection *connection;
    if (pump == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    connection = unlist_connection(pump, id);
    if (connection == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_NONE;
    }
    close_connection(connection);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/* Making and stopping. */

static weivel_standard_wire_engine_outcome make_engine(weivel_standard_wire_pump *pump,
                                                       const weivel_standard_wire_pump_options *read) {
    weivel_standard_wire_engine_options options;
    uint64_t seed = 0;
    if (!weivel_standard_wire_stream_random(&seed, sizeof seed)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_REFUSED;
    }
    memset(&options, 0, sizeof options);
    options.size = (uint32_t)sizeof options;
    options.version = WEIVEL_STANDARD_WIRE_ENGINE_VERSION;
    options.limits = read->limits;
    options.bounds = read->bounds;
    options.wake = read->wake;
    options.wake_context = read->wake_context;
    options.submit = submit;
    options.submit_context = pump;
    options.seed = seed;
    options.withdrawal_milliseconds = read->withdrawal_milliseconds;
    options.waits = hand_reading_on;
    options.waits_context = pump;
    return pump->api->create(&options, &pump->engine);
}

static weivel_standard_wire_engine_outcome pump_create(const weivel_standard_wire_pump_options *options,
                                                       weivel_standard_wire_pump **made) {
    weivel_standard_wire_pump_options read;
    weivel_standard_wire_pump *pump;
    weivel_standard_wire_engine_outcome outcome;
    if (options == NULL || made == NULL || options->size < OPTIONS_FIRST_SHAPE) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    weivel_standard_sized_read(&read, sizeof read, options);
    if (read.submit == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    pump = weivel_standard_memory_allocate_zeroed(1, sizeof *pump);
    if (pump == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    pump->api = weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    pump->submit = read.submit;
    pump->submit_context = read.submit_context;
    pump->lock = weivel_standard_lock_create();
    outcome = pump->lock == NULL ? WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY : make_engine(pump, &read);
    if (outcome != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        weivel_standard_lock_destroy(pump->lock);
        weivel_standard_memory_release(pump);
        return outcome;
    }
    *made = pump;
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

static weivel_standard_wire_engine *pump_engine(weivel_standard_wire_pump *pump) {
    return pump == NULL ? NULL : pump->engine;
}

static void stop_listeners(weivel_standard_wire_pump *pump) {
    for (;;) {
        pump_listener *listener;
        weivel_standard_lock_acquire(pump->lock);
        listener = pump->listeners;
        if (listener != NULL) {
            pump->listeners = listener->next;
        }
        weivel_standard_lock_release(pump->lock);
        if (listener == NULL) {
            return;
        }
        weivel_standard_wire_listener_interrupt(listener->transport);
        weivel_standard_thread_join(listener->accepting);
        weivel_standard_wire_listener_close(listener->transport);
        weivel_standard_memory_release(listener);
    }
}

/** Ends each connection in the engine before its transport is interrupted, as pump_end does. */
static void stop_connections(weivel_standard_wire_pump *pump) {
    for (;;) {
        pump_connection *connection;
        weivel_standard_lock_acquire(pump->lock);
        connection = pump->connections;
        if (connection != NULL) {
            pump->connections = connection->next;
        }
        weivel_standard_lock_release(pump->lock);
        if (connection == NULL) {
            return;
        }
        pump->api->end(pump->engine, connection->id, WEIVEL_STANDARD_WIRE_ENGINE_WHY_HOST, NULL);
        if (pump_pause_at != NULL) {
            pump_pause_at(pump, PUMP_PAUSE_STOPPED);
        }
        stop_connection_threads(connection);
        weivel_standard_lock_acquire(pump->lock);
        connection->next = pump->stopped;
        pump->stopped = connection;
        weivel_standard_lock_release(pump->lock);
    }
}

static void pump_stop_connecting(weivel_standard_wire_pump *pump) {
    if (pump == NULL) {
        return;
    }
    weivel_standard_lock_acquire(pump->lock);
    pump->connects_stopped = 1;
    weivel_standard_lock_release(pump->lock);
}

static void pump_stop(weivel_standard_wire_pump *pump) {
    if (pump == NULL) {
        return;
    }
    weivel_standard_lock_acquire(pump->lock);
    pump->stopping = 1;
    weivel_standard_lock_release(pump->lock);
    stop_listeners(pump);
    stop_connections(pump);
}

static void pump_destroy(weivel_standard_wire_pump *pump) {
    if (pump == NULL) {
        return;
    }
    pump_stop(pump);
    while (pump->stopped != NULL) {
        pump_connection *connection = pump->stopped;
        pump->stopped = connection->next;
        free_connection_record(connection);
    }
    pump->api->destroy(pump->engine);
    weivel_standard_lock_destroy(pump->lock);
    weivel_standard_memory_release(pump);
}

static const weivel_standard_wire_pump_functions FUNCTIONS = {
    (uint32_t)sizeof(weivel_standard_wire_pump_functions),
    pump_create,
    pump_engine,
    pump_listen,
    pump_connect,
    pump_end,
    pump_accepted,
    pump_connected,
    pump_ended,
    pump_stop,
    pump_destroy,
    pump_stop_connecting,
};

const weivel_standard_wire_pump_functions *weivel_standard_wire_pump_api(uint32_t version) {
    if (version < OLDEST_PUMP_VERSION || version > WEIVEL_STANDARD_WIRE_ENGINE_VERSION) {
        return NULL;
    }
    return &FUNCTIONS;
}
