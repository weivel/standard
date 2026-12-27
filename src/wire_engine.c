#include "wire_engine_internal.h"

#include "allocation.h"
#include "sized.h"
#include "wire_bytes.h"

#include <string.h>

#define OPTIONS_FIRST_SHAPE (offsetof(weivel_standard_wire_engine_options, seed) + sizeof(uint64_t))

/** The oldest binding version served: version 11 reshaped the staged `call`, and nothing older is kept (spec 10.10). */
#define OLDEST_VERSION 11u

static WEIVEL_STANDARD_THREAD_LOCAL uint64_t thread_cause;
static WEIVEL_STANDARD_THREAD_LOCAL engine *thread_marked;
static WEIVEL_STANDARD_THREAD_LOCAL engine_connection *thread_run_connection;
static WEIVEL_STANDARD_THREAD_LOCAL uint64_t thread_run_entry;

void engine_thread_running(engine_connection *connection, uint64_t entry, engine_connection **previous_connection,
                           uint64_t *previous_entry) {
    *previous_connection = thread_run_connection;
    *previous_entry = thread_run_entry;
    thread_run_connection = connection;
    thread_run_entry = entry;
}

int engine_thread_runs_into(const engine_connection *connection, uint64_t entry) {
    return thread_run_connection == connection && thread_run_entry == entry && entry != 0;
}

uint64_t engine_thread_cause(void) {
    return thread_cause;
}

void engine_set_thread_cause(uint64_t cause) {
    thread_cause = cause;
}

int engine_may_wait(engine *engine) {
    return engine->waits == NULL || engine->waits(engine->waits_context);
}

int engine_thread_marked(engine *engine) {
    return thread_marked == engine;
}

void engine_set_thread_marked(engine *engine, int marked) {
    thread_marked = marked ? engine : NULL;
}

uint64_t engine_next_id(engine *engine) {
    uint64_t id;
    weivel_standard_lock_acquire(engine->ids);
    id = ++engine->last_id;
    weivel_standard_lock_release(engine->ids);
    return id;
}

/** @implNote A cause is the seed mixed with a counter (splitmix64), so causes of two programs never meet by design. */
uint64_t engine_fresh_cause(engine *engine) {
    uint64_t mixed;
    weivel_standard_lock_acquire(engine->ids);
    mixed = engine->seed + (++engine->last_cause) * 0x9E3779B97F4A7C15ull;
    weivel_standard_lock_release(engine->ids);
    mixed = (mixed ^ (mixed >> 30)) * 0xBF58476D1CE4E5B9ull;
    mixed = (mixed ^ (mixed >> 27)) * 0x94D049BB133111EBull;
    mixed ^= mixed >> 31;
    return mixed == 0 ? 1 : mixed;
}

static uint32_t take_or(uint32_t value, uint32_t fallback) {
    return value == 0 ? fallback : value;
}

static uint32_t at_most_u32(uint64_t value) {
    return value > UINT32_MAX ? UINT32_MAX : (uint32_t)value;
}

/** Room for every call the connection may have open each way, so calls alone never pause two sides on each other. */
static uint32_t frames_of_open_calls(const engine_bounds *bounds) {
    return at_most_u32(2 * ((uint64_t)bounds->blocking_per_connection + bounds->nonblocking_per_connection));
}

static uint32_t frames_bound_past(uint32_t high) {
    return at_most_u32((uint64_t)high * 8 / 5);
}

static uint32_t larger_of(uint32_t one, uint32_t other) {
    return one > other ? one : other;
}

static engine_bounds read_bounds(const weivel_standard_wire_engine_bounds *given) {
    weivel_standard_wire_engine_bounds read;
    engine_bounds bounds;
    uint32_t open_calls;
    memset(&read, 0, sizeof read);
    if (given != NULL && given->size >= sizeof(uint32_t)) {
        weivel_standard_sized_read(&read, sizeof read, given);
    }
    bounds.entries = take_or(read.entries, 4096);
    bounds.stand_ins = take_or(read.stand_ins, 4096);
    bounds.kept_answers = take_or(read.kept_answers, 65536);
    bounds.descriptions = take_or(read.descriptions, 256);
    bounds.blocking_per_connection = take_or(read.blocking_per_connection, 16);
    bounds.blocking_per_export = take_or(read.blocking_per_export, 64);
    bounds.nonblocking_per_connection = take_or(read.nonblocking_per_connection, 64);
    bounds.nonblocking_per_export = take_or(read.nonblocking_per_export, 256);
    bounds.feed_frames_high = take_or(read.feed_frames_high, 48);
    bounds.feed_frames_bound = take_or(read.feed_frames_bound, 64);
    bounds.records_high = take_or(read.records_high, 768);
    bounds.records_bound = take_or(read.records_bound, 1024);
    bounds.kept_stand_ins = take_or(read.kept_stand_ins, 16384);
    bounds.kept_answer_bytes = read.kept_answer_bytes == 0 ? 16u * 1024u * 1024u : read.kept_answer_bytes;
    open_calls = frames_of_open_calls(&bounds);
    bounds.frames_high = take_or(read.frames_high, open_calls);
    bounds.frames_bound = take_or(read.frames_bound, frames_bound_past(larger_of(bounds.frames_high, open_calls)));
    bounds.program_descriptions = take_or(read.program_descriptions, 1024);
    return bounds;
}

void (*engine_pause_at)(struct engine *engine, int point);

static engine_outcome make_locks(engine *made) {
    made->registry = weivel_standard_lock_create();
    made->queue = weivel_standard_lock_create();
    made->counts = weivel_standard_lock_create();
    made->runs_lock = weivel_standard_lock_create();
    made->ids = weivel_standard_lock_create();
    made->references_lock = weivel_standard_lock_create();
    if (made->registry == NULL || made->queue == NULL || made->counts == NULL || made->runs_lock == NULL ||
        made->ids == NULL || made->references_lock == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

static void free_locks(engine *made) {
    weivel_standard_lock_destroy(made->registry);
    weivel_standard_lock_destroy(made->queue);
    weivel_standard_lock_destroy(made->counts);
    weivel_standard_lock_destroy(made->runs_lock);
    weivel_standard_lock_destroy(made->ids);
    weivel_standard_lock_destroy(made->references_lock);
}

static engine_outcome engine_create(const weivel_standard_wire_engine_options *options,
                                    weivel_standard_wire_engine **handle) {
    weivel_standard_wire_engine_options read;
    engine *made;
    if (options == NULL || handle == NULL || options->size < OPTIONS_FIRST_SHAPE) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    weivel_standard_sized_read(&read, sizeof read, options);
    if (read.version < OLDEST_VERSION || read.version > WEIVEL_STANDARD_WIRE_ENGINE_VERSION || read.submit == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    made = weivel_standard_memory_allocate_zeroed(1, sizeof *made);
    if (made == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    if (make_locks(made) != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        free_locks(made);
        weivel_standard_memory_release(made);
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    made->limits = weivel_standard_wire_limits_read(read.limits);
    made->bounds = read_bounds(read.bounds);
    made->references_per_connection = ENGINE_REFERENCES_PER_CONNECTION;
    made->references_per_program = ENGINE_REFERENCES_PER_PROGRAM;
    made->wake = read.wake;
    made->wake_context = read.wake_context;
    made->submit = read.submit;
    made->submit_context = read.submit_context;
    made->waits = read.waits;
    made->waits_context = read.waits_context;
    made->seed = read.seed;
    made->withdrawal_milliseconds = take_or(read.withdrawal_milliseconds, ENGINE_DEFAULT_WITHDRAWAL);
    *handle = (weivel_standard_wire_engine *)(void *)made;
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

static void free_connection(engine_connection *connection) {
    memset(connection->secret, 0, sizeof connection->secret);
    engine_free_outgoing(connection);
    engine_tables_end(connection);
    weivel_standard_memory_release(connection->reading);
    weivel_standard_memory_release(connection->listed);
    weivel_standard_memory_release(connection->listed_withdrawn);
    weivel_standard_memory_release(connection->mirrors);
    weivel_standard_memory_release(connection->mirror_withdrawn);
    weivel_standard_memory_release(connection->descriptions);
    weivel_standard_lock_destroy(connection->lock);
    weivel_standard_memory_release(connection);
}

void engine_connection_retain(engine_connection *connection) {
    weivel_standard_lock_acquire(connection->engine->counts);
    connection->references++;
    weivel_standard_lock_release(connection->engine->counts);
}

void engine_connection_release(engine_connection *connection) {
    int last;
    if (connection == NULL) {
        return;
    }
    weivel_standard_lock_acquire(connection->engine->counts);
    last = --connection->references == 0;
    weivel_standard_lock_release(connection->engine->counts);
    if (last) {
        free_connection(connection);
    }
}

static void free_registry(engine *engine) {
    while (engine->connections != NULL) {
        engine_connection *connection = engine->connections;
        engine->connections = connection->next;
        engine_connection_release(connection);
    }
    while (engine->all_mirrors != NULL) {
        engine_mirror *mirror = engine->all_mirrors;
        engine->all_mirrors = mirror->next;
        weivel_standard_memory_release(mirror->capability);
        weivel_standard_memory_release(mirror->import_name);
        weivel_standard_memory_release(mirror->identity);
        weivel_standard_memory_release(mirror->offered);
        weivel_standard_memory_release(mirror);
    }
    while (engine->mirror_groups != NULL) {
        engine_mirror_group *group = engine->mirror_groups;
        engine->mirror_groups = group->next;
        weivel_standard_memory_release(group->members);
        weivel_standard_memory_release(group);
    }
    while (engine->providers != NULL) {
        engine_provider *provider = engine->providers;
        engine_provider_group *group = provider->group;
        engine->providers = provider->next;
        if (provider == group->members[group->member_count - 1]) {
            weivel_standard_memory_release(group->members);
            weivel_standard_memory_release(group);
        }
        weivel_standard_memory_release(provider->import_name);
        weivel_standard_memory_release(provider->identity);
        weivel_standard_memory_release(provider->offered);
        weivel_standard_memory_release(provider);
    }
    while (engine->exports != NULL) {
        engine_export *export = engine->exports;
        size_t at;
        engine->exports = export->next;
        for (at = 0; at < export->capability_count; at++) {
            weivel_standard_memory_release(export->capabilities[at]);
        }
        weivel_standard_memory_release(export->capabilities);
        weivel_standard_memory_release(export);
    }
    while (engine->contracts != NULL) {
        engine_contract *contract = engine->contracts;
        engine->contracts = contract->next;
        weivel_standard_memory_release(contract->capability);
        weivel_standard_memory_release(contract);
    }
}

static engine_outcome engine_destroy(weivel_standard_wire_engine *handle) {
    engine *engine = ENGINE_OF(handle);
    engine_connection *connection;
    if (engine == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    for (connection = engine->connections; connection != NULL; connection = connection->next) {
        if (connection->state != STATE_ENDED) {
            return WEIVEL_STANDARD_WIRE_ENGINE_REFUSED;
        }
    }
    while (engine->records != NULL) {
        engine_record *record = engine->records;
        engine->records = record->next;
        engine_connection_release(record->owner);
        weivel_standard_memory_release(record->made);
        weivel_standard_memory_release(record);
    }
    while (engine->runs != NULL) {
        engine_run *run = engine->runs;
        engine->runs = run->next;
        engine_run_discard(run);
    }
    while (engine->deferred_releases != NULL) {
        engine_run *run = engine->deferred_releases;
        engine->deferred_releases = run->next;
        engine_run_discard(run);
    }
    free_registry(engine);
    engine_stand_ins_free(engine);
    engine_references_free(engine);
    engine_shapes_free(engine);
    free_locks(engine);
    weivel_standard_memory_release(engine);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

uint32_t engine_pending(engine *engine) {
    uint32_t pending;
    weivel_standard_lock_acquire(engine->queue);
    pending = engine->record_count;
    weivel_standard_lock_release(engine->queue);
    return pending;
}

engine_record *engine_record_make(engine_connection *owner, const uint8_t *bytes, size_t length) {
    engine_record *record = weivel_standard_memory_allocate(sizeof *record + length);
    if (record == NULL) {
        return NULL;
    }
    memset(record, 0, sizeof *record);
    record->bytes = (uint8_t *)(record + 1);
    record->owner = owner;
    record->length = length;
    memcpy(record->bytes, bytes, length);
    return record;
}

int engine_record_link(engine *engine, engine_record *record) {
    int woke;
    if (record->owner != NULL) {
        engine_connection_retain(record->owner);
    }
    weivel_standard_lock_acquire(engine->queue);
    woke = engine->records == NULL;
    if (engine->records_tail == NULL) {
        engine->records = record;
    } else {
        engine->records_tail->next = record;
    }
    engine->records_tail = record;
    engine->record_count++;
    if (record->owner != NULL) {
        record->owner->records++;
    }
    weivel_standard_lock_release(engine->queue);
    return woke;
}

int engine_queue_record_unwoken(engine *engine, engine_connection *owner, const uint8_t *bytes, size_t length) {
    engine_record *record = engine_record_make(owner, bytes, length);
    return record == NULL ? 0 : engine_record_link(engine, record);
}

void engine_wake(engine *engine) {
    if (engine->wake != NULL) {
        engine->wake(engine->wake_context);
    }
}

void engine_queue_record(engine *engine, engine_connection *owner, const uint8_t *bytes, size_t length) {
    if (engine_queue_record_unwoken(engine, owner, bytes, length)) {
        engine_wake(engine);
    }
}

void engine_log(engine *engine, uint32_t level, const char *text) {
    size_t length = strlen(text);
    uint8_t *bytes = weivel_standard_memory_allocate(16 + length);
    if (bytes == NULL) {
        return;
    }
    wire_put_u32(bytes, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LOG);
    wire_put_u32(bytes + 4, (uint32_t)(12 + length + 4));
    wire_put_u32(bytes + 8, level);
    wire_put_u32(bytes + 12, (uint32_t)length);
    memcpy(bytes + 16, text, length);
    engine_queue_record(engine, NULL, bytes, 16 + length);
    weivel_standard_memory_release(bytes);
}

engine_connection *engine_find_connection(engine *engine, uint64_t id) {
    engine_connection *connection;
    weivel_standard_lock_acquire(engine->registry);
    for (connection = engine->connections; connection != NULL && connection->id != id;
         connection = connection->next) {
    }
    if (connection != NULL) {
        engine_connection_retain(connection);
    }
    weivel_standard_lock_release(engine->registry);
    return connection;
}

engine_outcome engine_no_connection(engine *engine, uint64_t id) {
    uint64_t last;
    weivel_standard_lock_acquire(engine->ids);
    last = engine->last_id;
    weivel_standard_lock_release(engine->ids);
    return id != 0 && id <= last ? WEIVEL_STANDARD_WIRE_ENGINE_ENDED : WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
}

engine_connection **engine_snapshot_connections(engine *engine, engine_export *export, size_t *count) {
    engine_connection *connection;
    engine_connection **snapshot;
    size_t live = 0;
    *count = 0;
    weivel_standard_lock_acquire(engine->registry);
    for (connection = engine->connections; connection != NULL; connection = connection->next) {
        live++;
    }
    snapshot = weivel_standard_memory_allocate((live == 0 ? 1 : live) * sizeof *snapshot);
    for (connection = engine->connections; snapshot != NULL && connection != NULL; connection = connection->next) {
        if (export == NULL || connection->export == export) {
            engine_connection_retain(connection);
            snapshot[(*count)++] = connection;
        }
    }
    weivel_standard_lock_release(engine->registry);
    return snapshot;
}

void engine_release_snapshot(engine_connection **snapshot, size_t count) {
    size_t at;
    for (at = 0; snapshot != NULL && at < count; at++) {
        engine_connection_release(snapshot[at]);
    }
    weivel_standard_memory_release(snapshot);
}

/** A connection's handshake or list deadline, 0 for none. */
static int64_t deadline_of(engine_connection *connection) {
    int64_t deadline;
    weivel_standard_lock_acquire(connection->lock);
    deadline = connection->state != STATE_OPEN && connection->state != STATE_ENDED ? connection->deadline : 0;
    weivel_standard_lock_release(connection->lock);
    return deadline;
}

/** The earliest deadline of a connection's handshake or list, or a withdrawn provider's; 0 for none. */
static int64_t earliest_deadline(engine *engine) {
    size_t count = 0;
    engine_connection **connections = engine_snapshot_connections(engine, NULL, &count);
    int64_t earliest = 0;
    engine_provider *provider;
    size_t at;
    for (at = 0; at < count; at++) {
        int64_t deadline = deadline_of(connections[at]);
        if (deadline != 0 && (earliest == 0 || deadline < earliest)) {
            earliest = deadline;
        }
    }
    engine_release_snapshot(connections, count);
    weivel_standard_lock_acquire(engine->registry);
    for (provider = engine->providers; provider != NULL; provider = provider->next) {
        uint64_t listing;
        int64_t deadline;
        weivel_standard_lock_acquire(engine->counts);
        listing = provider->listing;
        deadline = provider->withdrawal_deadline;
        weivel_standard_lock_release(engine->counts);
        if (deadline != 0 && listing > 0 && (earliest == 0 || deadline < earliest)) {
            earliest = deadline;
        }
    }
    weivel_standard_lock_release(engine->registry);
    return earliest;
}

void engine_announce_deadline(engine *engine) {
    int64_t earliest = earliest_deadline(engine);
    int changed;
    weivel_standard_lock_acquire(engine->registry);
    changed = engine->deadline_announced != (uint32_t)(earliest != 0) || engine->announced_deadline != earliest;
    engine->deadline_announced = (uint32_t)(earliest != 0);
    engine->announced_deadline = earliest;
    weivel_standard_lock_release(engine->registry);
    if (changed) {
        engine_record_deadline(engine, earliest != 0, earliest);
    }
}

static engine_outcome engine_next_deadline(weivel_standard_wire_engine *handle, int64_t *deadline) {
    engine *engine = ENGINE_OF(handle);
    int64_t earliest;
    if (engine == NULL || deadline == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    earliest = earliest_deadline(engine);
    *deadline = earliest;
    return earliest == 0 ? WEIVEL_STANDARD_WIRE_ENGINE_NONE : WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/** 1 when a withdrawn provider the connection still lists ran past its deadline at `now`. */
static int holds_a_provider_past_its_deadline(engine_connection *connection, int64_t now) {
    size_t at;
    int expired = 0;
    weivel_standard_lock_acquire(connection->lock);
    for (at = 0; !expired && connection->state != STATE_ENDED && at < connection->listed_count; at++) {
        engine_provider *provider = connection->listed[at];
        int64_t deadline;
        weivel_standard_lock_acquire(connection->engine->counts);
        deadline = provider->withdrawal_deadline;
        weivel_standard_lock_release(connection->engine->counts);
        expired = connection->listed_withdrawn[at] == 1 && deadline != 0 && deadline <= now;
    }
    weivel_standard_lock_release(connection->lock);
    return expired;
}

/** 1 when a connection's handshake or list ran out at `now`, or it holds a provider past its deadline. */
static int expired_at(engine_connection *connection, int64_t now) {
    int64_t deadline = deadline_of(connection);
    return (deadline != 0 && deadline <= now) || holds_a_provider_past_its_deadline(connection, now);
}

static engine_outcome engine_advance(weivel_standard_wire_engine *handle, int64_t now, uint32_t *pending) {
    engine *engine = ENGINE_OF(handle);
    engine_connection **connections;
    size_t count = 0;
    size_t at;
    if (engine == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    weivel_standard_lock_acquire(engine->registry);
    if (now > engine->now) {
        engine->now = now;
    }
    weivel_standard_lock_release(engine->registry);
    engine_resubmit_releases(engine);
    connections = engine_snapshot_connections(engine, NULL, &count);
    for (at = 0; at < count; at++) {
        if (expired_at(connections[at], now)) {
            engine_end_connection(engine, connections[at], WEIVEL_STANDARD_WIRE_ENGINE_WHY_DEADLINE,
                                  "a deadline passed");
        }
    }
    engine_release_snapshot(connections, count);
    engine_announce_deadline(engine);
    if (pending != NULL) {
        *pending = engine_pending(engine);
    }
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

static engine_outcome engine_mark_thread(weivel_standard_wire_engine *handle, uint32_t mark) {
    engine *engine = ENGINE_OF(handle);
    if (engine == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    engine_set_thread_marked(engine, mark != 0);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

#define AREA_FIRST_SHAPE (offsetof(weivel_standard_wire_engine_area, out_length) + sizeof(size_t))

/** 1 when a paused connection's queues are both below their low-water marks, which clears its pause. */
static int drained_below_low_water(engine *engine, engine_connection *connection) {
    int resumed = 0;
    weivel_standard_lock_acquire(connection->lock);
    weivel_standard_lock_acquire(engine->queue);
    if (connection->paused && connection->records <= engine->bounds.records_high / 2 &&
        connection->feed_frames <= engine->bounds.feed_frames_high / 2 &&
        engine_bounded_frames(connection) <= engine->bounds.frames_high / 2) {
        connection->paused = 0;
        resumed = 1;
    }
    weivel_standard_lock_release(engine->queue);
    weivel_standard_lock_release(connection->lock);
    return resumed;
}

void engine_signal(engine *engine, engine_connection *connection, uint32_t kind) {
    int signals;
    if (connection->signal == NULL) {
        engine_record_u64(engine, kind, NULL, connection->id);
        return;
    }
    weivel_standard_lock_acquire(connection->lock);
    signals = connection->state != STATE_ENDED;
    if (signals) {
        connection->runs_in_flight++;
    }
    weivel_standard_lock_release(connection->lock);
    if (signals) {
        connection->signal(connection->try_write_context, kind);
        engine_run_returned(connection);
    }
}

void engine_resume_if_drained(engine *engine, engine_connection *connection) {
    if (connection != NULL && drained_below_low_water(engine, connection)) {
        engine_signal(engine, connection, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RESUME);
    }
}

uint32_t engine_bounded_frames(const engine_connection *connection) {
    return connection->queued_frames - connection->owed_frames;
}

int engine_is_paused(engine_connection *connection) {
    int paused;
    weivel_standard_lock_acquire(connection->engine->queue);
    paused = connection->paused != 0;
    weivel_standard_lock_release(connection->engine->queue);
    return paused;
}

int engine_reading_paused(weivel_standard_wire_engine *handle, uint64_t id) {
    engine *engine = ENGINE_OF(handle);
    engine_connection *connection = engine == NULL ? NULL : engine_find_connection(engine, id);
    int paused;
    if (connection == NULL) {
        return 0;
    }
    paused = engine_is_paused(connection);
    engine_connection_release(connection);
    return paused;
}

static engine_outcome engine_records(weivel_standard_wire_engine *handle, weivel_standard_wire_engine_area *area,
                                     uint32_t *count, uint32_t *pending) {
    engine *engine = ENGINE_OF(handle);
    uint32_t moved = 0;
    engine_outcome outcome = WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    engine_connection *drained[64];
    size_t drained_count = 0;
    size_t at;
    if (engine == NULL || area == NULL || area->size < AREA_FIRST_SHAPE || area->out == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    area->out_length = 0;
    weivel_standard_lock_acquire(engine->queue);
    while (engine->records != NULL && drained_count < 64) {
        engine_record *record = engine->records;
        if (record->length > area->out_capacity - area->out_length) {
            if (moved == 0) {
                outcome = WEIVEL_STANDARD_WIRE_ENGINE_SPACE;
                if (count != NULL) {
                    *count = (uint32_t)record->length;
                }
            }
            break;
        }
        memcpy(area->out + area->out_length, record->bytes, record->length);
        area->out_length += record->length;
        engine->records = record->next;
        if (engine->records == NULL) {
            engine->records_tail = NULL;
        }
        engine->record_count--;
        if (record->owner != NULL) {
            record->owner->records--;
            drained[drained_count++] = record->owner;
        }
        weivel_standard_memory_release(record->made);
        weivel_standard_memory_release(record);
        moved++;
    }
    if (pending != NULL) {
        *pending = engine->record_count;
    }
    weivel_standard_lock_release(engine->queue);
    for (at = 0; at < drained_count; at++) {
        engine_resume_if_drained(engine, drained[at]);
        engine_connection_release(drained[at]);
    }
    if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_SPACE) {
        return outcome;
    }
    if (count != NULL) {
        *count = moved;
    }
    return moved == 0 ? WEIVEL_STANDARD_WIRE_ENGINE_NONE : WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

size_t engine_take_oversized_record(weivel_standard_wire_engine *handle, size_t limit, uint8_t *head, size_t capacity) {
    engine *engine = ENGINE_OF(handle);
    engine_record *record = NULL;
    engine_connection *owner = NULL;
    size_t copied = 0;
    weivel_standard_lock_acquire(engine->queue);
    if (engine->records != NULL && engine->records->length > limit) {
        record = engine->records;
        engine->records = record->next;
        if (engine->records == NULL) {
            engine->records_tail = NULL;
        }
        engine->record_count--;
        owner = record->owner;
        if (owner != NULL) {
            owner->records--;
        }
    }
    weivel_standard_lock_release(engine->queue);
    if (record == NULL) {
        return 0;
    }
    copied = record->length < capacity ? record->length : capacity;
    memcpy(head, record->bytes, copied);
    if (record->length < 4 || wire_get_u32(record->bytes) != WEIVEL_STANDARD_WIRE_ENGINE_RECORD_SERVE) {
        engine_references_undo(engine, record->made, record->made_count);
    }
    weivel_standard_memory_release(record->made);
    weivel_standard_memory_release(record);
    if (owner != NULL) {
        engine_resume_if_drained(engine, owner);
        engine_connection_release(owner);
    }
    return copied;
}

/* Calls defined in the other sources, gathered into the table. */
engine_outcome engine_contract_call(weivel_standard_wire_engine *, const char *, const weivel_standard_description *,
                                    weivel_standard_refusal *);
engine_outcome engine_export_call(weivel_standard_wire_engine *, const weivel_standard_host_export *, uint64_t *);
engine_outcome engine_provide_call(weivel_standard_wire_engine *, uint64_t,
                                   const weivel_standard_wire_engine_provider *, uint64_t *);
engine_outcome engine_withdraw_call(weivel_standard_wire_engine *, uint64_t);
engine_outcome engine_open_call(weivel_standard_wire_engine *, const weivel_standard_wire_engine_opening *,
                                uint64_t *);
engine_outcome engine_feed_call(weivel_standard_wire_engine *, uint64_t, const uint8_t *, size_t,
                                weivel_standard_wire_engine_area *, uint32_t *, uint32_t *);
engine_outcome engine_take_call(weivel_standard_wire_engine *, uint64_t, uint8_t *, size_t, size_t *, size_t *);
engine_outcome engine_writable_call(weivel_standard_wire_engine *, uint64_t);
engine_outcome engine_end_call(weivel_standard_wire_engine *, uint64_t, uint32_t, uint32_t *);
engine_outcome engine_adopt_call(weivel_standard_wire_engine *, const weivel_standard_wire_engine_adoption *,
                                 uint64_t *, uint64_t *);
engine_outcome engine_call_call(weivel_standard_wire_engine *, weivel_standard_wire_engine_area *, uint64_t,
                                uint32_t, uint64_t, uint64_t *);
engine_outcome engine_invoke_call(weivel_standard_wire_engine *, weivel_standard_wire_engine_area *, const void *,
                                  const weivel_standard_description *, uint32_t, uint64_t *);
engine_outcome engine_answer_call(weivel_standard_wire_engine *, weivel_standard_wire_engine_area *, uint64_t,
                                  uint32_t);
engine_outcome engine_release_call(weivel_standard_wire_engine *, uint64_t, uint32_t *);
engine_outcome engine_description_call(weivel_standard_wire_engine *, uint64_t,
                                       const weivel_standard_description **);
engine_outcome engine_stand_in_call_api(weivel_standard_wire_engine *, uint64_t, const void **);
int engine_is_stand_in_call(weivel_standard_wire_engine *, const void *);
engine_outcome engine_run_call(weivel_standard_wire_engine *, uint64_t, weivel_standard_wire_engine_area *,
                               uint32_t *);
engine_outcome engine_mirrored_call(weivel_standard_wire_engine *, uint64_t, uint32_t);
engine_outcome engine_forget_call(weivel_standard_wire_engine *, uint64_t);
engine_outcome engine_enter_serve_call(weivel_standard_wire_engine *, uint64_t, uint64_t *);
engine_outcome engine_leave_serve_call(weivel_standard_wire_engine *, uint64_t);

static const weivel_standard_wire_engine_functions FUNCTIONS = {
    (uint32_t)sizeof(weivel_standard_wire_engine_functions),
    WEIVEL_STANDARD_WIRE_ENGINE_VERSION,
    engine_create,
    engine_destroy,
    engine_advance,
    engine_next_deadline,
    engine_mark_thread,
    engine_records,
    engine_contract_call,
    engine_export_call,
    engine_provide_call,
    engine_withdraw_call,
    engine_open_call,
    engine_feed_call,
    engine_take_call,
    engine_writable_call,
    engine_end_call,
    engine_adopt_call,
    engine_call_call,
    engine_invoke_call,
    engine_answer_call,
    engine_release_call,
    engine_description_call,
    engine_stand_in_call_api,
    engine_is_stand_in_call,
    engine_run_call,
    engine_mirrored_call,
    engine_forget_call,
    engine_enter_serve_call,
    engine_leave_serve_call,
};

const weivel_standard_wire_engine_functions *weivel_standard_wire_engine_api(uint32_t version) {
    if (version < OLDEST_VERSION || version > WEIVEL_STANDARD_WIRE_ENGINE_VERSION) {
        return NULL;
    }
    return &FUNCTIONS;
}
