#include "wire_engine_internal.h"

#include "allocation.h"
#include "wire_bytes.h"

#include <string.h>

/**
 * @file
 * A C caller's call into a stand-in (spec 10.7): the inputs encoded on the caller's thread, the frame written by
 * combining, and the thread waiting on its own condition, holding no lock, until the feeder decodes the answer into
 * the caller's answers and wakes it. A release through a stand-in crosses as the ONE_WAY its holding asks.
 */

static const char ENDED_REFUSAL[] = "the connection to the program providing it ended";
static const char BOUND_REFUSAL[] = "too many things are held or in flight across this connection";
static const char NO_READER_RELEASE[] =
    "a release returned without waiting for the calls into what its handle's call lent: no thread could read the "
    "connection meanwhile";
static const char NO_READER_REFUSAL[] = "this program had no thread to read the connection while the call waited";
static const char REFUSED_ACROSS[] = "the program across refused the call";

void engine_send_release_of(engine_connection *connection, const engine_stand_in *stand_in, size_t operation,
                            uint64_t id);

/* The storage a decoded answer keeps its block in. */

void engine_free_decoded_answers(const engine_shape *shape, size_t operation, void **answers) {
    const wire_operation *called = &shape->wire->operations[operation];
    size_t at;
    for (at = 0; answers != NULL && at < called->parameter_count; at++) {
        const wire_field *parameter = &called->parameters[at];
        if (answers[at] != NULL && (parameter->role == (uint32_t)WEIVEL_STANDARD_DESCRIBED_ANSWER ||
                                    parameter->role == (uint32_t)WEIVEL_STANDARD_DESCRIBED_REFUSAL)) {
            weivel_standard_wire_free_storage_of(shape->wire, parameter, answers[at]);
        }
    }
}

/** Frees what was decoded into a C caller's answers, which it never releases once its call is not answered OK. */
static void take_back_answers(const engine_waiting *waiting) {
    const wire_operation *called = &waiting->shape->wire->operations[waiting->operation];
    size_t at;
    for (at = 0; at < called->parameter_count; at++) {
        void *answer = NULL;
        if (called->parameters[at].role == (uint32_t)WEIVEL_STANDARD_DESCRIBED_ANSWER) {
            memcpy(&answer, waiting->arguments[at], sizeof answer);
            weivel_standard_wire_free_storage_of(waiting->shape->wire, &called->parameters[at], answer);
        }
    }
}

/* Waiting. */

static void wake(engine_waiting *waiting, uint32_t status, uint32_t broken) {
    weivel_standard_lock_acquire(waiting->lock);
    waiting->status = status;
    waiting->broken = broken;
    waiting->done = 1;
    weivel_standard_lock_wake_waiters(waiting->lock);
    weivel_standard_lock_release(waiting->lock);
}

static void await(engine_waiting *waiting) {
    weivel_standard_lock_acquire(waiting->lock);
    while (!waiting->done) {
        weivel_standard_lock_wait(waiting->lock);
    }
    weivel_standard_lock_release(waiting->lock);
}

static void settle(engine_connection *connection, engine_waiting *waiting, uint32_t status, uint32_t broken);

void engine_fail_waiting(engine_connection *connection) {
    engine_waiting *waiting;
    uint64_t begun;
    weivel_standard_lock_acquire(connection->lock);
    waiting = connection->waiting;
    connection->waiting = NULL;
    begun = connection->frames_begun;
    weivel_standard_lock_release(connection->lock);
    while (waiting != NULL) {
        engine_waiting *next = waiting->next;
        if (waiting->frame <= begun) {
            settle(connection, waiting, WEIVEL_STATUS_OUTCOME_UNKNOWN, 0);
        } else {
            settle(connection, waiting, WEIVEL_STATUS_REFUSED, 1);
        }
        waiting = next;
    }
}

static engine_waiting *unlink_waiting(engine_connection *connection, uint64_t call) {
    engine_waiting **link;
    engine_waiting *found = NULL;
    weivel_standard_lock_acquire(connection->lock);
    for (link = &connection->waiting; *link != NULL; link = &(*link)->next) {
        if ((*link)->call == call) {
            found = *link;
            *link = found->next;
            break;
        }
    }
    weivel_standard_lock_release(connection->lock);
    return found;
}

/* The answer, on the feeder. */

/**
 * Keeps the blocks an answer with no release took, as long as the stand-in that answered it (spec 9.2 rule 3), each
 * answer charged the bytes it crossed in against the bound of what a stand-in keeps.
 *
 * @implNote One copy per distinct answer (rev 26) is not kept: a later equal answer would have to hand the consumer
 * what the first decode wrote into its answers, member by member through the description, which costs as much as the
 * decode it saves; the bounds hold what a polled operation can grow to instead.
 */
static int keep_blocks(engine_stand_in *stand_in, void **storages, size_t count, size_t bytes, int *refused) {
    engine *engine = stand_in->engine;
    size_t at;
    size_t blocks = 0;
    for (at = 0; at < count; at++) {
        blocks += storages[at] != NULL;
    }
    if (blocks == 0) {
        return 1;
    }
    weivel_standard_lock_acquire(engine->counts);
    if (stand_in->kept_count + blocks > engine->bounds.kept_answers ||
        stand_in->kept_bytes + bytes > engine->bounds.kept_answer_bytes) {
        weivel_standard_lock_release(engine->counts);
        *refused = 1;
        return 0;
    }
    if (stand_in->kept_count + blocks > stand_in->kept_capacity) {
        size_t capacity = (stand_in->kept_count + blocks) * 2;
        void **grown = weivel_standard_memory_reallocate(stand_in->kept, capacity * sizeof *grown);
        if (grown == NULL) {
            weivel_standard_lock_release(engine->counts);
            return 0;
        }
        stand_in->kept = grown;
        stand_in->kept_capacity = capacity;
    }
    for (at = 0; at < count; at++) {
        if (storages[at] != NULL) {
            stand_in->kept[stand_in->kept_count++] = storages[at];
            storages[at] = NULL;
        }
    }
    stand_in->kept_bytes += bytes;
    weivel_standard_lock_release(engine->counts);
    return 1;
}

/** The handles an answer made were answered by a call that lent definitions still held for them. */
static void mark_received_lending(engine_connection *connection, const engine_crossing *crossing,
                                  const engine_waiting *waiting) {
    size_t at;
    weivel_standard_lock_acquire(connection->lock);
    for (at = 0; at < crossing->handle_count; at++) {
        engine_received_handle *received = (engine_received_handle *)(uintptr_t)crossing->handles[at];
        received->lending_call = waiting->call | ENGINE_OWN_CALL;
        received->lent = weivel_standard_memory_allocate(waiting->lent_count * sizeof *received->lent);
        if (received->lent != NULL) {
            memcpy(received->lent, waiting->lent, waiting->lent_count * sizeof *received->lent);
            received->lent_count = waiting->lent_count;
        }
    }
    weivel_standard_lock_release(connection->lock);
}

static int lends_past_the_call(const engine_waiting *waiting, uint32_t status) {
    return waiting->lent_count > 0 && status == WEIVEL_STATUS_OK &&
           !weivel_standard_wire_operation_borrows(waiting->shape->wire, waiting->operation);
}

/** OUTCOME_UNKNOWN for answers past what the stand-in keeps; any other failure ends the connection. */
static weivel_status decode_answers(engine_connection *connection, engine_waiting *waiting, const uint8_t *payload,
                                    size_t length) {
    engine_crossing crossing;
    weivel_standard_wire_handles handles;
    size_t count = waiting->shape->description->operations[waiting->operation].parameter_count;
    void **storages = weivel_standard_memory_allocate_zeroed(count, sizeof(void *));
    weivel_status status;
    int refused = 0;
    if (storages == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    engine_crossing_begin(&crossing, connection, waiting->shape, WEIVEL_STANDARD_WIRE_ANSWERS, waiting->operation,
                          waiting->call | ENGINE_OWN_CALL, waiting->stand_in->reference);
    handles = engine_handles_for(&crossing);
    status = weivel_standard_wire_decode(waiting->shape->wire, waiting->operation, WEIVEL_STANDARD_WIRE_ANSWERS,
                                         payload, length, waiting->arguments, &handles, &connection->engine->limits,
                                         storages, NULL);
    if (status == WEIVEL_STATUS_OK) {
        if (crossing.received_held != NULL) {
            engine_crossing_carry(&crossing);
        } else {
            engine_attach_holdings(connection, crossing.call, crossing.ids, crossing.count,
                                   waiting->stand_in->reference);
        }
        if (lends_past_the_call(waiting, status)) {
            mark_received_lending(connection, &crossing, waiting);
        }
        if (waiting->staged) {
            waiting->storages = storages;
            engine_crossing_free(&crossing);
            return status;
        }
        if (!keep_blocks(waiting->stand_in, storages, count - 1, length, &refused)) {
            status = refused ? WEIVEL_STATUS_OUTCOME_UNKNOWN : WEIVEL_STATUS_OUT_OF_MEMORY;
            take_back_answers(waiting);
        }
    }
    for (count = 0; count + 1 < waiting->shape->description->operations[waiting->operation].parameter_count;
         count++) {
        weivel_standard_wire_storage_release(storages[count]);
    }
    weivel_standard_memory_release(storages);
    engine_crossing_free(&crossing);
    return status;
}

static weivel_status decode_refusal(engine_connection *connection, engine_waiting *waiting, const uint8_t *payload,
                                    size_t length) {
    size_t count = waiting->shape->description->operations[waiting->operation].parameter_count;
    void **storages = weivel_standard_memory_allocate_zeroed(count, sizeof(void *));
    weivel_status status;
    int refused = 0;
    if (storages == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    status = weivel_standard_wire_decode(waiting->shape->wire, waiting->operation, WEIVEL_STANDARD_WIRE_REFUSAL,
                                         payload, length, waiting->arguments, NULL, &connection->engine->limits,
                                         storages, NULL);
    if (status == WEIVEL_STATUS_OK && waiting->staged) {
        waiting->storages = storages;
        return status;
    }
    if (status == WEIVEL_STATUS_OK) {
        keep_blocks(waiting->stand_in, storages, count - 1, length, &refused);
    }
    for (count = 0; count + 1 < waiting->shape->description->operations[waiting->operation].parameter_count;
         count++) {
        weivel_standard_wire_storage_release(storages[count]);
    }
    weivel_standard_memory_release(storages);
    return status;
}

engine_outcome engine_read_answer(engine_connection *connection, const weivel_standard_wire_header *header,
                                  const uint8_t *payload, size_t length) {
    engine_waiting *waiting = unlink_waiting(connection, header->call);
    uint32_t status = header->status;
    weivel_status decoded = WEIVEL_STATUS_OK;
    if (waiting == NULL || header->operation != waiting->operation) {
        if (waiting != NULL) {
            settle(connection, waiting, WEIVEL_STATUS_OUTCOME_UNKNOWN, 0);
        }
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    if (status > WEIVEL_STATUS_OUTCOME_UNKNOWN) {
        status = WEIVEL_STATUS_OUTCOME_UNKNOWN;
    }
    if (status == WEIVEL_STATUS_OK) {
        decoded = decode_answers(connection, waiting, payload, length);
        if (decoded == WEIVEL_STATUS_OUTCOME_UNKNOWN) {
            status = WEIVEL_STATUS_OUTCOME_UNKNOWN;
            decoded = WEIVEL_STATUS_OK;
        }
    } else if (status == WEIVEL_STATUS_REFUSED && engine_takes_refusal(waiting->shape, waiting->operation)) {
        if (length == 0) {
            waiting->refusal_missing = 1;
        } else {
            decoded = decode_refusal(connection, waiting, payload, length);
        }
    }
    if (decoded != WEIVEL_STATUS_OK) {
        waiting->refusal_missing = status == WEIVEL_STATUS_REFUSED;
        settle(connection, waiting, status == WEIVEL_STATUS_OK ? WEIVEL_STATUS_OUTCOME_UNKNOWN : status, 0);
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    if (!lends_past_the_call(waiting, status)) {
        engine_end_holdings_of_call(connection, waiting->call | ENGINE_OWN_CALL, waiting->lent, waiting->lent_count,
                                    1);
    }
    settle(connection, waiting, status, 0);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/* Calling. */

static weivel_status refuse_locally(engine_stand_in *stand_in, size_t operation, void **arguments,
                                    const char *detail) {
    const weivel_standard_described_operation *described = &stand_in->shape->description->operations[operation];
    if (engine_takes_refusal(stand_in->shape, operation)) {
        void *refusal = NULL;
        memcpy(&refusal, arguments[described->parameter_count - 2], sizeof refusal);
        engine_fill_refusal(stand_in->shape, operation, refusal, detail);
    }
    return WEIVEL_STATUS_REFUSED;
}

/** Counts a call this side makes in, unless past the outgoing caps (never above what the other side serves). */
static int count_call_in(engine_connection *connection, int blocking, uint64_t *call) {
    engine *engine = connection->engine;
    int counted = 0;
    weivel_standard_lock_acquire(connection->lock);
    if (connection->state == STATE_OPEN &&
        (blocking ? connection->calls_blocking < engine->bounds.blocking_per_connection
                  : connection->calls_nonblocking < engine->bounds.nonblocking_per_connection)) {
        if (blocking) {
            connection->calls_blocking++;
        } else {
            connection->calls_nonblocking++;
        }
        *call = ++connection->last_call;
        counted = 1;
    }
    weivel_standard_lock_release(connection->lock);
    return counted;
}

static void count_call_out(engine_connection *connection, int blocking) {
    weivel_standard_lock_acquire(connection->lock);
    if (blocking) {
        connection->calls_blocking--;
    } else {
        connection->calls_nonblocking--;
    }
    weivel_standard_lock_release(connection->lock);
}

/** Answers 0 when no memory was left for it. */
static int begin_call_frame(const engine_stand_in *stand_in, weivel_standard_wire_buffer *frame, uint64_t call,
                             size_t operation, uint64_t cause) {
    if (stand_in->backend == BACKEND_ENTRY) {
        engine_frame_begin(frame, WEIVEL_STANDARD_WIRE_CALL, call, (uint32_t)operation, WEIVEL_STATUS_OK);
        engine_put_u32(frame, (uint32_t)stand_in->target);
    } else {
        engine_frame_begin(frame, WEIVEL_STANDARD_WIRE_DEFINITION_CALL, call, (uint32_t)operation, WEIVEL_STATUS_OK);
        engine_put_u64(frame, stand_in->target);
    }
    engine_put_u64(frame, cause);
    return frame->bytes != NULL;
}

static engine_waiting *make_waiting(engine_stand_in *stand_in, size_t operation, void **arguments, uint64_t call,
                                    uint64_t cause, engine_crossing *crossing) {
    engine_waiting *waiting = weivel_standard_memory_allocate_zeroed(1, sizeof *waiting);
    if (waiting == NULL) {
        return NULL;
    }
    waiting->lock = weivel_standard_lock_create();
    if (crossing->count > 0) {
        waiting->lent = weivel_standard_memory_allocate(crossing->count * sizeof *waiting->lent);
    }
    if (waiting->lock == NULL || (crossing->count > 0 && waiting->lent == NULL)) {
        weivel_standard_lock_destroy(waiting->lock);
        weivel_standard_memory_release(waiting->lent);
        weivel_standard_memory_release(waiting);
        return NULL;
    }
    if (crossing->count > 0) {
        memcpy(waiting->lent, crossing->ids, crossing->count * sizeof *waiting->lent);
    }
    waiting->lent_count = crossing->count;
    waiting->handles = crossing->handles;
    waiting->handle_count = crossing->handle_count;
    crossing->handles = NULL;
    crossing->handle_count = 0;
    waiting->call = call;
    waiting->cause = cause;
    waiting->shape = stand_in->shape;
    waiting->operation = operation;
    waiting->arguments = arguments;
    waiting->stand_in = stand_in;
    return waiting;
}

static void free_waiting(engine_waiting *waiting) {
    weivel_standard_lock_destroy(waiting->lock);
    weivel_standard_memory_release(waiting->lent);
    weivel_standard_memory_release(waiting->handles);
    weivel_standard_memory_release(waiting);
}

/**
 * Queues the frame and the waiting call together, so the answer always finds it; REFUSED once the connection ended, and
 * OUT_OF_MEMORY with the call no longer waiting when the frame could not be queued.
 */
static weivel_status send_waiting(engine_connection *connection, engine_waiting *waiting,
                                  weivel_standard_wire_buffer *frame) {
    engine_queueing queueing;
    weivel_standard_lock_acquire(connection->lock);
    if (connection->state != STATE_OPEN) {
        weivel_standard_lock_release(connection->lock);
        weivel_standard_wire_buffer_release(frame);
        return WEIVEL_STATUS_REFUSED;
    }
    waiting->next = connection->waiting;
    connection->waiting = waiting;
    queueing = engine_send_locked(connection, frame, FRAME_OF_CALLER);
    waiting->frame = connection->frames_numbered;
    if (queueing == FRAME_LOST) {
        connection->waiting = waiting->next;
    }
    weivel_standard_lock_release(connection->lock);
    if (queueing == FRAME_LOST) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    engine_queued(connection, queueing);
    return WEIVEL_STATUS_OK;
}

/**
 * Encodes and sends a call, its waiting linked to the connection before the frame can be answered; answers OK with
 * `*sent`, or what the caller is answered at once, the refusal then filled in `arguments`.
 */
static weivel_status send_across(engine_stand_in *stand_in, engine_connection *connection, size_t operation,
                                 void **arguments, engine_run *container, uint64_t cause, engine_waiting **sent) {
    int blocking = engine_is_blocking(stand_in->shape, operation);
    uint64_t call = 0;
    engine_crossing crossing;
    weivel_standard_wire_handles handles;
    weivel_standard_wire_buffer frame;
    engine_waiting *waiting;
    weivel_status status;
    int ended = 0;
    if (!count_call_in(connection, blocking, &call)) {
        return refuse_locally(stand_in, operation, arguments,
                              engine_state_of(connection) == STATE_ENDED ? ENDED_REFUSAL : BOUND_REFUSAL);
    }
    engine_crossing_begin(&crossing, connection, stand_in->shape, WEIVEL_STANDARD_WIRE_INPUTS, operation,
                          call | ENGINE_OWN_CALL, 0);
    handles = engine_handles_for(&crossing);
    status = begin_call_frame(stand_in, &frame, call, operation, cause)
                 ? weivel_standard_wire_encode(stand_in->shape->wire, operation, WEIVEL_STANDARD_WIRE_INPUTS, arguments,
                                               &handles, &connection->engine->limits, &frame, NULL)
                 : WEIVEL_STATUS_OUT_OF_MEMORY;
    waiting = status == WEIVEL_STATUS_OK ? make_waiting(stand_in, operation, arguments, call, cause, &crossing) : NULL;
    if (status == WEIVEL_STATUS_OK) {
        status = waiting == NULL ? WEIVEL_STATUS_OUT_OF_MEMORY : WEIVEL_STATUS_OK;
    }
    if (waiting != NULL && container != NULL) {
        waiting->staged = 1;
        waiting->container = container;
        waiting->blocking = (uint32_t)blocking;
    }
    *sent = waiting;
    if (status == WEIVEL_STATUS_OK) {
        status = send_waiting(connection, waiting, &frame);
        ended = status == WEIVEL_STATUS_REFUSED;
    }
    if (status != WEIVEL_STATUS_OK) {
        *sent = NULL;
        int bound = crossing.refused_by_bound;
        engine_crossing_undo(&crossing);
        engine_crossing_free(&crossing);
        weivel_standard_wire_buffer_release(&frame);
        if (waiting != NULL) {
            free_waiting(waiting);
        }
        count_call_out(connection, blocking);
        if (status == WEIVEL_STATUS_OUT_OF_MEMORY) {
            return status;
        }
        return !ended && !bound ? WEIVEL_STATUS_MALFORMED
                                : refuse_locally(stand_in, operation, arguments, bound ? BOUND_REFUSAL : ENDED_REFUSAL);
    }
    engine_crossing_free(&crossing);
    return WEIVEL_STATUS_OK;
}

/** The cause a call is made under: the calling thread's, or a fresh one. */
static uint64_t cause_of_call(engine *engine) {
    return engine_thread_cause() != 0 ? engine_thread_cause() : engine_fresh_cause(engine);
}

/** A staged call's cause: the SERVE's it is made within while that SERVE is unanswered, else as any call's. */
static uint64_t cause_of_staged_call(engine *engine, uint64_t within) {
    uint64_t cause = within != 0 ? engine_cause_of_serve(engine, within) : 0;
    return cause != 0 ? cause : cause_of_call(engine);
}

/**
 * Marks the call a marked thread is about to make and wait on, before its frame can leave, so a SERVE nested in it,
 * which only that thread could run, is refused rather than queued behind the wait (spec 10.7). Each marked thread
 * links its own wait.
 */
static void mark_loop_waiting(engine *engine, engine_loop_wait *wait) {
    weivel_standard_lock_acquire(engine->counts);
    wait->next = engine->loop_waits;
    engine->loop_waits = wait;
    weivel_standard_lock_release(engine->counts);
}

static void unmark_loop_waiting(engine *engine, engine_loop_wait *wait) {
    engine_loop_wait **link;
    weivel_standard_lock_acquire(engine->counts);
    for (link = &engine->loop_waits; *link != NULL; link = &(*link)->next) {
        if (*link == wait) {
            *link = wait->next;
            break;
        }
    }
    weivel_standard_lock_release(engine->counts);
}

static weivel_status call_across(engine_stand_in *stand_in, engine_connection *connection, size_t operation,
                                 void **arguments) {
    int blocking = engine_is_blocking(stand_in->shape, operation);
    int marked = engine_thread_marked(connection->engine);
    engine_waiting *waiting = NULL;
    engine_loop_wait wait;
    weivel_status status;
    wait.next = NULL;
    wait.cause = cause_of_call(connection->engine);
    if (!engine_may_wait(connection->engine)) {
        return refuse_locally(stand_in, operation, arguments, NO_READER_REFUSAL);
    }
    if (marked) {
        mark_loop_waiting(connection->engine, &wait);
    }
    status = send_across(stand_in, connection, operation, arguments, NULL, wait.cause, &waiting);
    if (waiting != NULL) {
        await(waiting);
    }
    if (marked) {
        unmark_loop_waiting(connection->engine, &wait);
    }
    if (waiting == NULL) {
        return status;
    }
    status = (weivel_status)waiting->status;
    if (waiting->broken) {
        status = refuse_locally(stand_in, operation, arguments, ENDED_REFUSAL);
    } else if (waiting->refusal_missing) {
        status = refuse_locally(stand_in, operation, arguments, REFUSED_ACROSS);
    }
    free_waiting(waiting);
    count_call_out(connection, blocking);
    return status;
}

/* Releasing through a stand-in. */

/**
 * 1 while a definition the handle's call lent is still held for that call, or a call into it is still in flight: the
 * caller holds the connection's lock.
 */
static int lent_still_reaches(engine_connection *connection, const engine_received_handle *received) {
    size_t at;
    for (at = 0; at < received->lent_count; at++) {
        engine_entry *entry = engine_entry_find(connection, received->lent[at]);
        engine_holding *holding;
        if (entry == NULL) {
            continue;
        }
        if (entry->calls > 0) {
            return 1;
        }
        for (holding = entry->holdings; holding != NULL; holding = holding->next) {
            if (holding->call == received->lending_call) {
                return 1;
            }
        }
    }
    return 0;
}

static int names_handle(const engine_waiting *waiting, uint64_t id) {
    size_t at;
    for (at = 0; at < waiting->handle_count; at++) {
        if (waiting->handles[at] == id) {
            return 1;
        }
    }
    return 0;
}

/** 1 when this thread runs within a call of this side that was handed the handle, whose return the release awaits. */
static int is_within_call_handed(engine_connection *connection, const engine_received_handle *received) {
    uint64_t cause = engine_thread_cause();
    const engine_waiting *waiting;
    int within = 0;
    if (cause == 0) {
        return 0;
    }
    weivel_standard_lock_acquire(connection->lock);
    for (waiting = connection->waiting; waiting != NULL && !within; waiting = waiting->next) {
        within = waiting->cause == cause && names_handle(waiting, received->id);
    }
    weivel_standard_lock_release(connection->lock);
    return within;
}

/**
 * Waits until the other side released every definition the handle's call lent and no call into them is in flight, so
 * once a release returns nothing made on behalf of the handle reaches the caller (`events.h`'s promise); from inside a
 * call into one of them, or one made by a call that was handed the handle, it returns at once, since waiting there
 * would wait on itself.
 */
static void await_lent_released(engine_connection *connection, const engine_received_handle *received) {
    size_t at;
    int waits;
    if (received->lending_call == 0) {
        return;
    }
    for (at = 0; at < received->lent_count; at++) {
        if (engine_thread_runs_into(connection, received->lent[at])) {
            return;
        }
    }
    if (is_within_call_handed(connection, received)) {
        return;
    }
    weivel_standard_lock_acquire(connection->lock);
    waits = connection->state != STATE_ENDED && lent_still_reaches(connection, received);
    weivel_standard_lock_release(connection->lock);
    if (waits && !engine_may_wait(connection->engine)) {
        engine_log(connection->engine, WEIVEL_STANDARD_WIRE_ENGINE_WARNING, NO_READER_RELEASE);
        return;
    }
    weivel_standard_lock_acquire(connection->lock);
    while (connection->state != STATE_ENDED && lent_still_reaches(connection, received)) {
        weivel_standard_lock_wait(connection->lock);
    }
    weivel_standard_lock_release(connection->lock);
}

/**
 * Releases a handle received across. A C caller waits for what the handle's call lent (`events.h`'s promise); the
 * binding never waits on calls running in its own language, so its queued SERVE records for them are refused instead.
 */
static int release_handle(engine_stand_in *stand_in, engine_connection *connection, size_t operation,
                          void *handle, uint64_t reference) {
    engine_received_handle **link;
    engine_received_handle *received = NULL;
    int by_binding = reference != 0;
    weivel_standard_lock_acquire(connection->lock);
    for (link = &connection->received_handles; *link != NULL; link = &(*link)->next) {
        if (by_binding ? (*link)->reference == reference : (void *)*link == handle) {
            received = *link;
            *link = received->next;
            break;
        }
    }
    weivel_standard_lock_release(connection->lock);
    if (received == NULL) {
        return 0;
    }
    if (!by_binding) {
        engine_reference_end(connection->engine, received->reference);
    }
    if (by_binding || engine_thread_marked(connection->engine)) {
        engine_refuse_serves_lent_to(connection, received->lending_call, received->lent, received->lent_count);
        engine_send_release_of(connection, stand_in, operation, received->id);
    } else {
        engine_send_release_of(connection, stand_in, operation, received->id);
        await_lent_released(connection, received);
    }
    weivel_standard_memory_release(received->lent);
    weivel_standard_memory_release(received);
    return 1;
}

static void release_held(engine_stand_in *stand_in, engine_connection *connection, size_t operation,
                         void *answer) {
    engine_received_held **link;
    engine_received_held *held = NULL;
    weivel_standard_lock_acquire(connection->lock);
    for (link = &connection->received_held; *link != NULL; link = &(*link)->next) {
        if ((*link)->answer == answer) {
            held = *link;
            *link = held->next;
            break;
        }
    }
    weivel_standard_lock_release(connection->lock);
    if (held == NULL) {
        return;
    }
    engine_send_release_of(connection, stand_in, operation, held->id);
    engine_end_holdings_of_call(connection, held->call, held->carried, held->carried_count, 0);
    weivel_standard_memory_release(held->carried);
    weivel_standard_memory_release(held);
}

static void release_through(engine_stand_in *stand_in, engine_connection *connection, size_t operation,
                            void **arguments) {
    const weivel_standard_described_operation *described = &stand_in->shape->description->operations[operation];
    const weivel_standard_described_parameter *parameter;
    void *released = NULL;
    if (described->parameter_count != 2) {
        return;
    }
    parameter = &described->parameters[1];
    memcpy(&released, arguments[0], sizeof released);
    if (released == NULL) {
        return;
    }
    if (parameter->kind == (uint32_t)WEIVEL_STANDARD_DESCRIBED_HANDLE) {
        if (connection != NULL) {
            release_handle(stand_in, connection, operation, released, 0);
        }
        return;
    }
    if (connection != NULL && weivel_standard_wire_operation_releases_a_held_answer(stand_in->shape->wire, operation)) {
        release_held(stand_in, connection, operation, released);
    }
    weivel_standard_wire_free_storage_of(stand_in->shape->wire,
                                         &stand_in->shape->wire->operations[operation].parameters[0], released);
}

weivel_status engine_stand_in_call(engine_stand_in *stand_in, engine_connection *connection, size_t operation,
                                   void **arguments) {
    if (stand_in->shape->description->operations[operation].returns == (uint32_t)WEIVEL_STANDARD_DESCRIBED_NOTHING) {
        release_through(stand_in, connection, operation, arguments);
        return WEIVEL_STATUS_OK;
    }
    if (stand_in->backend == BACKEND_HOST || connection == NULL) {
        return refuse_locally(stand_in, operation, arguments, ENDED_REFUSAL);
    }
    return call_across(stand_in, connection, operation, arguments);
}

/* A binding's calls, answered by ANSWERED records. */

static void release_blocks(engine_waiting *waiting) {
    size_t at;
    if (waiting->storages == NULL) {
        return;
    }
    for (at = 0; at + 1 < waiting->shape->description->operations[waiting->operation].parameter_count; at++) {
        weivel_standard_wire_storage_release(waiting->storages[at]);
    }
    weivel_standard_memory_release(waiting->storages);
    waiting->storages = NULL;
}

/**
 * Stages the part a settled call is answered with after its status; an answer that cannot be staged is OUTCOME_UNKNOWN,
 * a refusal MALFORMED.
 */
static uint32_t stage_answer(engine *engine, engine_shape *shape, size_t operation, void *const *arguments,
                             uint32_t status, weivel_standard_wire_buffer *record, engine_staging *staging) {
    weivel_standard_wire_part part;
    size_t before = record->length;
    if (status == WEIVEL_STATUS_OK) {
        part = WEIVEL_STANDARD_WIRE_ANSWERS;
    } else if (status == WEIVEL_STATUS_REFUSED && engine_takes_refusal(shape, operation)) {
        part = WEIVEL_STANDARD_WIRE_REFUSAL;
    } else {
        return status;
    }
    if (wire_staged_encode(shape->wire, operation, part, arguments, &staging->handles, &staging->staged,
                           &engine->limits, record, NULL) != WEIVEL_STATUS_OK) {
        engine_staging_discard(staging);
        record->length = before;
        return status == WEIVEL_STATUS_OK ? WEIVEL_STATUS_OUTCOME_UNKNOWN : WEIVEL_STATUS_MALFORMED;
    }
    return status;
}

size_t engine_held_answer_count(const engine_shape *shape, size_t operation) {
    const wire_operation *called = &shape->wire->operations[operation];
    size_t count = 0;
    size_t at;
    for (at = 0; at < called->parameter_count; at++) {
        count += called->parameters[at].holds_definitions != 0;
    }
    return count;
}

/** The held answers' references, then the answers; nothing of either unless the answers stage. */
static uint32_t stage_answered(engine *engine, engine_shape *shape, size_t operation, void *const *arguments,
                               const uint64_t *held, uint32_t status,
                               weivel_standard_wire_buffer *record, engine_staging *staging) {
    size_t before = record->length;
    size_t at;
    uint32_t staged;
    if (status == WEIVEL_STATUS_OK) {
        for (at = 0; at < engine_held_answer_count(shape, operation); at++) {
            engine_put_u64(record, held == NULL ? 0 : held[at]);
        }
    }
    if (record->bytes == NULL) {
        return status;
    }
    staged = stage_answer(engine, shape, operation, arguments, status, record, staging);
    if (staged != status && record->bytes != NULL) {
        record->length = before;
    }
    return staged;
}

/** What a call is answered whose answer is lost with the memory for it: never REFUSED, which would carry a refusal. */
static uint32_t status_without_memory(uint32_t status) {
    return status == WEIVEL_STATUS_OK        ? WEIVEL_STATUS_OUTCOME_UNKNOWN
           : status == WEIVEL_STATUS_REFUSED ? WEIVEL_STATUS_OUT_OF_MEMORY
                                             : status;
}

static void link_answered(engine *engine, engine_record *record) {
    if (engine_record_link(engine, record)) {
        engine_wake(engine);
    }
}

uint32_t engine_record_answered(engine *engine, engine_connection *connection, engine_run *made, engine_shape *shape,
                                size_t operation, void *const *arguments, const uint64_t *held, uint32_t status) {
    weivel_standard_wire_buffer record;
    engine_staging staging;
    engine_record *answered = NULL;
    uint32_t staged = status;
    engine_record_begin(&record, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ANSWERED);
    engine_put_u64(&record, made->id);
    engine_put_u32(&record, status);
    engine_staging_begin(&staging, engine, connection);
    if (record.bytes != NULL) {
        staged = stage_answered(engine, shape, operation, arguments, held, status, &record, &staging);
    }
    if (record.bytes != NULL) {
        wire_put_u32(record.bytes + 4, (uint32_t)record.length);
        wire_put_u32(record.bytes + ENGINE_ANSWERED_STATUS_AT, staged);
        answered = engine_record_make(NULL, record.bytes, record.length);
    }
    weivel_standard_wire_buffer_release(&record);
    if (answered == NULL) {
        engine_staging_discard(&staging);
        staged = status_without_memory(status);
        answered = made->spare;
        made->spare = NULL;
        wire_put_u32(answered->bytes + ENGINE_ANSWERED_STATUS_AT, staged);
    }
    engine_staging_end(&staging);
    link_answered(engine, answered);
    return staged;
}

/**
 * The references a binding holds the call's held answers under, one per answer that crosses with a held id; NULL when
 * the operation has none or the call did not answer OK.
 */
static uint64_t *hold_staged_answers(engine_connection *connection, engine_waiting *waiting, uint32_t status) {
    const wire_operation *called = &waiting->shape->wire->operations[waiting->operation];
    const weivel_standard_described_operation *described =
        &waiting->shape->description->operations[waiting->operation];
    size_t count = engine_held_answer_count(waiting->shape, waiting->operation);
    uint64_t *held;
    size_t at;
    size_t made = 0;
    if (count == 0 || status != WEIVEL_STATUS_OK) {
        return NULL;
    }
    held = weivel_standard_memory_allocate_zeroed(count, sizeof *held);
    for (at = 0; held != NULL && at < called->parameter_count; at++) {
        if (called->parameters[at].holds_definitions) {
            held[made++] = engine_hold_received_answer(
                connection->engine, connection, waiting->call | ENGINE_OWN_CALL, at, waiting->stand_in->reference,
                engine_release_named(waiting->shape, described->parameters[at + 1].release));
        }
    }
    return held;
}

/** Releases the held answers a record that did not reach the binding would have handed it. */
static void release_unhanded(engine *engine, const uint64_t *held, size_t count) {
    size_t at;
    for (at = 0; held != NULL && at < count; at++) {
        if (held[at] != 0) {
            engine_reference_release(engine, held[at]);
        }
    }
}

/** A binding's call settled: its ANSWERED record queued and everything it held freed. */
static void settle_staged(engine_connection *connection, engine_waiting *waiting, uint32_t status, uint32_t broken) {
    void **arguments = waiting->container->arguments;
    uint64_t *held;
    if (broken) {
        status = refuse_locally(waiting->stand_in, waiting->operation, arguments, ENDED_REFUSAL);
    } else if (waiting->refusal_missing) {
        status = refuse_locally(waiting->stand_in, waiting->operation, arguments, REFUSED_ACROSS);
    }
    held = broken ? NULL : hold_staged_answers(connection, waiting, status);
    if (engine_record_answered(connection->engine, connection, waiting->container, waiting->shape,
                               waiting->operation, arguments, held, status) != WEIVEL_STATUS_OK) {
        release_unhanded(connection->engine, held, engine_held_answer_count(waiting->shape, waiting->operation));
    }
    weivel_standard_memory_release(held);
    release_blocks(waiting);
    engine_free_decoded_answers(waiting->shape, waiting->operation, waiting->container->answers);
    engine_run_free(waiting->container);
    count_call_out(connection, (int)waiting->blocking);
    free_waiting(waiting);
}

static void settle(engine_connection *connection, engine_waiting *waiting, uint32_t status, uint32_t broken) {
    if (waiting->staged) {
        settle_staged(connection, waiting, status, broken);
    } else {
        wake(waiting, status, broken);
    }
}

static engine_stand_in *stand_in_of(engine *engine, uint64_t reference) {
    const void *definition = NULL;
    engine_stand_in *stand_in = NULL;
    if (engine_stand_in_call_api((weivel_standard_wire_engine *)(void *)engine, reference, &definition) !=
            WEIVEL_STANDARD_WIRE_ENGINE_DONE ||
        !engine_stand_in_owns(engine, definition, &stand_in)) {
        return NULL;
    }
    return stand_in;
}

void engine_release_received_answer(engine *engine, uint64_t answered_by, size_t release, const void *key) {
    engine_stand_in *stand_in = stand_in_of(engine, answered_by);
    engine_connection *connection = stand_in == NULL ? NULL : engine_stand_in_connection(stand_in);
    if (connection == NULL) {
        return;
    }
    release_held(stand_in, connection, release, (void *)(uintptr_t)key);
    engine_connection_release(connection);
}

engine_outcome engine_release_received_definition(engine *engine, uint64_t reference) {
    engine_stand_in *stand_in = stand_in_of(engine, reference);
    engine_connection *connection;
    if (stand_in == NULL || stand_in->backend != BACKEND_DEFINITION) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    connection = engine_stand_in_connection(stand_in);
    if (connection == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    engine_release_attached(connection, reference);
    engine_connection_release(connection);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

static int is_release(const engine_shape *shape, uint32_t operation) {
    return shape->description->operations[operation].returns == (uint32_t)WEIVEL_STANDARD_DESCRIBED_NOTHING;
}

/** Decodes a binding's staged inputs into a run's arguments; answers the outcome a refused decode is. */
engine_outcome engine_stage_inputs(engine *engine, engine_run *run, const weivel_standard_wire_engine_area *area) {
    engine_staging staging;
    weivel_status status;
    size_t length;
    if (!engine_area_in_length(area, &length)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    engine_staging_begin(&staging, engine, NULL);
    status = wire_staged_decode(run->shape->wire, run->operation, WEIVEL_STANDARD_WIRE_INPUTS, area->in, length,
                                run->arguments, &staging.handles, &staging.staged,
                                &engine->limits, run->storages, NULL);
    if (status == WEIVEL_STATUS_OUT_OF_MEMORY) {
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    return status == WEIVEL_STATUS_OK ? WEIVEL_STANDARD_WIRE_ENGINE_DONE : WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
}

engine_outcome engine_staged_call(engine *engine, weivel_standard_wire_engine_area *area, uint64_t target,
                                  uint32_t operation, uint64_t within, uint64_t *call) {
    engine_stand_in *stand_in = stand_in_of(engine, target);
    engine_connection *connection;
    engine_waiting *waiting = NULL;
    engine_run *container;
    engine_outcome outcome;
    weivel_status status;
    if (stand_in == NULL || operation >= stand_in->shape->operation_count || is_release(stand_in->shape, operation)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    connection = engine_stand_in_connection(stand_in);
    if (connection == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    container = engine_run_prepare_recorded(engine, stand_in->shape, operation);
    if (container == NULL) {
        engine_connection_release(connection);
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    outcome = engine_stage_inputs(engine, container, area);
    if (outcome != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        engine_run_free(container);
        engine_connection_release(connection);
        return outcome;
    }
    *call = container->id;
    status = send_across(stand_in, connection, operation, container->arguments, container,
                         cause_of_staged_call(engine, within), &waiting);
    if (waiting == NULL) {
        engine_record_answered(engine, NULL, container, stand_in->shape, operation, container->arguments, NULL,
                               status);
        engine_run_free(container);
    }
    engine_connection_release(connection);
    return status == WEIVEL_STATUS_OUT_OF_MEMORY ? WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY
                                                 : WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/** The release operation of a handle of `type`: one input, the handle, and no answer. */
static size_t release_of_handle(const engine_shape *shape, const char *type) {
    size_t operation;
    for (operation = 0; operation < shape->operation_count; operation++) {
        const weivel_standard_described_operation *described = &shape->description->operations[operation];
        if (described->returns == (uint32_t)WEIVEL_STANDARD_DESCRIBED_NOTHING && described->parameter_count == 2 &&
            described->parameters[1].kind == (uint32_t)WEIVEL_STANDARD_DESCRIBED_HANDLE &&
            described->parameters[1].type != NULL && strcmp(described->parameters[1].type, type) == 0) {
            return operation;
        }
    }
    return SIZE_MAX;
}

engine_outcome engine_release_received_handle(engine *engine, uint64_t target, uint64_t reference, const char *type) {
    engine_stand_in *stand_in = stand_in_of(engine, target);
    engine_connection *connection;
    size_t release;
    int released;
    if (stand_in == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    release = release_of_handle(stand_in->shape, type);
    connection = engine_stand_in_connection(stand_in);
    if (connection == NULL || release == SIZE_MAX) {
        engine_connection_release(connection);
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    released = release_handle(stand_in, connection, release, NULL, reference);
    engine_connection_release(connection);
    return released ? WEIVEL_STANDARD_WIRE_ENGINE_DONE : WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
}
