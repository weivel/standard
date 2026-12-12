#include "wire_engine_internal.h"

#include "allocation.h"

#include <string.h>

static const char NOT_HELD[] = "the definition this program handed across is no longer held";
static const char NOT_OFFERED[] = "the definition across does not offer this operation";

static int offers(const engine_stand_in *stand_in, size_t operation) {
    return stand_in->offered == NULL || (stand_in->offered[operation / 8] >> (operation % 8)) & 1u;
}

/**
 * Counts a call in while the stand-in is held, as one step under the lock its release takes (S1), and holds its
 * connection for the call.
 */
static int count_call_in(engine_stand_in *stand_in, engine_connection **connection) {
    int held;
    weivel_standard_lock_acquire(stand_in->engine->counts);
    held = stand_in->held != 0 && stand_in->connection != NULL;
    if (held) {
        stand_in->calls++;
        *connection = stand_in->connection;
        (*connection)->references++;
    }
    weivel_standard_lock_release(stand_in->engine->counts);
    return held;
}

/** Counts a call out; the last one out retires a stand-in whose holdings reached 0 during it. */
static void count_call_out(engine_stand_in *stand_in, engine_connection *connection) {
    int retires;
    weivel_standard_lock_acquire(stand_in->engine->counts);
    stand_in->calls--;
    retires = stand_in->calls == 0 && stand_in->retire_when_idle;
    weivel_standard_lock_release(stand_in->engine->counts);
    weivel_standard_lock_wake_waiters(stand_in->engine->counts);
    if (retires) {
        engine_stand_in_retire_idle(connection, stand_in);
    }
    engine_connection_release(connection);
}

engine_connection *engine_stand_in_connection(engine_stand_in *stand_in) {
    engine_connection *connection;
    weivel_standard_lock_acquire(stand_in->engine->counts);
    connection = stand_in->connection;
    if (connection != NULL) {
        connection->references++;
    }
    weivel_standard_lock_release(stand_in->engine->counts);
    return connection;
}

static weivel_status refuse(engine_stand_in *stand_in, size_t operation, void **arguments, const char *detail) {
    const weivel_standard_described_operation *described = &stand_in->shape->description->operations[operation];
    if (engine_takes_refusal(stand_in->shape, operation)) {
        void *refusal = NULL;
        memcpy(&refusal, arguments[described->parameter_count - 2], sizeof refusal);
        engine_fill_refusal(stand_in->shape, operation, refusal, detail);
    }
    return WEIVEL_STATUS_REFUSED;
}

/** What every closure of a stand-in calls: the call across, or a refusal once it was let go. */
static weivel_status answer_call(void *context, size_t operation, void **arguments) {
    engine_stand_in *stand_in = context;
    int answers = stand_in->shape->description->operations[operation].returns ==
                  (uint32_t)WEIVEL_STANDARD_DESCRIBED_STATUS;
    engine_connection *connection = NULL;
    weivel_status status;
    if (!answers) {
        connection = engine_stand_in_connection(stand_in);
        engine_stand_in_call(stand_in, connection, operation, arguments);
        engine_connection_release(connection);
        return WEIVEL_STATUS_OK;
    }
    if (!offers(stand_in, operation)) {
        return refuse(stand_in, operation, arguments, NOT_OFFERED);
    }
    if (!count_call_in(stand_in, &connection)) {
        return refuse(stand_in, operation, arguments, NOT_HELD);
    }
    status = engine_stand_in_call(stand_in, connection, operation, arguments);
    count_call_out(stand_in, connection);
    return status;
}

static void free_stand_in(engine_stand_in *stand_in) {
    if (stand_in->counted_in_shape) {
        weivel_standard_lock_acquire(stand_in->engine->counts);
        stand_in->shape->users--;
        weivel_standard_lock_release(stand_in->engine->counts);
    }
    size_t at;
    weivel_standard_closures_release(stand_in->closures);
    for (at = 0; at < stand_in->kept_count; at++) {
        weivel_standard_wire_storage_release(stand_in->kept[at]);
    }
    weivel_standard_memory_release(stand_in->kept);
    weivel_standard_memory_release(stand_in->offered);
    weivel_standard_memory_release(stand_in->host);
    while (stand_in->holdings != NULL) {
        engine_holding *holding = stand_in->holdings;
        stand_in->holdings = holding->next;
        weivel_standard_memory_release(holding);
    }
    weivel_standard_memory_release(stand_in);
}

static int lay_out(engine_stand_in *stand_in) {
    return weivel_standard_closures_lay_out(stand_in->shape->description, stand_in->shape->signatures, answer_call,
                                            stand_in, &stand_in->closures, &stand_in->definition, NULL) == WEIVEL_STATUS_OK;
}

/** Counts a stand-in against the program's bound of those kept until destroy; 0 past it. */
static int keep(engine *engine, engine_stand_in *stand_in) {
    int kept = 0;
    weivel_standard_lock_acquire(engine->counts);
    if (engine->kept_stand_in_count < engine->bounds.kept_stand_ins) {
        stand_in->next_kept = engine->kept_stand_ins;
        engine->kept_stand_ins = stand_in;
        engine->kept_stand_in_count++;
        kept = 1;
    }
    weivel_standard_lock_release(engine->counts);
    return kept;
}

/** Takes a pooled stand-in of `shape` out of the pool, counted kept again; NULL when the pool holds none. */
static engine_stand_in *take_pooled(engine *engine, engine_shape *shape) {
    engine_stand_in **link;
    engine_stand_in *found = NULL;
    weivel_standard_lock_acquire(engine->counts);
    if (engine->kept_stand_in_count < engine->bounds.kept_stand_ins) {
        for (link = &engine->pooled_stand_ins; *link != NULL; link = &(*link)->next_kept) {
            if ((*link)->shape == shape) {
                found = *link;
                *link = found->next_kept;
                engine->pooled_stand_in_count--;
                found->pooled = 0;
                found->held = 1;
                found->shape->users++;
                found->counted_in_shape = 1;
                found->next_kept = engine->kept_stand_ins;
                engine->kept_stand_ins = found;
                engine->kept_stand_in_count++;
                break;
            }
        }
    }
    weivel_standard_lock_release(engine->counts);
    return found;
}

/** Sets a pooled stand-in's offered operations afresh; 0 once memory ran out. */
static int offer_again(engine_stand_in *stand_in, const uint8_t *offered) {
    size_t mask_length = (stand_in->shape->operation_count + 7) / 8;
    weivel_standard_memory_release(stand_in->offered);
    stand_in->offered = NULL;
    if (offered == NULL || mask_length == 0) {
        return 1;
    }
    stand_in->offered = weivel_standard_memory_allocate(mask_length);
    if (stand_in->offered == NULL) {
        return 0;
    }
    memcpy(stand_in->offered, offered, mask_length);
    return 1;
}

engine_stand_in *engine_stand_in_make(engine *engine, engine_shape *shape, uint32_t backend,
                                      const uint8_t *offered) {
    engine_stand_in *stand_in = take_pooled(engine, shape);
    size_t mask_length = (shape->operation_count + 7) / 8;
    if (stand_in != NULL) {
        stand_in->backend = backend;
        if (offer_again(stand_in, offered)) {
            return stand_in;
        }
        engine_stand_in_let_go(stand_in);
        return NULL;
    }
    stand_in = weivel_standard_memory_allocate_zeroed(1, sizeof *stand_in);
    if (stand_in == NULL) {
        return NULL;
    }
    stand_in->engine = engine;
    stand_in->shape = shape;
    weivel_standard_lock_acquire(engine->counts);
    shape->users++;
    weivel_standard_lock_release(engine->counts);
    stand_in->counted_in_shape = 1;
    stand_in->backend = backend;
    stand_in->held = 1;
    if (offered != NULL && mask_length > 0) {
        stand_in->offered = weivel_standard_memory_allocate(mask_length);
        if (stand_in->offered == NULL) {
            free_stand_in(stand_in);
            return NULL;
        }
        memcpy(stand_in->offered, offered, mask_length);
    }
    if (!lay_out(stand_in) || !keep(engine, stand_in)) {
        free_stand_in(stand_in);
        return NULL;
    }
    return stand_in;
}

void engine_stand_in_let_go(engine_stand_in *stand_in) {
    weivel_standard_lock_acquire(stand_in->engine->counts);
    stand_in->held = 0;
    weivel_standard_lock_release(stand_in->engine->counts);
}

/** The most retired stand-ins pooled; past it the longest retired is freed, long out of any call. */
#define POOL_MOST_STAND_INS 256u

static void free_kept_answers(engine_stand_in *stand_in) {
    size_t at;
    for (at = 0; at < stand_in->kept_count; at++) {
        weivel_standard_wire_storage_release(stand_in->kept[at]);
    }
    weivel_standard_memory_release(stand_in->kept);
    stand_in->kept = NULL;
    stand_in->kept_count = 0;
    stand_in->kept_capacity = 0;
    stand_in->kept_bytes = 0;
}

/** Unlinks the pool's oldest entry when it is past its bound; the caller holds the counts lock. */
static engine_stand_in *trim_pool(engine *engine) {
    engine_stand_in **link;
    if (engine->pooled_stand_in_count <= POOL_MOST_STAND_INS) {
        return NULL;
    }
    for (link = &engine->pooled_stand_ins; (*link)->next_kept != NULL; link = &(*link)->next_kept) {
    }
    {
        engine_stand_in *oldest = *link;
        *link = NULL;
        engine->pooled_stand_in_count--;
        return oldest;
    }
}

void engine_stand_in_retire(engine_stand_in *stand_in) {
    engine *engine = stand_in->engine;
    engine_stand_in **link;
    engine_stand_in *trimmed;
    free_kept_answers(stand_in);
    while (stand_in->holdings != NULL) {
        engine_holding *holding = stand_in->holdings;
        stand_in->holdings = holding->next;
        weivel_standard_memory_release(holding);
    }
    weivel_standard_lock_acquire(engine->counts);
    for (link = &engine->kept_stand_ins; *link != NULL; link = &(*link)->next_kept) {
        if (*link == stand_in) {
            *link = stand_in->next_kept;
            engine->kept_stand_in_count--;
            break;
        }
    }
    stand_in->held = 0;
    stand_in->connection = NULL;
    stand_in->count = 0;
    stand_in->retire_when_idle = 0;
    stand_in->pooled = 1;
    stand_in->shape->users--;
    stand_in->counted_in_shape = 0;
    stand_in->next_kept = engine->pooled_stand_ins;
    engine->pooled_stand_ins = stand_in;
    engine->pooled_stand_in_count++;
    trimmed = trim_pool(engine);
    weivel_standard_lock_release(engine->counts);
    if (trimmed != NULL) {
        free_stand_in(trimmed);
    }
}

void engine_stand_ins_free_pooled(engine *engine, const engine_shape *shape) {
    engine_stand_in **link;
    engine_stand_in *freed = NULL;
    weivel_standard_lock_acquire(engine->counts);
    link = &engine->pooled_stand_ins;
    while (*link != NULL) {
        engine_stand_in *stand_in = *link;
        if (stand_in->shape == shape) {
            *link = stand_in->next_kept;
            engine->pooled_stand_in_count--;
            stand_in->next_kept = freed;
            freed = stand_in;
        } else {
            link = &stand_in->next_kept;
        }
    }
    weivel_standard_lock_release(engine->counts);
    while (freed != NULL) {
        engine_stand_in *stand_in = freed;
        freed = stand_in->next_kept;
        free_stand_in(stand_in);
    }
}

void engine_stand_ins_free(engine *engine) {
    while (engine->kept_stand_ins != NULL) {
        engine_stand_in *stand_in = engine->kept_stand_ins;
        engine->kept_stand_ins = stand_in->next_kept;
        free_stand_in(stand_in);
    }
    while (engine->pooled_stand_ins != NULL) {
        engine_stand_in *stand_in = engine->pooled_stand_ins;
        engine->pooled_stand_ins = stand_in->next_kept;
        free_stand_in(stand_in);
    }
    engine->kept_stand_in_count = 0;
    engine->pooled_stand_in_count = 0;
}

int engine_stand_in_owns(engine *engine, const void *definition, engine_stand_in **found) {
    engine_stand_in *stand_in;
    weivel_standard_lock_acquire(engine->counts);
    for (stand_in = engine->kept_stand_ins; stand_in != NULL && stand_in->definition != definition;
         stand_in = stand_in->next_kept) {
    }
    weivel_standard_lock_release(engine->counts);
    if (found != NULL) {
        *found = stand_in;
    }
    return stand_in != NULL;
}

int engine_is_stand_in_call(weivel_standard_wire_engine *handle, const void *definition) {
    engine *engine = ENGINE_OF(handle);
    return engine != NULL && definition != NULL && engine_stand_in_owns(engine, definition, NULL);
}
