#include "engine_pair.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "wire_bytes.h"
#include "wire_engine_internal.h"

const uint8_t PAIR_SECRET[32] = {7, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, 13, 14, 15,
                                 16, 17, 18, 19, 20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 31};

static uint8_t next_nonce_seed = 1;

static void next_nonce(uint8_t nonce[WEIVEL_STANDARD_WIRE_ENGINE_NONCE_BYTES]) {
    size_t at;
    for (at = 0; at < WEIVEL_STANDARD_WIRE_ENGINE_NONCE_BYTES; at++) {
        nonce[at] = (uint8_t)(next_nonce_seed * 31u + at);
    }
    next_nonce_seed++;
}

/* Pipes. */

static int pipe_make(pair_pipe *pipe) {
    memset(pipe, 0, sizeof *pipe);
    pipe->lock = weivel_standard_lock_create();
    return pipe->lock != NULL;
}

static size_t pipe_write(void *context, const uint8_t *bytes, size_t length) {
    pair_pipe *pipe = context;
    if (pipe->on_write != NULL) {
        pipe->on_write(pipe->on_write_context, bytes, length);
    }
    weivel_standard_lock_acquire(pipe->lock);
    if (!pipe->closed) {
        if (pipe->length + length > pipe->capacity) {
            size_t capacity = (pipe->length + length) * 2;
            uint8_t *grown = realloc(pipe->bytes, capacity);
            if (grown == NULL) {
                weivel_standard_lock_release(pipe->lock);
                return 0;
            }
            pipe->bytes = grown;
            pipe->capacity = capacity;
        }
        memcpy(pipe->bytes + pipe->length, bytes, length);
        pipe->length += length;
        weivel_standard_lock_wake_waiters(pipe->lock);
    }
    weivel_standard_lock_release(pipe->lock);
    return length;
}

static void pipe_close(pair_pipe *pipe) {
    weivel_standard_lock_acquire(pipe->lock);
    pipe->closed = 1;
    weivel_standard_lock_wake_waiters(pipe->lock);
    weivel_standard_lock_release(pipe->lock);
}

/** Takes what the pipe holds, waiting for some; NULL once it is closed and empty. */
static uint8_t *pipe_take(pair_pipe *pipe, size_t *length) {
    uint8_t *taken = NULL;
    weivel_standard_lock_acquire(pipe->lock);
    while (pipe->length == 0 && !pipe->closed) {
        weivel_standard_lock_wait(pipe->lock);
    }
    if (pipe->length > 0) {
        taken = malloc(pipe->length);
        if (taken != NULL) {
            memcpy(taken, pipe->bytes, pipe->length);
            *length = pipe->length;
            pipe->length = 0;
        }
    }
    weivel_standard_lock_release(pipe->lock);
    return taken;
}

/* The pool. */

typedef struct pool_call {
    pair_side *side;
    uint64_t run;
} pool_call;

static void run_on_pool(void *argument) {
    pool_call *call = argument;
    call->side->api->run(call->side->engine, call->run, NULL, NULL);
    free(call);
}

static int submit(void *context, uint64_t run, uint32_t blocking) {
    pair_side *side = context;
    pool_call *call;
    int started = 0;
    int drops;
    (void)blocking;
    weivel_standard_lock_acquire(side->lock);
    side->calls_while_destroying += (uint32_t)side->destroying;
    drops = side->drops_runs;
    side->dropped_runs += (uint32_t)drops;
    weivel_standard_lock_release(side->lock);
    if (drops) {
        return 1;
    }
    call = malloc(sizeof *call);
    if (call == NULL) {
        return 0;
    }
    call->side = side;
    call->run = run;
    weivel_standard_lock_acquire(side->lock);
    if (side->thread_count < PAIR_MOST_THREADS && (side->ceiling == 0 || side->thread_count < side->ceiling)) {
        started = thread_start(&side->threads[side->thread_count], run_on_pool, call);
        side->thread_count += (size_t)started;
    }
    weivel_standard_lock_release(side->lock);
    if (!started) {
        free(call);
    }
    return started;
}

/* Records. */

static void wake(void *context) {
    pair_side *side = context;
    weivel_standard_lock_acquire(side->lock);
    side->calls_while_destroying += (uint32_t)side->destroying;
    side->woken = 1;
    weivel_standard_lock_wake_waiters(side->lock);
    weivel_standard_lock_release(side->lock);
}

/** Skips a record's text; answers where it ends. */
static const uint8_t *past_text(const uint8_t *at) {
    return at + 4 + wire_get_u32(at);
}

/** Keeps every entry a MIRROR record names, with its capability and the mirror it belongs to. Under the side's lock. */
static void keep_entries(pair_side *side, const uint8_t *record) {
    const uint8_t *at = past_text(past_text(record + 24));
    uint32_t count = wire_get_u32(at);
    uint32_t entry;
    at += 4;
    side->mirror_group_count++;
    side->first_of_last_mirror = side->mirror_count;
    for (entry = 0; entry < count && side->mirror_count < PAIR_MOST_MIRRORS; entry++) {
        uint32_t length = wire_get_u32(at + 8);
        uint32_t operations;
        size_t kept = length < sizeof side->mirror_capabilities[0] ? length : sizeof side->mirror_capabilities[0] - 1;
        memcpy(side->mirror_capabilities[side->mirror_count], at + 12, kept);
        side->mirror_capabilities[side->mirror_count][kept] = 0;
        side->mirrors[side->mirror_count] = wire_get_u64(at);
        side->mirror_groups[side->mirror_count++] = wire_get_u64(record + 16);
        at += 12 + length;
        operations = wire_get_u32(at);
        at += 4 + (operations + 7u) / 8u;
    }
}

/** Counted once the side and its `on_record` acted, so a test awaiting the count reads what they set. */
static void count_acted(pair_side *side, uint32_t kind) {
    weivel_standard_lock_acquire(side->lock);
    if (kind < sizeof side->acted_counts / sizeof side->acted_counts[0]) {
        side->acted_counts[kind]++;
    }
    weivel_standard_lock_release(side->lock);
}

/** The text at `from`, its length before its bytes, cut to what `to` holds. */
static void copy_text(char *to, size_t capacity, const uint8_t *from) {
    size_t length = wire_get_u32(from);
    if (length >= capacity) {
        length = capacity - 1;
    }
    memcpy(to, from + 4, length);
    to[length] = 0;
}

static void act_on_record(pair_side *side, const uint8_t *record) {
    uint32_t kind = wire_get_u32(record);
    weivel_standard_lock_acquire(side->lock);
    if (kind < sizeof side->record_counts / sizeof side->record_counts[0]) {
        side->record_counts[kind]++;
    }
    if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR) {
        keep_entries(side, record);
    } else if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LISTED) {
        side->listed_providers = wire_get_u32(record + 16);
    } else if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_WITHDRAWN && side->withdrawn_count < PAIR_MOST_MIRRORS) {
        side->withdrawn[side->withdrawn_count++] = wire_get_u64(record + 8);
    } else if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_PROVIDER_IDLE) {
        side->idle_provider = wire_get_u64(record + 8);
    } else if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ENDED) {
        side->ended_why = wire_get_u32(record + 16);
        copy_text(side->ended_detail, sizeof side->ended_detail, record + 20);
    } else if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LOG) {
        copy_text(side->last_log, sizeof side->last_log, record + 12);
    }
    weivel_standard_lock_release(side->lock);
    if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR) {
        size_t entry;
        for (entry = side->first_of_last_mirror; side->mirror_outcome != 0 && entry < side->mirror_count; entry++) {
            side->api->stand_in(side->engine, side->mirrors[entry], &side->stand_ins[entry]);
        }
        side->api->mirrored(side->engine, wire_get_u64(record + 16), side->mirror_outcome == 0
                                                                         ? WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_ACTIVE
                                                                         : side->mirror_outcome);
    } else if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_WITHDRAWN && side->forgets) {
        side->api->forget(side->engine, wire_get_u64(record + 8));
    } else if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ENDED && wire_get_u64(record + 8) == side->connection) {
        pipe_close(side->outgoing);
    }
    if (side->on_record != NULL) {
        side->on_record(side, record);
    }
    count_acted(side, kind);
}

static void drain(void *argument) {
    pair_side *side = argument;
    uint8_t *out = malloc(64 * 1024);
    weivel_standard_wire_engine_area area;
    memset(&area, 0, sizeof area);
    area.size = (uint32_t)sizeof area;
    area.out = out;
    area.out_capacity = 64 * 1024;
    for (;;) {
        uint32_t count = 0;
        uint32_t pending = 0;
        weivel_standard_lock_acquire(side->lock);
        while (!side->woken && !side->stopping) {
            weivel_standard_lock_wait(side->lock);
        }
        side->woken = 0;
        if (side->stopping) {
            weivel_standard_lock_release(side->lock);
            break;
        }
        weivel_standard_lock_release(side->lock);
        while (side->api->records(side->engine, &area, &count, &pending) == WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
            size_t at = 0;
            while (at < area.out_length) {
                act_on_record(side, area.out + at);
                at += wire_get_u32(area.out + at + 4);
            }
        }
    }
    free(out);
}

/** Feeds what the other side writes until its pipe closes, then ends the connection. */
static void pump(void *argument) {
    pair_side *side = argument;
    for (;;) {
        size_t length = 0;
        uint8_t *bytes = pipe_take(side->incoming, &length);
        weivel_standard_wire_engine_outcome outcome;
        if (bytes == NULL) {
            side->api->end(side->engine, side->connection, WEIVEL_STANDARD_WIRE_ENGINE_WHY_HOST, NULL);
            break;
        }
        outcome = side->api->feed(side->engine, side->connection, bytes, length, NULL, NULL, NULL);
        free(bytes);
        if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_ENDED) {
            break;
        }
    }
}

static int side_make(pair_side *side, pair_pipe *outgoing, pair_pipe *incoming,
                     const weivel_standard_wire_engine_bounds *bounds, uint64_t seed) {
    weivel_standard_wire_engine_options options;
    memset(side, 0, sizeof *side);
    side->api = weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    side->lock = weivel_standard_lock_create();
    side->outgoing = outgoing;
    side->incoming = incoming;
    if (side->api == NULL || side->lock == NULL) {
        return 0;
    }
    memset(&options, 0, sizeof options);
    options.size = (uint32_t)sizeof options;
    options.version = WEIVEL_STANDARD_WIRE_ENGINE_VERSION;
    options.bounds = bounds;
    options.wake = wake;
    options.wake_context = side;
    options.submit = submit;
    options.submit_context = side;
    options.seed = seed;
    if (side->api->create(&options, &side->engine) != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        return 0;
    }
    return thread_start(&side->drain, drain, side);
}

int pair_make_bounded(pair *made, const weivel_standard_wire_engine_bounds *exporter_bounds,
                      const weivel_standard_wire_engine_bounds *importer_bounds) {
    memset(made, 0, sizeof *made);
    if (!pipe_make(&made->to_importer) || !pipe_make(&made->to_exporter)) {
        return 0;
    }
    return side_make(&made->exporter, &made->to_importer, &made->to_exporter, exporter_bounds, 0x1111) &&
           side_make(&made->importer, &made->to_exporter, &made->to_importer, importer_bounds, 0x2222);
}

int pair_make(pair *made, const weivel_standard_wire_engine_bounds *bounds) {
    return pair_make_bounded(made, bounds, bounds);
}

uint64_t pair_mirror_named(pair_side *side, const char *capability) {
    uint64_t found = 0;
    size_t at;
    weivel_standard_lock_acquire(side->lock);
    for (at = 0; at < side->mirror_count; at++) {
        if (strcmp(side->mirror_capabilities[at], capability) == 0) {
            found = side->mirrors[at];
        }
    }
    weivel_standard_lock_release(side->lock);
    return found;
}

static int open_side(pair_side *side, uint32_t role, uint64_t export_id, const uint8_t *secret) {
    weivel_standard_wire_engine_opening opening;
    uint8_t nonce[WEIVEL_STANDARD_WIRE_ENGINE_NONCE_BYTES];
    next_nonce(nonce);
    memset(&opening, 0, sizeof opening);
    opening.size = (uint32_t)sizeof opening;
    opening.role = role;
    opening.export_id = export_id;
    opening.secret = secret;
    opening.secret_length = 32;
    opening.nonce = nonce;
    opening.try_write = pipe_write;
    opening.try_write_context = side->outgoing;
    return side->api->open(side->engine, &opening, &side->connection) == WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

int pair_open(pair *made, const uint8_t *exporter_secret, const uint8_t *importer_secret) {
    if (!open_side(&made->exporter, WEIVEL_STANDARD_WIRE_ENGINE_ROLE_ACCEPTED, made->exporter.export_id,
                   exporter_secret) ||
        !open_side(&made->importer, WEIVEL_STANDARD_WIRE_ENGINE_ROLE_CONNECTED, 0, importer_secret)) {
        return 0;
    }
    made->exporter.pump_started = thread_start(&made->exporter.pump, pump, &made->exporter);
    made->importer.pump_started = thread_start(&made->importer.pump, pump, &made->importer);
    return made->exporter.pump_started && made->importer.pump_started;
}

uint32_t pair_records(pair_side *side, uint32_t kind) {
    uint32_t count;
    weivel_standard_lock_acquire(side->lock);
    count = side->record_counts[kind];
    weivel_standard_lock_release(side->lock);
    return count;
}

static uint32_t acted_records(pair_side *side, uint32_t kind) {
    uint32_t count;
    weivel_standard_lock_acquire(side->lock);
    count = side->acted_counts[kind];
    weivel_standard_lock_release(side->lock);
    return count;
}

int pair_await_records(pair_side *side, uint32_t kind, uint32_t count) {
    time_t deadline = time(NULL) + 10;
    while (acted_records(side, kind) < count) {
        if (time(NULL) > deadline) {
            return 0;
        }
        sleep_milliseconds(1);
    }
    return 1;
}

static void stop_side(pair_side *side) {
    size_t at;
    if (side->pump_started) {
        thread_join(&side->pump);
    }
    for (at = 0;; at++) {
        size_t count;
        weivel_standard_lock_acquire(side->lock);
        count = side->thread_count;
        weivel_standard_lock_release(side->lock);
        if (at >= count) {
            break;
        }
        thread_join(&side->threads[at]);
    }
    weivel_standard_lock_acquire(side->lock);
    side->stopping = 1;
    weivel_standard_lock_wake_waiters(side->lock);
    weivel_standard_lock_release(side->lock);
    thread_join(&side->drain);
}

static uint32_t dropped_runs(pair_side *side) {
    uint32_t count;
    weivel_standard_lock_acquire(side->lock);
    count = side->dropped_runs;
    weivel_standard_lock_release(side->lock);
    return count;
}

int pair_await_dropped(pair_side *side, uint32_t count) {
    time_t deadline = time(NULL) + 10;
    while (dropped_runs(side) < count) {
        if (time(NULL) > deadline) {
            return 0;
        }
        sleep_milliseconds(1);
    }
    return 1;
}

static size_t releases_held_back(pair_side *side) {
    engine_connection *connection = engine_find_connection(ENGINE_OF(side->engine), side->connection);
    const engine_entry *entry;
    size_t count = 0;
    if (connection == NULL) {
        return 0;
    }
    weivel_standard_lock_acquire(connection->lock);
    for (entry = connection->entries; entry != NULL; entry = entry->next) {
        count += entry->released;
    }
    weivel_standard_lock_release(connection->lock);
    engine_connection_release(connection);
    return count;
}

int pair_await_held_back(pair_side *side, size_t count) {
    time_t deadline = time(NULL) + 10;
    while (releases_held_back(side) < count) {
        if (time(NULL) > deadline) {
            return 0;
        }
        sleep_milliseconds(1);
    }
    return 1;
}

void pair_cut(pair *made) {
    pipe_close(&made->to_importer);
    pipe_close(&made->to_exporter);
}

void pair_end(pair *made) {
    pair_cut(made);
    pair_await_records(&made->exporter, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ENDED, 1);
    pair_await_records(&made->importer, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ENDED, 1);
}

static void mark_destroying(pair_side *side) {
    weivel_standard_lock_acquire(side->lock);
    side->destroying = 1;
    weivel_standard_lock_release(side->lock);
}

void pair_free(pair *made) {
    pipe_close(&made->to_importer);
    pipe_close(&made->to_exporter);
    stop_side(&made->exporter);
    stop_side(&made->importer);
    mark_destroying(&made->exporter);
    mark_destroying(&made->importer);
    made->exporter.api->destroy(made->exporter.engine);
    made->importer.api->destroy(made->importer.engine);
    weivel_standard_lock_destroy(made->exporter.lock);
    weivel_standard_lock_destroy(made->importer.lock);
    weivel_standard_lock_destroy(made->to_importer.lock);
    weivel_standard_lock_destroy(made->to_exporter.lock);
    free(made->to_importer.bytes);
    free(made->to_exporter.bytes);
}
