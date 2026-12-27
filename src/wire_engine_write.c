#include "wire_engine_internal.h"

#include "allocation.h"
#include "wire_bytes.h"

#include <string.h>

/** A buffer whose memory ran out: every later put is a no-op and it holds no bytes. */
#define BUFFER_FAILED SIZE_MAX

static int reserve(weivel_standard_wire_buffer *buffer, size_t more) {
    int out_of_memory = 0;
    if (buffer->capacity == BUFFER_FAILED) {
        return 0;
    }
    if (weivel_standard_wire_buffer_reserve(buffer, more, SIZE_MAX, &out_of_memory)) {
        return 1;
    }
    weivel_standard_wire_buffer_release(buffer);
    buffer->capacity = BUFFER_FAILED;
    return 0;
}

void engine_put_bytes(weivel_standard_wire_buffer *buffer, const void *bytes, size_t length) {
    if (length > 0 && reserve(buffer, length)) {
        memcpy(buffer->bytes + buffer->length, bytes, length);
        buffer->length += length;
    }
}

void engine_put_u32(weivel_standard_wire_buffer *buffer, uint32_t value) {
    uint8_t bytes[4];
    wire_put_u32(bytes, value);
    engine_put_bytes(buffer, bytes, sizeof bytes);
}

void engine_put_u64(weivel_standard_wire_buffer *buffer, uint64_t value) {
    uint8_t bytes[8];
    wire_put_u64(bytes, value);
    engine_put_bytes(buffer, bytes, sizeof bytes);
}

void engine_put_text(weivel_standard_wire_buffer *buffer, const char *text) {
    size_t length = strlen(text);
    engine_put_u32(buffer, (uint32_t)length);
    engine_put_bytes(buffer, text, length);
}

int engine_frame_begin(weivel_standard_wire_buffer *buffer, uint32_t kind, uint64_t call, uint32_t operation,
                       uint32_t status) {
    memset(buffer, 0, sizeof *buffer);
    buffer->size = (uint32_t)sizeof *buffer;
    engine_put_u32(buffer, 0);
    engine_put_u32(buffer, kind);
    engine_put_u64(buffer, call);
    engine_put_u32(buffer, operation);
    engine_put_u32(buffer, status);
    return buffer->bytes != NULL;
}

int engine_frame_finish(engine *engine, weivel_standard_wire_buffer *buffer) {
    if (buffer->bytes == NULL || buffer->length < WEIVEL_STANDARD_WIRE_HEADER_SIZE ||
        buffer->length > engine->limits.frame_bytes || buffer->length - 4 > UINT32_MAX) {
        return 0;
    }
    wire_put_u32(buffer->bytes, (uint32_t)(buffer->length - 4));
    return 1;
}

/** Counts a frame out of its connection's queue, and its served call out of the caps when it answered one. */
static void count_frame_out(engine_connection *connection, const engine_frame *frame) {
    if (connection->queued_frames > 0) {
        connection->queued_frames--;
    }
    if (frame->origin == FRAME_OF_FEED && connection->feed_frames > 0) {
        connection->feed_frames--;
    } else if (frame->origin == FRAME_OWED && connection->owed_frames > 0) {
        connection->owed_frames--;
    }
    if (frame->served != SERVED_NONE) {
        engine_count_served_out(connection, frame->served);
    }
}

void engine_free_outgoing(engine_connection *connection) {
    while (connection->outgoing != NULL) {
        engine_frame *frame = connection->outgoing;
        connection->outgoing = frame->next;
        count_frame_out(connection, frame);
        weivel_standard_memory_release(frame->bytes);
        weivel_standard_memory_release(frame);
    }
    connection->outgoing_tail = NULL;
}

/** Pops the head frame once written; the caller holds the connection's lock. Answers 1 when a feed-made one left. */
static int pop_written(engine_connection *connection) {
    engine_frame *frame = connection->outgoing;
    connection->outgoing = frame->next;
    if (connection->outgoing == NULL) {
        connection->outgoing_tail = NULL;
    }
    count_frame_out(connection, frame);
    weivel_standard_memory_release(frame->bytes);
    weivel_standard_memory_release(frame);
    return 1;
}

/**
 * Writes what is queued, as the thread that put a frame on an empty queue: `try_write` outside the lock, until the
 * queue is empty or the transport would block, when an OUTGOING record hands the connection to the host's writer.
 *
 * @implNote Each `try_write` counts as a run in flight, so an end that comes meanwhile finishes, and ENDED is queued,
 * only once it returned: a host frees what `try_write`'s context names on ENDED. The writer holds a reference of its
 * own throughout, since returning that run may retire the connection, whatever its caller holds. A frame counts as
 * begun before its `try_write`, since an end that comes meanwhile cannot know what the transport took.
 */
static void write_by_combining(engine_connection *connection) {
    engine *engine = connection->engine;
    int handed = 0;
    int drained_feed = 0;
    engine_connection_retain(connection);
    for (;;) {
        const uint8_t *bytes;
        size_t left;
        size_t written;
        uint64_t begun;
        weivel_standard_lock_acquire(connection->lock);
        if (connection->outgoing == NULL || connection->state == STATE_ENDED) {
            if (connection->state == STATE_ENDED) {
                engine_free_outgoing(connection);
            }
            connection->writing = 0;
            weivel_standard_lock_release(connection->lock);
            break;
        }
        bytes = connection->outgoing->bytes + connection->outgoing->written;
        left = connection->outgoing->length - connection->outgoing->written;
        begun = connection->frames_begun;
        connection->frames_begun = connection->outgoing->number;
        connection->runs_in_flight++;
        weivel_standard_lock_release(connection->lock);
        written = connection->try_write(connection->try_write_context, bytes, left);
        engine_run_returned(connection);
        weivel_standard_lock_acquire(connection->lock);
        if (written == 0) {
            connection->frames_begun = begun;
        } else if (written > left) {
            written = 0;
        }
        connection->outgoing->written += written;
        if (connection->outgoing->written == connection->outgoing->length) {
            drained_feed |= pop_written(connection);
        } else if (written < left) {
            connection->writing = 0;
            connection->handed_to_writer = 1;
            handed = 1;
            weivel_standard_lock_release(connection->lock);
            break;
        }
        weivel_standard_lock_release(connection->lock);
    }
    if (handed) {
        engine_signal(engine, connection, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_OUTGOING);
    }
    if (drained_feed) {
        engine_resume_if_drained(engine, connection);
    }
    engine_connection_release(connection);
}

static engine_queueing drop_frame(engine_connection *connection, uint8_t *bytes, uint32_t served,
                                  engine_queueing answered) {
    weivel_standard_memory_release(bytes);
    if (served != SERVED_NONE) {
        engine_count_served_out(connection, served);
    }
    return answered;
}

static engine_queueing queue_frame(engine_connection *connection, uint8_t *bytes, size_t length,
                                   engine_frame_origin origin, uint32_t served) {
    engine_frame *frame;
    if (connection->state == STATE_ENDED) {
        return drop_frame(connection, bytes, served, FRAME_LEFT_TO_WRITER);
    }
    frame = weivel_standard_memory_allocate_zeroed(1, sizeof *frame);
    if (frame == NULL) {
        return drop_frame(connection, bytes, served, FRAME_LOST);
    }
    frame->bytes = bytes;
    frame->length = length;
    frame->number = ++connection->frames_numbered;
    frame->origin = origin;
    frame->served = served;
    if (connection->outgoing_tail == NULL) {
        connection->outgoing = frame;
    } else {
        connection->outgoing_tail->next = frame;
    }
    connection->outgoing_tail = frame;
    connection->queued_frames++;
    if (origin == FRAME_OF_FEED) {
        connection->feed_frames++;
    } else if (origin == FRAME_OWED) {
        connection->owed_frames++;
    }
    if (!connection->writing && !connection->handed_to_writer) {
        connection->writing = 1;
        return FRAME_TO_WRITE;
    }
    return FRAME_LEFT_TO_WRITER;
}

void engine_queued(engine_connection *connection, engine_queueing queueing) {
    if (queueing == FRAME_TO_WRITE) {
        write_by_combining(connection);
    } else if (queueing == FRAME_LOST) {
        engine_end_connection(connection->engine, connection, WEIVEL_STANDARD_WIRE_ENGINE_WHY_MEMORY,
                              "no memory was left for a frame the other side waits for");
    }
}

static engine_queueing send_locked(engine_connection *connection, weivel_standard_wire_buffer *frame,
                                   engine_frame_origin origin, uint32_t served) {
    engine_queueing queueing;
    if (!engine_frame_finish(connection->engine, frame)) {
        weivel_standard_wire_buffer_release(frame);
        return drop_frame(connection, NULL, served, FRAME_LOST);
    }
    queueing = queue_frame(connection, frame->bytes, frame->length, origin, served);
    frame->bytes = NULL;
    frame->length = 0;
    frame->capacity = 0;
    return queueing;
}

engine_queueing engine_send_locked(engine_connection *connection, weivel_standard_wire_buffer *frame,
                                   engine_frame_origin origin) {
    return send_locked(connection, frame, origin, SERVED_NONE);
}

static void send(engine_connection *connection, weivel_standard_wire_buffer *frame, engine_frame_origin origin,
                 uint32_t served) {
    engine_queueing queueing;
    weivel_standard_lock_acquire(connection->lock);
    queueing = send_locked(connection, frame, origin, served);
    weivel_standard_lock_release(connection->lock);
    engine_queued(connection, queueing);
}

void engine_send_answer(engine_connection *connection, weivel_standard_wire_buffer *frame, uint32_t served) {
    send(connection, frame, FRAME_OF_CALLER, served);
}

void engine_send(engine_connection *connection, weivel_standard_wire_buffer *frame, engine_frame_origin origin) {
    send(connection, frame, origin, SERVED_NONE);
}

/** Drops what waits to be written, the frames no byte of which left as never sent. Answers 1 when one was dropped. */
static int drop_what_waits(engine_connection *connection) {
    int dropped = 0;
    while (connection->outgoing != NULL) {
        dropped = pop_written(connection);
    }
    return dropped;
}

/** Copies what waits into `to`, as far as it fits. Answers 1 when a whole frame left the queue. */
static int copy_what_waits(engine_connection *connection, uint8_t *to, size_t capacity, size_t *length) {
    size_t copied = 0;
    int popped = 0;
    while (connection->outgoing != NULL && copied < capacity) {
        engine_frame *frame = connection->outgoing;
        size_t part = frame->length - frame->written;
        if (part > capacity - copied) {
            part = capacity - copied;
        }
        memcpy(to + copied, frame->bytes + frame->written, part);
        connection->frames_begun = frame->number;
        copied += part;
        frame->written += part;
        if (frame->written == frame->length) {
            popped = pop_written(connection);
        }
    }
    *length = copied;
    return popped;
}

engine_outcome engine_take_call(weivel_standard_wire_engine *handle, uint64_t id, uint8_t *to, size_t capacity,
                                size_t *length, size_t *needed) {
    engine *engine = ENGINE_OF(handle);
    engine_connection *connection;
    int drained_feed;
    if (engine == NULL || length == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    *length = 0;
    connection = engine_find_connection(engine, id);
    if (connection == NULL) {
        return engine_no_connection(engine, id);
    }
    weivel_standard_lock_acquire(connection->lock);
    if (connection->state == STATE_ENDED) {
        weivel_standard_lock_release(connection->lock);
        engine_connection_release(connection);
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    drained_feed = to == NULL ? drop_what_waits(connection) : copy_what_waits(connection, to, capacity, length);
    if (needed != NULL) {
        *needed = connection->outgoing == NULL ? 0 : connection->outgoing->length - connection->outgoing->written;
    }
    weivel_standard_lock_release(connection->lock);
    if (drained_feed) {
        engine_resume_if_drained(engine, connection);
    }
    engine_connection_release(connection);
    return *length == 0 ? WEIVEL_STANDARD_WIRE_ENGINE_NONE : WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

engine_outcome engine_writable_call(weivel_standard_wire_engine *handle, uint64_t id) {
    engine *engine = ENGINE_OF(handle);
    engine_connection *connection;
    int writes;
    if (engine == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    connection = engine_find_connection(engine, id);
    if (connection == NULL) {
        return engine_no_connection(engine, id);
    }
    weivel_standard_lock_acquire(connection->lock);
    if (connection->state == STATE_ENDED) {
        weivel_standard_lock_release(connection->lock);
        engine_connection_release(connection);
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    connection->handed_to_writer = 0;
    writes = connection->outgoing != NULL && !connection->writing;
    if (writes) {
        connection->writing = 1;
    }
    weivel_standard_lock_release(connection->lock);
    if (writes) {
        write_by_combining(connection);
    }
    engine_connection_release(connection);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}
