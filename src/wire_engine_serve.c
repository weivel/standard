#include "wire_engine_internal.h"

#include "allocation.h"
#include "wire_bytes.h"

#include <string.h>

/**
 * @file
 * Serving: the frames that reach this side's providers and definitions, each call decoded on the feeder in wire order
 * and made on a pool thread (`submit`, then `run`), or a non-blocking one on the feeding thread once its feed returned
 * where the binding takes FED runs, its answer encoded and sent by combining, and every answer
 * released at once through its provider unless an id keeps it.
 */

static const char WITHDRAWN_REFUSAL[] = "the provider no longer provides the capability";
static const char NOT_HELD_REFUSAL[] = "the definition this program handed across is no longer held";
static const char CAP_REFUSAL[] = "too many calls are in flight into this program";
static const char POOL_REFUSAL[] = "this program's threads are all in use";
static const char ENDED_REFUSAL[] = "the connection ended before the call was served";
static const char LOOP_REFUSAL[] = "the program's thread is waiting on the call that made it";

engine_outcome engine_read_withdrawn(engine_connection *connection, const uint8_t *payload, size_t length);

static void run_release(engine_run *run);
static void give_back_handles(engine_run *run);
static void finish_run(engine_run *run);
static void record_host_release(engine_run *run, size_t release, void *released);

/* Runs. */

static void serving_unlink(engine_run *run) {
    engine_connection *connection = run->connection;
    engine_run **link;
    weivel_standard_lock_acquire(connection->lock);
    for (link = &connection->serving_runs; *link != NULL; link = &(*link)->serving_next) {
        if (*link == run) {
            *link = run->serving_next;
            break;
        }
    }
    weivel_standard_lock_release(connection->lock);
    run->serving = 0;
}

void engine_run_free(engine_run *run) {
    if (run == NULL) {
        return;
    }
    if (run->serving) {
        serving_unlink(run);
    }
    give_back_handles(run);
    engine_run_discard(run);
}

void engine_run_discard(engine_run *run) {
    size_t at;
    if (run->serving) {
        serving_unlink(run);
    }
    weivel_standard_memory_release(run->held_handles);
    for (at = 0; at < run->block_count; at++) {
        weivel_standard_memory_release(run->blocks[at]);
    }
    weivel_standard_memory_release(run->blocks);
    for (at = 0; run->storages != NULL && run->shape != NULL &&
                 at + 1 < run->shape->description->operations[run->operation].parameter_count;
         at++) {
        weivel_standard_wire_storage_release(run->storages[at]);
    }
    if (run->answers != NULL && run->shape != NULL) {
        engine_free_answers(run->shape, run->operation, run->answers);
    }
    for (at = 0; run->answer_storages != NULL && at + 1 < run->shape->description->operations[run->operation].parameter_count;
         at++) {
        weivel_standard_wire_storage_release(run->answer_storages[at]);
    }
    weivel_standard_memory_release(run->answer_storages);
    weivel_standard_memory_release(run->storages);
    weivel_standard_memory_release(run->answers);
    weivel_standard_memory_release(run->arguments);
    weivel_standard_memory_release(run->variables);
    weivel_standard_memory_release(run->received);
    weivel_standard_memory_release(run->handed);
    weivel_standard_memory_release(run->spare);
    if (run->ended != NULL) {
        engine_entry_free(run->ended);
    }
    engine_connection_release(run->connection);
    weivel_standard_memory_release(run);
}

static void store_run(engine *engine, engine_run *run) {
    weivel_standard_lock_acquire(engine->runs_lock);
    run->next = engine->runs;
    engine->runs = run;
    weivel_standard_lock_release(engine->runs_lock);
}

static int is_host_provider(const engine_provider *provider) {
    return provider != NULL && provider->serving != (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE;
}

/** 1 for a call a HOST or HOST_NATIVE provider answers through `answer`, never through `run`. */
static int is_host_run(const engine_run *run) {
    return (run->kind == RUN_SERVE || run->kind == RUN_CANCEL) && is_host_provider(run->provider);
}

/**
 * Takes a run `run` (host 0) or the engine itself (host 1) may take, or, for `answer` (host 2), one whose SERVE record
 * is queued; any other is left where it is.
 */
static engine_run *take_run_of(engine *engine, uint64_t id, int host) {
    engine_run **link;
    engine_run *run = NULL;
    weivel_standard_lock_acquire(engine->runs_lock);
    for (link = &engine->runs; *link != NULL; link = &(*link)->next) {
        if ((*link)->id == id && is_host_run(*link) == (host != 0) && (host != 2 || (*link)->answerable)) {
            run = *link;
            *link = run->next;
            break;
        }
    }
    weivel_standard_lock_release(engine->runs_lock);
    return run;
}

engine_run *engine_take_run(engine *engine, uint64_t id) {
    return take_run_of(engine, id, 0);
}

engine_outcome engine_enter_serve_call(weivel_standard_wire_engine *handle, uint64_t call, uint64_t *previous) {
    engine *engine = ENGINE_OF(handle);
    uint64_t cause;
    if (engine == NULL || previous == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    *previous = engine_thread_cause();
    cause = call != 0 ? engine_cause_of_serve(engine, call) : 0;
    if (cause == 0) {
        return WEIVEL_STANDARD_WIRE_ENGINE_NONE;
    }
    engine_set_thread_cause(cause);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

engine_outcome engine_leave_serve_call(weivel_standard_wire_engine *handle, uint64_t previous) {
    if (ENGINE_OF(handle) == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    engine_set_thread_cause(previous);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

uint64_t engine_cause_of_serve(engine *engine, uint64_t call) {
    const engine_run *run;
    uint64_t cause = 0;
    weivel_standard_lock_acquire(engine->runs_lock);
    for (run = engine->runs; run != NULL; run = run->next) {
        if (run->id == call && is_host_run(run)) {
            cause = run->cause;
            break;
        }
    }
    weivel_standard_lock_release(engine->runs_lock);
    return cause;
}

/** Hands a run to the pool with `flags` beside its own; answers 0 at the pool's ceiling, the run then taken back. */
static int submit_run_flagged(engine *engine, engine_run *run, uint32_t flags) {
    flags |= run->blocking;
    if (run->kind == RUN_RELEASE) {
        flags |= WEIVEL_STANDARD_WIRE_ENGINE_SUBMIT_RELEASE;
    }
    store_run(engine, run);
    if (engine->submit(engine->submit_context, run->id, flags)) {
        return 1;
    }
    engine_take_run(engine, run->id);
    return 0;
}

static int submit_run(engine *engine, engine_run *run) {
    return submit_run_flagged(engine, run, 0);
}

/** A non-blocking call the feeder read, which the binding may make on the feeding thread. */
static uint32_t fed_flags(const engine_run *run) {
    return !run->blocking ? WEIVEL_STANDARD_WIRE_ENGINE_SUBMIT_FED : 0u;
}

/** Releases are never refused: one the pool cannot take now waits for the next run to end. */
static void submit_release(engine *engine, engine_run *run) {
    if (submit_run(engine, run)) {
        return;
    }
    weivel_standard_lock_acquire(engine->runs_lock);
    run->next = engine->deferred_releases;
    engine->deferred_releases = run;
    weivel_standard_lock_release(engine->runs_lock);
}

void engine_resubmit_releases(engine *engine) {
    engine_run *deferred;
    weivel_standard_lock_acquire(engine->runs_lock);
    deferred = engine->deferred_releases;
    engine->deferred_releases = NULL;
    weivel_standard_lock_release(engine->runs_lock);
    while (deferred != NULL) {
        engine_run *run = deferred;
        deferred = run->next;
        run->next = NULL;
        submit_release(engine, run);
    }
}

/* Served counts and caps (9.7). */

static uint32_t *served_of(engine_connection *connection, int blocking) {
    engine *engine = connection->engine;
    if (connection->export != NULL) {
        return blocking ? &connection->export->served_blocking : &connection->export->served_nonblocking;
    }
    return blocking ? &engine->import_served_blocking : &engine->import_served_nonblocking;
}

/** Counts a served call in, unless it is past a cap; a nested call counts against none. */
static int count_served_in(engine_connection *connection, int blocking, int nested) {
    engine *engine = connection->engine;
    uint32_t *wide = served_of(connection, blocking);
    uint32_t *narrow = blocking ? &connection->served_blocking : &connection->served_nonblocking;
    uint32_t wide_cap = blocking ? engine->bounds.blocking_per_export : engine->bounds.nonblocking_per_export;
    uint32_t narrow_cap =
        blocking ? engine->bounds.blocking_per_connection : engine->bounds.nonblocking_per_connection;
    int counted = 1;
    weivel_standard_lock_acquire(engine->counts);
    if (!nested && (*wide >= wide_cap || *narrow >= narrow_cap)) {
        counted = 0;
    } else {
        (*wide)++;
        (*narrow)++;
    }
    weivel_standard_lock_release(engine->counts);
    return counted;
}

/**
 * Counts a call this side refuses unserved against its connection alone, unless past the connection's cap: the
 * export's cap counts other connections' calls too, which this one's peer cannot know of.
 */
static int count_refused_in(engine_connection *connection, int blocking, int nested) {
    engine *engine = connection->engine;
    uint32_t *held = blocking ? &connection->served_blocking : &connection->served_nonblocking;
    uint32_t cap = blocking ? engine->bounds.blocking_per_connection : engine->bounds.nonblocking_per_connection;
    int counted;
    weivel_standard_lock_acquire(engine->counts);
    counted = nested || *held < cap;
    *held += (uint32_t)counted;
    weivel_standard_lock_release(engine->counts);
    return counted;
}

void engine_count_served_out(engine_connection *connection, uint32_t served) {
    engine *engine = connection->engine;
    int blocking = served == SERVED_BLOCKING || served == REFUSED_BLOCKING;
    weivel_standard_lock_acquire(engine->counts);
    if (served == SERVED_BLOCKING || served == SERVED_NONBLOCKING) {
        (*served_of(connection, blocking))--;
    }
    if (blocking) {
        connection->served_blocking--;
    } else {
        connection->served_nonblocking--;
    }
    weivel_standard_lock_release(engine->counts);
}

/** 1 when `cause` is the cause of a call this side has in flight on the connection: the call is nested in it. */
static int is_nested(engine_connection *connection, uint64_t cause) {
    engine_waiting *waiting;
    int nested = 0;
    weivel_standard_lock_acquire(connection->lock);
    for (waiting = connection->waiting; waiting != NULL && !nested; waiting = waiting->next) {
        nested = waiting->cause == cause;
    }
    weivel_standard_lock_release(connection->lock);
    return nested;
}

/* Answers this side makes itself. */

/** An ANSWER refusing a call, with the refusal filled with `detail` when the operation takes one. */
static void begin_refusal(weivel_standard_wire_buffer *frame, engine_connection *connection, engine_shape *shape,
                          size_t operation, uint64_t call, const char *detail, uint32_t status) {
    engine_frame_begin(frame, WEIVEL_STANDARD_WIRE_ANSWER, call, (uint32_t)operation, status);
    if (status == WEIVEL_STATUS_REFUSED && shape != NULL && engine_takes_refusal(shape, operation)) {
        const weivel_standard_described_operation *described = &shape->description->operations[operation];
        size_t count = described->parameter_count - 1;
        void *refusal = engine_empty_answer(shape, &described->parameters[count]);
        void **arguments = weivel_standard_memory_allocate_zeroed(count, sizeof(void *));
        if (refusal != NULL && arguments != NULL && frame->bytes != NULL) {
            engine_fill_refusal(shape, operation, refusal, detail);
            arguments[count - 1] = &refusal;
            weivel_standard_wire_encode(shape->wire, operation, WEIVEL_STANDARD_WIRE_REFUSAL, arguments, NULL,
                                        &connection->engine->limits, frame, NULL);
        }
        weivel_standard_memory_release(arguments);
        weivel_standard_memory_release(refusal);
    }
}

/** Refuses a call counted in, whose place, `served`, the refusal holds until it is written. */
static void refuse_in_its_place(engine_connection *connection, engine_shape *shape, size_t operation, uint64_t call,
                                const char *detail, uint32_t status, uint32_t served) {
    weivel_standard_wire_buffer frame;
    begin_refusal(&frame, connection, shape, operation, call, detail, status);
    engine_send_answer(connection, &frame, served);
}

static uint32_t served_kind_of(const engine_run *run) {
    return run->blocking ? SERVED_BLOCKING : SERVED_NONBLOCKING;
}

/** Refuses a call past its connection's cap, by one of the feed-made frames past whose bound the connection ends. */
static void refuse_past_the_cap(engine_connection *connection, engine_shape *shape, size_t operation, uint64_t call,
                                const char *detail, uint32_t status) {
    weivel_standard_wire_buffer frame;
    begin_refusal(&frame, connection, shape, operation, call, detail, status);
    engine_send(connection, &frame, FRAME_OF_FEED);
}

/**
 * Refuses a call the feeder read and will not serve.
 *
 * @implNote It takes a place among its connection's served calls while there is one, so a peer keeping to its caps
 * never reaches the bound of feed-made frames, however many of its calls are refused in one read.
 */
static void refuse_read_call(engine_connection *connection, engine_shape *shape, size_t operation, uint64_t call,
                             const char *detail, uint32_t status, int nested) {
    int blocking = shape != NULL && engine_is_blocking(shape, operation);
    if (count_refused_in(connection, blocking, nested)) {
        refuse_in_its_place(connection, shape, operation, call, detail, status,
                            blocking ? REFUSED_BLOCKING : REFUSED_NONBLOCKING);
    } else {
        refuse_past_the_cap(connection, shape, operation, call, detail, status);
    }
}

/* Decoding a call's inputs into a run. */

static int is_answered(const weivel_standard_described_parameter *parameter) {
    return parameter->role == (uint32_t)WEIVEL_STANDARD_DESCRIBED_ANSWER || parameter->role == (uint32_t)WEIVEL_STANDARD_DESCRIBED_REFUSAL;
}

/** Gives the run a variable per parameter, and an empty place for each answer and the refusal. */
static int prepare_variables(engine_run *run) {
    const weivel_standard_described_operation *operation = &run->shape->description->operations[run->operation];
    size_t count = operation->parameter_count - 1;
    size_t at;
    size_t slots = count == 0 ? 1 : count;
    run->variables = weivel_standard_memory_allocate_zeroed(slots, sizeof *run->variables);
    run->arguments = weivel_standard_memory_allocate_zeroed(slots, sizeof *run->arguments);
    run->answers = weivel_standard_memory_allocate_zeroed(slots, sizeof *run->answers);
    run->storages = weivel_standard_memory_allocate_zeroed(slots, sizeof *run->storages);
    if (run->variables == NULL || run->arguments == NULL || run->answers == NULL || run->storages == NULL) {
        return 0;
    }
    for (at = 0; at < count; at++) {
        const weivel_standard_described_parameter *parameter = &operation->parameters[at + 1];
        run->arguments[at] = &run->variables[at];
        if (is_answered(parameter)) {
            run->answers[at] = engine_empty_answer(run->shape, parameter);
            if (run->answers[at] == NULL) {
                return 0;
            }
            memcpy(&run->variables[at], &run->answers[at], sizeof(void *));
        }
    }
    return 1;
}

static int keep_received(engine_run *run, const engine_crossing *crossing) {
    if (crossing->count == 0) {
        return 1;
    }
    run->received = weivel_standard_memory_allocate(crossing->count * sizeof *run->received);
    if (run->received == NULL) {
        return 0;
    }
    memcpy(run->received, crossing->ids, crossing->count * sizeof *run->received);
    run->received_count = crossing->count;
    return 1;
}

/** The run takes over the handles its inputs named, decoded whole or not, and gives them back when it ends. */
static void keep_handles(engine_run *run, engine_crossing *crossing) {
    run->held_handles = crossing->handles;
    run->held_handle_count = crossing->handle_count;
    crossing->handles = NULL;
    crossing->handle_count = 0;
}

/** Decodes the inputs on the feeder, so every id they carry is resolved in wire order (S2). */
static weivel_status decode_inputs(engine_run *run, const uint8_t *payload, size_t length) {
    engine_crossing crossing;
    weivel_standard_wire_handles handles;
    weivel_status status;
    engine_crossing_begin(&crossing, run->connection, run->shape, WEIVEL_STANDARD_WIRE_INPUTS, run->operation,
                          run->call, run->target);
    handles = engine_handles_for(&crossing);
    status = weivel_standard_wire_decode(run->shape->wire, run->operation, WEIVEL_STANDARD_WIRE_INPUTS, payload,
                                         length, run->arguments, &handles, &run->connection->engine->limits,
                                         run->storages, NULL);
    keep_handles(run, &crossing);
    if (status != WEIVEL_STATUS_OK) {
        engine_end_holdings_of_call(run->connection, run->call, crossing.ids, crossing.count, 0);
    } else if (!keep_received(run, &crossing)) {
        engine_end_holdings_of_call(run->connection, run->call, crossing.ids, crossing.count, 0);
        status = WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    engine_crossing_free(&crossing);
    return status;
}

/** What a CALL or a DEFINITION_CALL names: its provider or definition entry, and its shape. */
typedef struct call_target {
    engine_provider *provider;
    engine_entry *entry;
    engine_shape *shape;
    const void *definition;
    uint64_t target;
    int withdrawn;
} call_target;

static engine_outcome target_of_entry_index(engine_connection *connection, uint32_t index, call_target *target) {
    int withdrawn_here;
    weivel_standard_lock_acquire(connection->lock);
    if (index >= connection->listed_count) {
        weivel_standard_lock_release(connection->lock);
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    target->provider = connection->listed[index];
    withdrawn_here = connection->listed_withdrawn[index] != 0;
    weivel_standard_lock_release(connection->lock);
    weivel_standard_lock_acquire(connection->engine->counts);
    target->withdrawn = withdrawn_here || target->provider->withdrawn;
    weivel_standard_lock_release(connection->engine->counts);
    target->shape = target->provider->contract->shape;
    target->definition = target->provider->definition;
    target->target = target->provider->id;
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/**
 * 1 once the binding released the handle of every call still holding this lent definition: calls into it are refused
 * only then, never while another lending call holds it. The caller holds the connection's lock.
 */
static int refused_by_release_locked(const engine_entry *entry) {
    const engine_holding *holding;
    if (entry->holdings == NULL) {
        return 0;
    }
    for (holding = entry->holdings; holding != NULL; holding = holding->next) {
        if (!holding->refused) {
            return 0;
        }
    }
    return 1;
}

/**
 * The entry a DEFINITION_CALL names; a definition the binding adopted is served by its HOST provider, and one whose
 * adoption was released is withdrawn.
 */
static void target_of_definition(engine_connection *connection, uint64_t id, call_target *target) {
    engine_entry *entry;
    engine_stand_in *adopted = NULL;
    weivel_standard_lock_acquire(connection->lock);
    entry = engine_entry_find(connection, id);
    if (entry != NULL && entry->thing == THING_DEFINITION && !refused_by_release_locked(entry)) {
        entry->calls++;
        target->entry = entry;
        target->shape = entry->shape;
        target->definition = entry->pointer;
        target->target = ENGINE_ENTRY_TARGET(entry->id);
    }
    weivel_standard_lock_release(connection->lock);
    if (target->entry != NULL && engine_stand_in_owns(connection->engine, target->definition, &adopted) &&
        adopted->backend == BACKEND_HOST) {
        target->provider = adopted->host;
        weivel_standard_lock_acquire(connection->engine->counts);
        target->withdrawn = adopted->held == 0;
        weivel_standard_lock_release(connection->engine->counts);
    }
}

/** Counts a call out of a definition entry, freeing it once its count is 0 and no call is in flight. */
void engine_entry_call_returned(engine_connection *connection, engine_entry *entry) {
    int freed = 0;
    uint64_t id = entry->id;
    weivel_standard_lock_acquire(connection->lock);
    entry->calls--;
    if (entry->calls == 0 && entry->count == 0) {
        engine_entry_unlink(connection, entry);
        freed = 1;
    }
    weivel_standard_lock_release(connection->lock);
    weivel_standard_lock_wake_waiters(connection->lock);
    if (freed) {
        engine_entry_free(entry);
        engine_release_attached(connection, ENGINE_ENTRY_TARGET(id));
    }
}

static int operation_is_callable(const engine_shape *shape, uint32_t operation) {
    return operation < shape->operation_count && weivel_standard_wire_operation_crosses(shape->wire, operation) &&
           shape->description->operations[operation].returns == (uint32_t)WEIVEL_STANDARD_DESCRIBED_STATUS;
}

static engine_run *new_run(engine_connection *connection, const call_target *target, uint32_t operation,
                           uint64_t call, uint64_t cause, int nested) {
    engine_run *run = weivel_standard_memory_allocate_zeroed(1, sizeof *run);
    if (run == NULL) {
        return NULL;
    }
    run->id = engine_next_id(connection->engine);
    run->kind = RUN_SERVE;
    run->connection = connection;
    engine_connection_retain(connection);
    run->provider = target->provider;
    run->shape = target->shape;
    run->definition = target->definition;
    run->operation = operation;
    run->call = call;
    run->cause = cause;
    run->nested = (uint32_t)nested;
    run->target = target->target;
    run->blocking = (uint32_t)engine_is_blocking(target->shape, operation);
    return run;
}

/**
 * Counts a served call in and links it on `serving_runs` under the one lock a drop takes the cancels with, so a drop
 * sees it counted and linked or neither; 0, nothing counted, once the connection ended, so no call is served and no
 * cancel queued after the drop took its cancels and may have reported CANCELS_RAN.
 */
static int count_run_in(engine_connection *connection, engine_run *run, call_target *target) {
    int counts;
    run->ended = NULL;
    weivel_standard_lock_acquire(connection->lock);
    counts = connection->state != STATE_ENDED;
    if (counts) {
        connection->runs_in_flight++;
        if (target->provider != NULL) {
            engine_provider_count(connection->engine, target->provider, 1);
        }
        run->serving_next = connection->serving_runs;
        connection->serving_runs = run;
        run->serving = 1;
    }
    weivel_standard_lock_release(connection->lock);
    return counts;
}

static void undo_target(engine_connection *connection, call_target *target) {
    if (target->entry != NULL) {
        engine_entry_call_returned(connection, target->entry);
    }
}

/** Answers a call counted in and never made, undoing every count it took once no drop can cancel it. */
static void refuse_counted_run(engine_connection *connection, engine_run *run, call_target *target, const char *detail,
                               uint32_t status) {
    if (run->serving) {
        serving_unlink(run);
    }
    engine_end_holdings_of_call(connection, run->call, run->received, run->received_count, 0);
    refuse_in_its_place(connection, target->shape, run->operation, run->call, detail, status, served_kind_of(run));
    if (target->provider != NULL) {
        engine_provider_count(connection->engine, target->provider, -1);
    }
    engine_run_free(run);
    undo_target(connection, target);
    engine_run_returned(connection);
}

/** 1 when a marked thread waits on the call `cause` names, so only it could run a call nested in it (spec 10.7). */
static int loop_waits_on(engine *engine, uint64_t cause) {
    const engine_loop_wait *wait;
    int waits = 0;
    if (cause == 0) {
        return 0;
    }
    weivel_standard_lock_acquire(engine->counts);
    for (wait = engine->loop_waits; wait != NULL && !waits; wait = wait->next) {
        waits = wait->cause == cause;
    }
    weivel_standard_lock_release(engine->counts);
    return waits;
}

static int is_native(const engine_run *run) {
    return run->provider->serving == (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST_NATIVE;
}

/** The SERVE record of a call a HOST or HOST_NATIVE provider answers, unqueued; NULL when its inputs cannot stage. */
static engine_record *stage_serve(engine_connection *connection, engine_run *run) {
    engine *engine = connection->engine;
    weivel_standard_wire_buffer buffer;
    engine_staging staging;
    engine_record *record = NULL;
    engine_record_begin(&buffer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_SERVE);
    engine_put_u64(&buffer, run->id);
    engine_put_u64(&buffer, run->provider->token);
    engine_put_u32(&buffer, run->provider->capability_index);
    engine_put_u32(&buffer, (uint32_t)run->operation);
    engine_put_u32(&buffer, run->blocking);
    engine_put_u64(&buffer, is_native(run) ? (uint64_t)(uintptr_t)run->arguments : 0);
    engine_staging_begin(&staging, engine, connection);
    if (buffer.bytes != NULL &&
        (is_native(run) ||
         wire_staged_encode(run->shape->wire, run->operation, WEIVEL_STANDARD_WIRE_INPUTS, (void *const *)run->arguments,
                            &staging.handles, &staging.staged, &engine->limits, &buffer, NULL) == WEIVEL_STATUS_OK)) {
        wire_put_u32(buffer.bytes + 4, (uint32_t)buffer.length);
        record = engine_record_make(connection, buffer.bytes, buffer.length);
    }
    weivel_standard_wire_buffer_release(&buffer);
    if (record == NULL) {
        engine_staging_discard(&staging);
        return NULL;
    }
    record->made = engine_staging_take(&staging, &record->made_count);
    return record;
}

/** 1 while no release of the binding refuses calls into the entry a run calls; the caller holds the connection lock. */
static int target_still_served_locked(engine_connection *connection, const engine_run *run) {
    const engine_entry *entry;
    if (run->entry == 0) {
        return 1;
    }
    entry = engine_entry_find(connection, run->entry);
    return entry == NULL || !refused_by_release_locked(entry);
}

/**
 * Queues a stored run's SERVE record, the run answerable from then on: the refusal check and the queueing are one
 * step under the connection's lock, which a release refusing calls into lent definitions takes too. 0 when refused.
 */
static int queue_serve(engine_connection *connection, engine_run *run, engine_record *record) {
    engine *engine = connection->engine;
    int queued = 0;
    int wakes = 0;
    weivel_standard_lock_acquire(connection->lock);
    if (target_still_served_locked(connection, run)) {
        weivel_standard_lock_acquire(engine->runs_lock);
        run->answerable = 1;
        weivel_standard_lock_release(engine->runs_lock);
        wakes = engine_record_link(engine, record);
        queued = 1;
    }
    weivel_standard_lock_release(connection->lock);
    if (wakes) {
        engine_wake(engine);
    }
    return queued;
}

/** Drops a SERVE record that was never queued, undoing what staging it handed. */
static void drop_serve(engine *engine, engine_record *record) {
    engine_references_undo(engine, record->made, record->made_count);
    weivel_standard_memory_release(record->made);
    weivel_standard_memory_release(record);
}

/** Hands a call to the binding as a SERVE record, which it answers with `answer`; the run waits among the runs. */
static void serve_on_host(engine_connection *connection, engine_run *run, call_target *target) {
    engine_record *record;
    if (loop_waits_on(connection->engine, run->cause)) {
        refuse_counted_run(connection, run, target, LOOP_REFUSAL, WEIVEL_STATUS_REFUSED);
        return;
    }
    record = stage_serve(connection, run);
    if (record == NULL) {
        refuse_counted_run(connection, run, target, "", WEIVEL_STATUS_MALFORMED);
        return;
    }
    if (record->made_count > 0) {
        run->handed = weivel_standard_memory_allocate(record->made_count * sizeof *run->handed);
        if (run->handed == NULL) {
            drop_serve(connection->engine, record);
            refuse_counted_run(connection, run, target, "", WEIVEL_STATUS_OUT_OF_MEMORY);
            return;
        }
        memcpy(run->handed, record->made, record->made_count * sizeof *run->handed);
        run->handed_count = record->made_count;
    }
    store_run(connection->engine, run);
    if (engine_pause_at != NULL) {
        engine_pause_at(connection->engine, ENGINE_PAUSE_SERVE_STORED);
    }
    if (!queue_serve(connection, run, record)) {
        take_run_of(connection->engine, run->id, 1);
        drop_serve(connection->engine, record);
        refuse_counted_run(connection, run, target, NOT_HELD_REFUSAL, WEIVEL_STATUS_REFUSED);
    }
}

/* The binding's release of a handle whose call lent definitions. */

static int lists_entry(const uint64_t *lent, size_t lent_count, uint64_t id) {
    size_t at;
    for (at = 0; at < lent_count; at++) {
        if (lent[at] == id) {
            return 1;
        }
    }
    return 0;
}

/**
 * Marks the holdings the lending call keeps of each lent definition refused, answering in `refused` the entries now
 * refused outright, every holding of them refused; one another lending call still holds is not among them.
 */
static size_t refuse_calls_into_lent(engine_connection *connection, uint64_t lending_call, const uint64_t *lent,
                                     size_t lent_count, uint64_t *refused) {
    size_t at;
    size_t count = 0;
    weivel_standard_lock_acquire(connection->lock);
    for (at = 0; at < lent_count; at++) {
        engine_entry *entry = engine_entry_find(connection, lent[at]);
        engine_holding *holding;
        if (entry == NULL || entry->thing != THING_DEFINITION) {
            continue;
        }
        for (holding = entry->holdings; holding != NULL; holding = holding->next) {
            if (holding->call == lending_call) {
                holding->refused = 1;
            }
        }
        if (refused_by_release_locked(entry)) {
            refused[count++] = lent[at];
        }
    }
    weivel_standard_lock_release(connection->lock);
    return count;
}

/** The ids of the stored runs of `connection` a SERVE record handed or will hand to the binding, into `lent`. */
static size_t runs_into_lent(engine_connection *connection, const uint64_t *lent, size_t lent_count, uint64_t **ids) {
    engine *engine = connection->engine;
    const engine_run *run;
    size_t count = 0;
    size_t capacity = 0;
    *ids = NULL;
    weivel_standard_lock_acquire(engine->runs_lock);
    for (run = engine->runs; run != NULL; run = run->next) {
        if (run->connection == connection && is_host_run(run) && lists_entry(lent, lent_count, run->entry)) {
            capacity++;
        }
    }
    if (capacity > 0) {
        *ids = weivel_standard_memory_allocate(capacity * sizeof **ids);
    }
    for (run = engine->runs; run != NULL && *ids != NULL; run = run->next) {
        if (run->connection == connection && is_host_run(run) && lists_entry(lent, lent_count, run->entry)) {
            (*ids)[count++] = run->id;
        }
    }
    weivel_standard_lock_release(engine->runs_lock);
    return count;
}

static int is_serve_of(const engine_record *record, const uint64_t *ids, size_t count) {
    return record->length >= 16 && wire_get_u32(record->bytes) == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_SERVE &&
           lists_entry(ids, count, wire_get_u64(record->bytes + 8));
}

/** Takes the queued SERVE records of the runs `ids` out of the record queue, answering them as a list. */
static engine_record *unqueue_serves(engine *engine, engine_connection *connection, const uint64_t *ids, size_t count) {
    engine_record **link;
    engine_record *previous = NULL;
    engine_record *taken = NULL;
    weivel_standard_lock_acquire(engine->queue);
    for (link = &engine->records; *link != NULL;) {
        engine_record *record = *link;
        if (record->owner == connection && is_serve_of(record, ids, count)) {
            *link = record->next;
            record->next = taken;
            taken = record;
            engine->record_count--;
            connection->records--;
        } else {
            previous = record;
            link = &record->next;
        }
    }
    engine->records_tail = previous;
    weivel_standard_lock_release(engine->queue);
    return taken;
}

/** Refuses a run whose SERVE record was taken back unhanded; a cancel's is let go, as no one awaits its answer. */
static void refuse_unqueued_run(engine_connection *connection, uint64_t id) {
    engine_run *run = take_run_of(connection->engine, id, 1);
    call_target target;
    if (run == NULL) {
        return;
    }
    if (run->kind == RUN_CANCEL) {
        finish_run(run);
        return;
    }
    memset(&target, 0, sizeof target);
    target.provider = run->provider;
    target.shape = run->shape;
    weivel_standard_lock_acquire(connection->lock);
    target.entry = engine_entry_find(connection, run->entry);
    weivel_standard_lock_release(connection->lock);
    refuse_counted_run(connection, run, &target, NOT_HELD_REFUSAL, WEIVEL_STATUS_REFUSED);
}

void engine_refuse_serves_lent_to(engine_connection *connection, uint64_t lending_call, const uint64_t *lent,
                                  size_t lent_count) {
    uint64_t *ids = NULL;
    uint64_t *refused;
    size_t refused_count;
    size_t count;
    engine_record *taken;
    if (lending_call == 0 || lent_count == 0) {
        return;
    }
    refused = weivel_standard_memory_allocate(lent_count * sizeof *refused);
    if (refused == NULL) {
        return;
    }
    refused_count = refuse_calls_into_lent(connection, lending_call, lent, lent_count, refused);
    count = refused_count == 0 ? 0 : runs_into_lent(connection, refused, refused_count, &ids);
    taken = count == 0 ? NULL : unqueue_serves(connection->engine, connection, ids, count);
    while (taken != NULL) {
        engine_record *record = taken;
        taken = record->next;
        refuse_unqueued_run(connection, wire_get_u64(record->bytes + 8));
        engine_resume_if_drained(connection->engine, connection);
        engine_connection_release(connection);
        drop_serve(connection->engine, record);
    }
    weivel_standard_memory_release(ids);
    weivel_standard_memory_release(refused);
}

engine_outcome engine_read_call(engine_connection *connection, const weivel_standard_wire_header *header,
                                const uint8_t *payload, size_t length, int into_definition) {
    call_target target;
    uint64_t cause;
    size_t prefix = into_definition ? 16 : 12;
    engine_run *run;
    int nested;
    weivel_status status;
    memset(&target, 0, sizeof target);
    if (length < prefix || header->call == 0) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    cause = wire_get_u64(payload + prefix - 8);
    if (into_definition) {
        target_of_definition(connection, wire_get_u64(payload), &target);
        if (target.entry == NULL) {
            refuse_read_call(connection, NULL, header->operation, header->call, NOT_HELD_REFUSAL,
                             WEIVEL_STATUS_REFUSED, is_nested(connection, cause));
            return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
        }
    } else if (connection->export == NULL ||
               target_of_entry_index(connection, wire_get_u32(payload), &target) != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    if (!operation_is_callable(target.shape, header->operation)) {
        undo_target(connection, &target);
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    nested = is_nested(connection, cause);
    if (target.withdrawn) {
        refuse_read_call(connection, target.shape, header->operation, header->call, WITHDRAWN_REFUSAL,
                         WEIVEL_STATUS_REFUSED, nested);
        undo_target(connection, &target);
        return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    }
    run = new_run(connection, &target, header->operation, header->call, cause, nested);
    if (run == NULL || !prepare_variables(run)) {
        engine_run_free(run);
        undo_target(connection, &target);
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    status = decode_inputs(run, payload + prefix, length - prefix);
    if (status != WEIVEL_STATUS_OK) {
        refuse_read_call(connection, target.shape, header->operation, header->call, "",
                         status == WEIVEL_STATUS_OUT_OF_MEMORY ? WEIVEL_STATUS_OUT_OF_MEMORY
                                                               : WEIVEL_STATUS_MALFORMED,
                         nested);
        engine_run_free(run);
        undo_target(connection, &target);
        return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    }
    if (!count_served_in(connection, (int)run->blocking, nested)) {
        engine_end_holdings_of_call(connection, run->call, run->received, run->received_count, 0);
        refuse_read_call(connection, target.shape, header->operation, header->call, CAP_REFUSAL,
                         WEIVEL_STATUS_REFUSED, nested);
        engine_run_free(run);
        undo_target(connection, &target);
        return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    }
    run->target = target.target;
    if (target.entry != NULL) {
        run->entry = target.entry->id;
    }
    if (engine_pause_at != NULL) {
        engine_pause_at(connection->engine, ENGINE_PAUSE_CALL_TARGETED);
    }
    if (!count_run_in(connection, run, &target)) {
        engine_end_holdings_of_call(connection, run->call, run->received, run->received_count, 0);
        refuse_in_its_place(connection, target.shape, header->operation, header->call, ENDED_REFUSAL,
                            WEIVEL_STATUS_REFUSED, served_kind_of(run));
        engine_run_free(run);
        undo_target(connection, &target);
        return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    }
    if (is_host_provider(target.provider)) {
        serve_on_host(connection, run, &target);
    } else if (!submit_run_flagged(connection->engine, run, fed_flags(run))) {
        refuse_counted_run(connection, run, &target, POOL_REFUSAL, WEIVEL_STATUS_REFUSED);
    }
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/* Releases into this side. */

/**
 * Takes what the other side released off the table for its release run, counting the run in under the one lock, so the
 * provider is neither idle nor the connection finished in between. The caller holds the lock.
 */
static void take_for_release_locked(engine_connection *connection, engine_entry *entry) {
    engine_entry_unlink(connection, entry);
    connection->runs_in_flight++;
    if (entry->provider != NULL) {
        engine_provider_count(connection->engine, entry->provider, 1);
    }
}

/**
 * The entry a release frame names in `*ended`, or none there for a handle calls still hold, which the last of them
 * releases.
 */
static engine_outcome unlink_release_target(engine_connection *connection, const engine_shape *shape,
                                            uint32_t operation, const uint8_t *rest, size_t length,
                                            engine_entry **ended) {
    const weivel_standard_described_operation *described = &shape->description->operations[operation];
    engine_entry *entry;
    uint64_t id;
    int held = weivel_standard_wire_operation_releases_a_held_answer(shape->wire, operation);
    if (length != 8) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    id = wire_get_u64(rest);
    *ended = NULL;
    weivel_standard_lock_acquire(connection->lock);
    entry = engine_entry_find(connection, id);
    if (held) {
        if (entry == NULL || entry->thing != THING_HELD_ANSWER || entry->release != operation) {
            weivel_standard_lock_release(connection->lock);
            return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
        }
    } else if (entry == NULL || entry->thing != THING_HANDLE || entry->released || described->parameter_count != 2 ||
               described->parameters[1].kind != (uint32_t)WEIVEL_STANDARD_DESCRIBED_HANDLE ||
               strcmp(entry->handle_type, described->parameters[1].type) != 0) {
        weivel_standard_lock_release(connection->lock);
        return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    }
    if (!held && entry->calls > 0) {
        entry->released = 1;
    } else {
        take_for_release_locked(connection, entry);
        *ended = entry;
    }
    weivel_standard_lock_release(connection->lock);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

static int operation_is_crossing_release(const engine_shape *shape, uint32_t operation) {
    return operation < shape->operation_count && weivel_standard_wire_operation_crosses(shape->wire, operation) &&
           shape->description->operations[operation].returns == (uint32_t)WEIVEL_STANDARD_DESCRIBED_NOTHING;
}

/** Runs the release of an entry taken for it, which is lost when no memory is left for its run. */
static void submit_release_of(engine_connection *connection, engine_entry *entry) {
    engine_run *run = weivel_standard_memory_allocate_zeroed(1, sizeof *run);
    if (run == NULL) {
        if (entry->provider != NULL) {
            engine_provider_count(connection->engine, entry->provider, -1);
        }
        engine_run_returned(connection);
        weivel_standard_memory_release(entry->carried);
        weivel_standard_memory_release(entry);
        return;
    }
    run->id = engine_next_id(connection->engine);
    run->kind = RUN_RELEASE;
    run->blocking = 1;
    run->connection = connection;
    engine_connection_retain(connection);
    run->provider = entry->provider;
    run->shape = entry->shape;
    run->definition = entry->definition;
    run->operation = entry->release;
    run->released = entry->pointer;
    run->ended = entry;
    if (is_host_provider(entry->provider)) {
        run_release(run);
        finish_run(run);
        return;
    }
    submit_release(connection->engine, run);
}

/** Counts a call out of one handle it was handed; the last call out of a released handle has it released. */
static void give_back_handle(engine_connection *connection, uint64_t id) {
    engine_entry *entry;
    int releases = 0;
    weivel_standard_lock_acquire(connection->lock);
    entry = engine_entry_find(connection, id);
    if (entry != NULL) {
        entry->calls--;
        releases = entry->calls == 0 && entry->released;
        if (releases) {
            take_for_release_locked(connection, entry);
        }
    }
    weivel_standard_lock_release(connection->lock);
    if (releases) {
        submit_release_of(connection, entry);
    }
}

static void give_back_handles(engine_run *run) {
    size_t at;
    for (at = 0; at < run->held_handle_count; at++) {
        give_back_handle(run->connection, run->held_handles[at]);
    }
    weivel_standard_memory_release(run->held_handles);
    run->held_handles = NULL;
    run->held_handle_count = 0;
}

engine_outcome engine_read_one_way(engine_connection *connection, const weivel_standard_wire_header *header,
                                   const uint8_t *payload, size_t length, int into_definition) {
    call_target target;
    size_t prefix = into_definition ? 8 : 4;
    engine_entry *ended = NULL;
    engine_outcome outcome;
    memset(&target, 0, sizeof target);
    if (length < prefix) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    if (into_definition) {
        target_of_definition(connection, wire_get_u64(payload), &target);
        if (target.entry == NULL) {
            return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
        }
    } else if (connection->export == NULL ||
               target_of_entry_index(connection, wire_get_u32(payload), &target) != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    if (!operation_is_crossing_release(target.shape, header->operation)) {
        undo_target(connection, &target);
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    outcome = unlink_release_target(connection, target.shape, header->operation, payload + prefix, length - prefix,
                                    &ended);
    undo_target(connection, &target);
    if (ended != NULL) {
        submit_release_of(connection, ended);
    }
    return outcome;
}

/* Running. */

/** The handles an answer made carry the call that lent definitions, which their last release ends. */
static void mark_lending(engine_connection *connection, const engine_crossing *crossing, uint64_t call) {
    size_t at;
    weivel_standard_lock_acquire(connection->lock);
    for (at = 0; at < crossing->handle_count; at++) {
        engine_entry *entry = engine_entry_find(connection, crossing->handles[at]);
        if (entry != NULL) {
            entry->lending_call = call;
        }
    }
    weivel_standard_lock_release(connection->lock);
}

/** 9.3: how long the definitions a call was lent are held once it answered. */
static void settle_received(engine_run *run, const engine_crossing *crossing, uint32_t status) {
    engine_connection *connection = run->connection;
    if (run->received_count == 0) {
        return;
    }
    if (status != WEIVEL_STATUS_OK || weivel_standard_wire_operation_borrows(run->shape->wire, run->operation)) {
        engine_end_holdings_of_call(connection, run->call, run->received, run->received_count, 0);
    } else if (crossing->handle_count > 0) {
        mark_lending(connection, crossing, run->call);
    } else {
        engine_attach_holdings(connection, run->call, run->received, run->received_count, run->target);
    }
}

static int answer_is_kept(const engine_run *run, const engine_crossing *crossing, size_t at) {
    return crossing->held_answer != NULL && run->answers[at] == crossing->held_answer;
}

/** Releases what the provider answered, once encoded, but what an id keeps. */
static void release_answers(engine_run *run, const engine_crossing *crossing, uint32_t answered,
                            uint32_t encoded) {
    const weivel_standard_described_operation *operation = &run->shape->description->operations[run->operation];
    size_t at;
    for (at = 0; at + 1 < operation->parameter_count; at++) {
        const weivel_standard_described_parameter *parameter = &operation->parameters[at + 1];
        size_t release = engine_release_named(run->shape, parameter->release);
        if (release == SIZE_MAX || run->answers[at] == NULL) {
            continue;
        }
        if (answered == WEIVEL_STATUS_OK && parameter->role == (uint32_t)WEIVEL_STANDARD_DESCRIBED_ANSWER) {
            if (parameter->kind == (uint32_t)WEIVEL_STANDARD_DESCRIBED_HANDLE) {
                void *handle;
                memcpy(&handle, run->answers[at], sizeof handle);
                if (handle != NULL && encoded != WEIVEL_STATUS_OK) {
                    engine_call_release(run->shape, run->definition, release, handle);
                }
            } else if (answer_is_kept(run, crossing, at) && encoded == WEIVEL_STATUS_OK) {
                run->answers[at] = NULL;
            } else {
                engine_call_release(run->shape, run->definition, release, run->answers[at]);
            }
        } else if (answered == WEIVEL_STATUS_REFUSED && parameter->role == (uint32_t)WEIVEL_STANDARD_DESCRIBED_REFUSAL) {
            engine_call_release(run->shape, run->definition, release, run->answers[at]);
        }
    }
}

/** What the caller is told when the answer cannot be sent: the provider ran, so only a failure is told as one. */
static uint32_t status_without_answer(uint32_t status) {
    int may_have_done_it = status == WEIVEL_STATUS_OK || status == WEIVEL_STATUS_NONE;
    return may_have_done_it ? WEIVEL_STATUS_OUTCOME_UNKNOWN : status;
}

/** OK, or the status answered, with nothing beside it, in place of an answer that cannot be encoded. */
static uint32_t encode_answer(engine_run *run, engine_crossing *crossing, uint32_t status,
                              weivel_standard_wire_buffer *frame) {
    weivel_standard_wire_handles handles = engine_handles_for(crossing);
    weivel_status encoded;
    if (frame->bytes == NULL) {
        encoded = WEIVEL_STATUS_OUT_OF_MEMORY;
    } else if (status == WEIVEL_STATUS_OK) {
        encoded = weivel_standard_wire_encode(run->shape->wire, run->operation, WEIVEL_STANDARD_WIRE_ANSWERS,
                                              (void *const *)run->arguments, &handles, &run->connection->engine->limits,
                                              frame, NULL);
    } else if (status == WEIVEL_STATUS_REFUSED && engine_takes_refusal(run->shape, run->operation)) {
        encoded = weivel_standard_wire_encode(run->shape->wire, run->operation, WEIVEL_STANDARD_WIRE_REFUSAL,
                                              (void *const *)run->arguments, NULL, &run->connection->engine->limits,
                                              frame, NULL);
    } else {
        return WEIVEL_STATUS_OK;
    }
    if (encoded != WEIVEL_STATUS_OK) {
        engine_crossing_undo(crossing);
        return status_without_answer(status);
    }
    return WEIVEL_STATUS_OK;
}

static void release_host_answers(engine_run *run, const engine_crossing *crossing, uint32_t answered,
                                 uint32_t encoded);

/** The adopted handle a HOST run answered in parameter `at`, or NULL. */
static void *answered_handle(const engine_run *run, size_t at) {
    const weivel_standard_described_parameter *parameter =
        &run->shape->description->operations[run->operation].parameters[at + 1];
    void *handle = NULL;
    if (parameter->kind == (uint32_t)WEIVEL_STANDARD_DESCRIBED_HANDLE &&
        parameter->role == (uint32_t)WEIVEL_STANDARD_DESCRIBED_ANSWER && run->answers[at] != NULL &&
        engine_release_named(run->shape, parameter->release) != SIZE_MAX) {
        memcpy(&handle, run->answers[at], sizeof handle);
    }
    return handle;
}

/**
 * Counts each adopted handle a HOST run's answer carries across before the answer can leave, so the peer's release of
 * it, which may come back at once, always finds it counted.
 */
static void count_crossings(engine_run *run, uint32_t answered, uint32_t encoded) {
    size_t at;
    if (!is_host_run(run) || is_native(run) || answered != WEIVEL_STATUS_OK || encoded != WEIVEL_STATUS_OK) {
        return;
    }
    for (at = 0; at + 1 < run->shape->description->operations[run->operation].parameter_count; at++) {
        void *handle = answered_handle(run, at);
        if (handle != NULL) {
            engine_adopted_crossed(run->connection->engine, handle, 1);
        }
    }
}

/**
 * Encodes and sends what a served call answered, then releases it as its provider is served.
 *
 * @implNote What a binding's staged answers were decoded into is freed before the answer leaves: the peer may release
 * a held answer at once, which frees the struct naming the block.
 */
static void send_served_answer(engine_run *run, uint32_t answered) {
    engine_connection *connection = run->connection;
    engine_crossing crossing;
    weivel_standard_wire_buffer frame;
    uint32_t encoded;
    uint32_t sent;
    engine_crossing_begin(&crossing, connection, run->shape, WEIVEL_STANDARD_WIRE_ANSWERS, run->operation, run->call,
                          run->target);
    crossing.provider = run->provider;
    crossing.definition = run->definition;
    engine_frame_begin(&frame, WEIVEL_STANDARD_WIRE_ANSWER, run->call, (uint32_t)run->operation, answered);
    encoded = encode_answer(run, &crossing, answered, &frame);
    sent = answered;
    if (encoded != WEIVEL_STATUS_OK) {
        weivel_standard_wire_buffer_release(&frame);
        engine_frame_begin(&frame, WEIVEL_STANDARD_WIRE_ANSWER, run->call, (uint32_t)run->operation, encoded);
        sent = encoded;
    } else if (answered == WEIVEL_STATUS_OK) {
        engine_crossing_carry(&crossing);
    }
    settle_received(run, &crossing, sent);
    count_crossings(run, answered, encoded);
    if (is_host_run(run) && !is_native(run)) {
        engine_free_decoded_answers(run->shape, run->operation, run->answers);
    }
    engine_send_answer(connection, &frame, served_kind_of(run));
    if (crossing.held_answer != NULL && engine_pause_at != NULL) {
        engine_pause_at(connection->engine, ENGINE_PAUSE_ANSWER_SENT);
    }
    if (is_host_run(run)) {
        release_host_answers(run, &crossing, answered, encoded);
    } else {
        release_answers(run, &crossing, answered, encoded);
    }
    engine_crossing_free(&crossing);
}

static void run_serve(engine_run *run) {
    engine_connection *connection = run->connection;
    uint32_t answered;
    uint64_t previous_cause = engine_thread_cause();
    engine_connection *previous_connection;
    uint64_t previous_entry;
    engine_set_thread_cause(run->cause);
    engine_thread_running(connection, run->entry, &previous_connection, &previous_entry);
    answered = (uint32_t)engine_call_definition(run->shape, run->definition, run->operation, run->arguments);
    engine_thread_running(previous_connection, previous_entry, &previous_connection, &previous_entry);
    engine_set_thread_cause(previous_cause);
    send_served_answer(run, answered);
}

/** The last handle a lending call answered went: its lent definitions are released across. */
static void release_lending_if_last(engine_connection *connection, uint64_t lending_call) {
    engine_entry *entry;
    int remains = 0;
    if (lending_call == 0) {
        return;
    }
    weivel_standard_lock_acquire(connection->lock);
    for (entry = connection->entries; entry != NULL && !remains; entry = entry->next) {
        remains = entry->thing == THING_HANDLE && entry->lending_call == lending_call;
    }
    weivel_standard_lock_release(connection->lock);
    if (!remains) {
        engine_release_holdings_of_call(connection, lending_call);
    }
}

static void run_release(engine_run *run) {
    engine_entry *entry = run->ended;
    engine_connection *connection = run->connection;
    if (is_host_provider(run->provider)) {
        record_host_release(run, run->operation, run->released);
        engine_adopted_crossed(connection->engine, run->released, -1);
    } else {
        engine_call_release(run->shape, run->definition, run->operation, run->released);
    }
    if (entry->thing == THING_HELD_ANSWER) {
        weivel_standard_memory_release(entry->pointer);
        engine_end_holdings_of_call(connection, entry->lending_call, entry->carried, entry->carried_count, 1);
    } else if (engine_state_of(connection) != STATE_ENDED) {
        release_lending_if_last(connection, entry->lending_call);
    }
}

/**
 * @implNote The run leaves `serving_runs` before any count is undone, under the lock a drop takes the cancels with, so
 * a drop never cancels into a provider or a lent definition the run no longer holds. The releases its handles waited
 * for are counted in before the run is counted out, so an ended connection waits for them too.
 */
static void finish_run(engine_run *run) {
    engine_connection *connection = run->connection;
    engine *engine = connection->engine;
    if (run->serving) {
        serving_unlink(run);
    }
    give_back_handles(run);
    if (run->entry != 0) {
        engine_entry *entry;
        weivel_standard_lock_acquire(connection->lock);
        entry = engine_entry_find(connection, run->entry);
        weivel_standard_lock_release(connection->lock);
        if (entry != NULL) {
            engine_entry_call_returned(connection, entry);
        }
    }
    if (run->provider != NULL) {
        engine_provider_count(engine, run->provider, -1);
    }
    if (run->kind == RUN_CANCEL) {
        engine_cancel_finished(connection);
    }
    engine_run_returned(connection);
    engine_run_free(run);
    engine_resubmit_releases(engine);
}

/**
 * The encode outcome a cancel's answers are released under: they are never sent, so each is released as an answer
 * whose send failed, a handle included.
 */
#define CANCEL_ANSWERS_UNSENT WEIVEL_STATUS_MALFORMED

/** A cancel a drop runs: its status reaches no one, and what it answered or refused is released at once. */
static void run_cancel(engine_run *run) {
    engine_crossing kept;
    uint32_t answered = (uint32_t)engine_call_definition(run->shape, run->definition, run->operation, run->arguments);
    memset(&kept, 0, sizeof kept);
    release_answers(run, &kept, answered, CANCEL_ANSWERS_UNSENT);
}

/** What a binding answered for a cancel, released as its provider is served; nothing is sent. */
static void settle_host_cancel(engine_run *run, uint32_t answered) {
    engine_crossing kept;
    memset(&kept, 0, sizeof kept);
    release_host_answers(run, &kept, answered, CANCEL_ANSWERS_UNSENT);
    if (!is_native(run)) {
        engine_free_decoded_answers(run->shape, run->operation, run->answers);
    }
}

/** Queues a cancel's SERVE record; a cancel that cannot be queued is let go, and the drop waits as before. */
static void serve_cancel_on_host(engine_connection *connection, engine_run *run) {
    engine_record *record = stage_serve(connection, run);
    if (record == NULL) {
        finish_run(run);
        return;
    }
    store_run(connection->engine, run);
    if (!queue_serve(connection, run, record)) {
        take_run_of(connection->engine, run->id, 1);
        drop_serve(connection->engine, record);
        finish_run(run);
    }
}

void engine_cancels_submit(engine *engine, engine_run *cancels) {
    while (cancels != NULL) {
        engine_run *run = cancels;
        cancels = run->next;
        run->next = NULL;
        if (is_host_provider(run->provider)) {
            serve_cancel_on_host(run->connection, run);
        } else if (!submit_run(engine, run)) {
            finish_run(run);
        }
    }
}

/** A binding's invoke, on the pool thread `submit` handed it to: its answer an ANSWERED record. */
static void run_invoke(engine_run *run) {
    engine *engine = run->invoker;
    engine_crossing kept;
    uint32_t answered = (uint32_t)engine_call_definition(run->shape, run->definition, run->operation, run->arguments);
    engine_record_answered(engine, NULL, run, run->shape, run->operation, (void *const *)run->arguments, NULL,
                           answered);
    memset(&kept, 0, sizeof kept);
    release_answers(run, &kept, answered, WEIVEL_STATUS_OK);
    engine_run_free(run);
    engine_resubmit_releases(engine);
}

engine_outcome engine_run_call(weivel_standard_wire_engine *handle, uint64_t id,
                               weivel_standard_wire_engine_area *area, uint32_t *pending) {
    engine *engine = ENGINE_OF(handle);
    engine_run *run;
    (void)area;
    if (engine == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    run = engine_take_run(engine, id);
    if (run == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    if (run->kind == RUN_INVOKE) {
        run_invoke(run);
        if (pending != NULL) {
            *pending = engine_pending(engine);
        }
        return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    }
    if (run->kind == RUN_SERVE) {
        run_serve(run);
    } else if (run->kind == RUN_CANCEL) {
        run_cancel(run);
    } else if (run->kind == RUN_RELEASE) {
        run_release(run);
    }
    finish_run(run);
    if (pending != NULL) {
        *pending = engine_pending(engine);
    }
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/** At a connection's end, once nothing runs into it: every handle and held answer it kept goes back to its provider. */
void engine_finish_runs_of(engine_connection *connection) {
    for (;;) {
        engine_entry *entry;
        weivel_standard_lock_acquire(connection->lock);
        for (entry = connection->entries; entry != NULL && entry->thing == THING_DEFINITION; entry = entry->next) {
        }
        if (entry != NULL) {
            take_for_release_locked(connection, entry);
        }
        weivel_standard_lock_release(connection->lock);
        if (entry == NULL) {
            break;
        }
        submit_release_of(connection, entry);
    }
}

engine_outcome engine_dispatch(engine_connection *connection, const weivel_standard_wire_header *header,
                               const uint8_t *payload, size_t length) {
    int exports = connection->export != NULL;
    switch (header->kind) {
    case WEIVEL_STANDARD_WIRE_CALL:
        return exports ? engine_read_call(connection, header, payload, length, 0) : WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    case WEIVEL_STANDARD_WIRE_ONE_WAY:
        return exports ? engine_read_one_way(connection, header, payload, length, 0)
                       : WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    case WEIVEL_STANDARD_WIRE_DEFINITION_CALL:
        return engine_read_call(connection, header, payload, length, 1);
    case WEIVEL_STANDARD_WIRE_DEFINITION_ONE_WAY:
        return engine_read_one_way(connection, header, payload, length, 1);
    case WEIVEL_STANDARD_WIRE_ANSWER:
        return engine_read_answer(connection, header, payload, length);
    case WEIVEL_STANDARD_WIRE_RELEASE:
        return engine_read_release(connection, payload, length);
    case WEIVEL_STANDARD_WIRE_WITHDRAWN:
        return exports ? engine_read_withdrawn(connection, payload, length) : WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    case WEIVEL_STANDARD_WIRE_LIST:
        return exports ? WEIVEL_STANDARD_WIRE_ENGINE_ENDED : WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    case WEIVEL_STANDARD_WIRE_LIST_UPDATE:
        return exports ? WEIVEL_STANDARD_WIRE_ENGINE_ENDED : engine_read_list_update(connection, payload, length);
    default:
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
}

/* The staged calls a binding makes: answering a SERVE, and invoking a C definition on the pool. */

int engine_area_in_length(const weivel_standard_wire_engine_area *area, size_t *length) {
    *length = 0;
    if (area->size >= offsetof(weivel_standard_wire_engine_area, in_length) + sizeof area->in_length) {
        *length = area->in_length;
    }
    if (*length > area->in_capacity) {
        return 0;
    }
    if (*length == 0) {
        *length = area->in_capacity;
    }
    return 1;
}

engine_run *engine_run_prepare(engine *engine, engine_shape *shape, size_t operation) {
    engine_run *run = weivel_standard_memory_allocate_zeroed(1, sizeof *run);
    if (run == NULL) {
        return NULL;
    }
    run->id = engine_next_id(engine);
    run->kind = RUN_INVOKE;
    run->invoker = engine;
    run->shape = shape;
    run->operation = operation;
    run->blocking = (uint32_t)engine_is_blocking(shape, operation);
    if (!prepare_variables(run)) {
        engine_run_free(run);
        return NULL;
    }
    return run;
}

engine_run *engine_run_prepare_recorded(engine *engine, engine_shape *shape, size_t operation) {
    engine_run *run = engine_run_prepare(engine, shape, operation);
    uint8_t record[ENGINE_ANSWERED_STATUS_AT + 4];
    if (run == NULL) {
        return NULL;
    }
    wire_put_u32(record, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ANSWERED);
    wire_put_u32(record + 4, (uint32_t)sizeof record);
    wire_put_u64(record + 8, run->id);
    wire_put_u32(record + ENGINE_ANSWERED_STATUS_AT, WEIVEL_STATUS_OUT_OF_MEMORY);
    run->spare = engine_record_make(NULL, record, sizeof record);
    if (run->spare == NULL) {
        engine_run_free(run);
        return NULL;
    }
    return run;
}

/** A RELEASE record asking the binding to run its provider's `release` on what it answered. */
static void record_host_release(engine_run *run, size_t release, void *released) {
    engine *engine = run->connection->engine;
    weivel_standard_wire_buffer record;
    uint64_t token = 0;
    if (is_native(run)) {
        token = (uint64_t)(uintptr_t)released;
    } else if (!engine_adopted_token(engine, released, &token)) {
        return;
    }
    engine_record_begin(&record, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RELEASE);
    engine_put_u64(&record, run->provider->token);
    engine_put_u64(&record, run->connection->id);
    engine_put_u32(&record, run->provider->capability_index);
    engine_put_u32(&record, (uint32_t)release);
    engine_put_u64(&record, token);
    engine_record_finish(engine, &record, run->connection);
}

/**
 * As release_answers, for a provider the binding serves: HOST_NATIVE's answers go back through RELEASE records,
 * HOST's staged answers were copies the run frees itself, and an adopted handle that crossed is counted until the
 * peer releases it.
 */
static void release_host_answers(engine_run *run, const engine_crossing *crossing, uint32_t answered,
                                 uint32_t encoded) {
    const weivel_standard_described_operation *operation = &run->shape->description->operations[run->operation];
    size_t at;
    for (at = 0; at + 1 < operation->parameter_count; at++) {
        const weivel_standard_described_parameter *parameter = &operation->parameters[at + 1];
        size_t release = engine_release_named(run->shape, parameter->release);
        void *handle = NULL;
        if (release == SIZE_MAX || run->answers[at] == NULL) {
            continue;
        }
        if (answered == WEIVEL_STATUS_OK && parameter->kind == (uint32_t)WEIVEL_STANDARD_DESCRIBED_HANDLE &&
            parameter->role == (uint32_t)WEIVEL_STANDARD_DESCRIBED_ANSWER) {
            memcpy(&handle, run->answers[at], sizeof handle);
            if (handle != NULL && encoded != WEIVEL_STATUS_OK) {
                record_host_release(run, release, handle);
            }
        } else if (answer_is_kept(run, crossing, at) && encoded == WEIVEL_STATUS_OK) {
            run->answers[at] = NULL;
        } else if (is_native(run) &&
                   ((answered == WEIVEL_STATUS_OK && parameter->role == (uint32_t)WEIVEL_STANDARD_DESCRIBED_ANSWER) ||
                    (answered == WEIVEL_STATUS_REFUSED &&
                     parameter->role == (uint32_t)WEIVEL_STANDARD_DESCRIBED_REFUSAL))) {
            record_host_release(run, release, run->answers[at]);
        }
    }
}

/** The part a HOST provider's staged answer fills for `status`, or 0 for none. */
static int answered_part(const engine_run *run, uint32_t status, weivel_standard_wire_part *part) {
    if (status == WEIVEL_STATUS_OK) {
        *part = WEIVEL_STANDARD_WIRE_ANSWERS;
        return 1;
    }
    if (status == WEIVEL_STATUS_REFUSED && engine_takes_refusal(run->shape, run->operation)) {
        *part = WEIVEL_STANDARD_WIRE_REFUSAL;
        return 1;
    }
    return 0;
}

/** Decodes a HOST provider's staged answer into the run; MALFORMED when it is not the part, checked as the wire is. */
static engine_outcome decode_host_answer(engine *engine, engine_run *run, const weivel_standard_wire_engine_area *area,
                                         uint32_t status) {
    size_t count = run->shape->description->operations[run->operation].parameter_count;
    weivel_standard_wire_part part;
    engine_staging staging;
    weivel_status decoded;
    size_t length;
    if (!answered_part(run, status, &part)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    }
    if (area == NULL || (area->in == NULL && area->in_capacity > 0) || !engine_area_in_length(area, &length)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    run->answer_storages = weivel_standard_memory_allocate_zeroed(count, sizeof(void *));
    if (run->answer_storages == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    engine_staging_begin(&staging, engine, NULL);
    staging.adopted_handles_only = 1;
    decoded = wire_staged_decode(run->shape->wire, run->operation, part, area->in, length,
                                 (void *const *)run->arguments, &staging.handles, &staging.staged, &engine->limits,
                                 run->answer_storages, NULL);
    if (decoded != WEIVEL_STATUS_OK) {
        weivel_standard_memory_release(run->answer_storages);
        run->answer_storages = NULL;
        return decoded == WEIVEL_STATUS_OUT_OF_MEMORY ? WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY
                                                      : WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

engine_outcome engine_host_answer(engine *engine, weivel_standard_wire_engine_area *area, uint64_t call,
                                  uint32_t status) {
    engine_run *run = take_run_of(engine, call, 2);
    engine_outcome outcome;
    if (run == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    outcome = status > (uint32_t)WEIVEL_STATUS_OUTCOME_UNKNOWN ? WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED
              : is_native(run)                                ? WEIVEL_STANDARD_WIRE_ENGINE_DONE
                                                              : decode_host_answer(engine, run, area, status);
    if (outcome != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        store_run(engine, run);
        return outcome;
    }
    if (run->kind == RUN_CANCEL) {
        settle_host_cancel(run, status);
    } else {
        send_served_answer(run, status);
    }
    finish_run(run);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

engine_outcome engine_host_refuse(weivel_standard_wire_engine *handle, uint64_t call, const char *detail) {
    engine *engine = ENGINE_OF(handle);
    engine_run *run = engine == NULL ? NULL : take_run_of(engine, call, 2);
    engine_connection *connection;
    if (run == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    connection = run->connection;
    engine_references_undo(engine, run->handed, run->handed_count);
    if (run->kind == RUN_CANCEL) {
        finish_run(run);
        return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    }
    engine_end_holdings_of_call(connection, run->call, run->received, run->received_count, 0);
    refuse_in_its_place(connection, run->shape, run->operation, run->call, detail, WEIVEL_STATUS_REFUSED,
                        served_kind_of(run));
    finish_run(run);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/** The shape of a description handed in as a contract, or nested in one; NULL for any other. */
static engine_shape *known_shape_of(engine *engine, const weivel_standard_description *description) {
    engine_shape *shape;
    weivel_standard_lock_acquire(engine->registry);
    for (shape = engine->shapes; shape != NULL && shape->description != description; shape = shape->next) {
    }
    weivel_standard_lock_release(engine->registry);
    return shape;
}

engine_outcome engine_host_invoke(engine *engine, weivel_standard_wire_engine_area *area, const void *definition,
                                  const weivel_standard_description *description, uint32_t operation, uint64_t *call) {
    engine_shape *shape = known_shape_of(engine, description);
    engine_run *run;
    engine_outcome outcome;
    if (shape == NULL || definition == NULL || operation >= shape->operation_count ||
        shape->description->operations[operation].returns == (uint32_t)WEIVEL_STANDARD_DESCRIBED_NOTHING) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    run = engine_run_prepare_recorded(engine, shape, operation);
    if (run == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    run->definition = definition;
    outcome = engine_stage_inputs(engine, run, area);
    if (outcome != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        engine_run_free(run);
        return outcome;
    }
    *call = run->id;
    if (!submit_run(engine, run)) {
        engine_run_free(run);
        return WEIVEL_STANDARD_WIRE_ENGINE_REFUSED;
    }
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}
