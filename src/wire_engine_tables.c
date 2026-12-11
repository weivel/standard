#include "wire_engine_internal.h"

#include "allocation.h"
#include "wire_bytes.h"

#include <string.h>

/**
 * @file
 * Each connection's reference tables (spec 9.3): what this side handed across (entries) and what it stands in for
 * (stand-ins, received handles and held answers), the counts of definitions and the holdings each call made, and the
 * codec's handles over them. Every function here takes the connection's lock itself unless it says the caller holds
 * it, and sends no frame while holding it.
 */

/** A RELEASE frame owed, collected under the lock and sent after it. */
typedef struct owed_release {
    uint64_t id;
    uint64_t call;
    uint32_t count;
} owed_release;

typedef struct owed_releases {
    owed_release *items;
    size_t count;
    size_t capacity;
} owed_releases;

static void owe(owed_releases *owed, uint64_t id, uint64_t call, uint32_t count) {
    if (owed->count == owed->capacity) {
        size_t capacity = owed->capacity == 0 ? 8 : owed->capacity * 2;
        owed_release *grown = weivel_standard_memory_reallocate(owed->items, capacity * sizeof *grown);
        if (grown == NULL) {
            return;
        }
        owed->items = grown;
        owed->capacity = capacity;
    }
    owed->items[owed->count].id = id;
    owed->items[owed->count].call = call;
    owed->items[owed->count].count = count;
    owed->count++;
}

static void pay(engine_connection *connection, owed_releases *owed) {
    size_t at;
    for (at = 0; at < owed->count; at++) {
        engine_send_release(connection, owed->items[at].id, owed->items[at].call, owed->items[at].count);
    }
    weivel_standard_memory_release(owed->items);
    owed->items = NULL;
    owed->count = 0;
}

void engine_send_release(engine_connection *connection, uint64_t id, uint64_t call, uint32_t count) {
    weivel_standard_wire_buffer frame;
    engine_frame_begin(&frame, WEIVEL_STANDARD_WIRE_RELEASE, 0, 0, WEIVEL_STATUS_OK);
    engine_put_u64(&frame, id);
    engine_put_u64(&frame, call & ~ENGINE_OWN_CALL);
    engine_put_u32(&frame, count);
    engine_send(connection, &frame, 1);
}

/* Holdings. */

static engine_holding *holding_of(engine_holding **holdings, uint64_t call, int make) {
    engine_holding *holding;
    for (holding = *holdings; holding != NULL; holding = holding->next) {
        if (holding->call == call) {
            return holding;
        }
    }
    if (!make) {
        return NULL;
    }
    holding = weivel_standard_memory_allocate_zeroed(1, sizeof *holding);
    if (holding != NULL) {
        holding->call = call;
        holding->next = *holdings;
        *holdings = holding;
    }
    return holding;
}

/** Subtracts `count` holdings of `call`; 0 when the call holds fewer. */
static int subtract_holding(engine_holding **holdings, uint64_t call, uint32_t count) {
    engine_holding **link;
    for (link = holdings; *link != NULL; link = &(*link)->next) {
        engine_holding *holding = *link;
        if (holding->call == call) {
            if (holding->count < count) {
                return 0;
            }
            holding->count -= count;
            if (holding->count == 0) {
                *link = holding->next;
                weivel_standard_memory_release(holding);
            }
            return 1;
        }
    }
    return 0;
}

static void free_holdings(engine_holding **holdings) {
    while (*holdings != NULL) {
        engine_holding *holding = *holdings;
        *holdings = holding->next;
        weivel_standard_memory_release(holding);
    }
}

/* Lookups; the caller holds the connection's lock. */

engine_entry *engine_entry_find(engine_connection *connection, uint64_t id) {
    engine_entry *entry;
    for (entry = connection->entries; entry != NULL && entry->id != id; entry = entry->next) {
    }
    return entry;
}

engine_stand_in *engine_stand_in_find(engine_connection *connection, uint64_t id) {
    engine_stand_in *stand_in;
    for (stand_in = connection->stand_ins; stand_in != NULL && stand_in->target != id;
         stand_in = stand_in->next_on_connection) {
    }
    return stand_in;
}

static engine_entry *definition_entry_of(engine_connection *connection, const void *pointer,
                                         const engine_shape *shape) {
    engine_entry *entry;
    for (entry = connection->entries; entry != NULL; entry = entry->next) {
        if (entry->thing == THING_DEFINITION && entry->pointer == pointer && entry->shape == shape) {
            return entry;
        }
    }
    return NULL;
}

void engine_entry_unlink(engine_connection *connection, engine_entry *entry) {
    engine_entry **link;
    for (link = &connection->entries; *link != NULL; link = &(*link)->next) {
        if (*link == entry) {
            *link = entry->next;
            connection->entry_count--;
            return;
        }
    }
}

void engine_entry_free(engine_entry *entry) {
    free_holdings(&entry->holdings);
    weivel_standard_memory_release(entry->storages);
    weivel_standard_memory_release(entry->carried);
    weivel_standard_memory_release(entry);
}

static void unlink_stand_in(engine_connection *connection, engine_stand_in *stand_in) {
    engine_stand_in **link;
    for (link = &connection->stand_ins; *link != NULL; link = &(*link)->next_on_connection) {
        if (*link == stand_in) {
            *link = stand_in->next_on_connection;
            connection->stand_in_count--;
            return;
        }
    }
}

/**
 * Collects the RELEASE frames owed for holdings of stand-ins attached to `target`, the local object they were handed
 * to, which is gone. The caller holds the lock.
 */
static void collect_attached(engine_connection *connection, uint64_t target, owed_releases *owed,
                             engine_stand_in **emptied, size_t *emptied_count, size_t emptied_capacity) {
    engine_stand_in *stand_in;
    for (stand_in = connection->stand_ins; stand_in != NULL; stand_in = stand_in->next_on_connection) {
        engine_holding **link = &stand_in->holdings;
        while (*link != NULL) {
            engine_holding *holding = *link;
            if (holding->attached_to == target && target != 0) {
                owe(owed, stand_in->target, holding->call, holding->count);
                stand_in->count -= holding->count;
                *link = holding->next;
                weivel_standard_memory_release(holding);
            } else {
                link = &holding->next;
            }
        }
        if (stand_in->count == 0 && *emptied_count < emptied_capacity) {
            emptied[(*emptied_count)++] = stand_in;
        }
    }
}

/** Frees stand-ins whose count reached 0 with no call in flight. The caller holds the lock. */
static size_t retire_emptied(engine_connection *connection, engine_stand_in **emptied, size_t count,
                             uint64_t *retired) {
    size_t at;
    size_t retired_count = 0;
    for (at = 0; at < count; at++) {
        engine_stand_in *stand_in = emptied[at];
        int idle;
        weivel_standard_lock_acquire(connection->engine->counts);
        idle = stand_in->calls == 0 && stand_in->count == 0 && stand_in->held;
        if (idle) {
            stand_in->held = 0;
        }
        weivel_standard_lock_release(connection->engine->counts);
        if (idle) {
            unlink_stand_in(connection, stand_in);
            retired[retired_count++] = stand_in->reference;
        }
    }
    return retired_count;
}

void engine_release_attached(engine_connection *connection, uint64_t target) {
    owed_releases owed = {NULL, 0, 0};
    engine_stand_in *emptied[256];
    uint64_t retired[256];
    size_t emptied_count = 0;
    size_t retired_count;
    size_t at;
    weivel_standard_lock_acquire(connection->lock);
    collect_attached(connection, target, &owed, emptied, &emptied_count, 256);
    retired_count = retire_emptied(connection, emptied, emptied_count, retired);
    weivel_standard_lock_release(connection->lock);
    pay(connection, &owed);
    for (at = 0; at < retired_count; at++) {
        engine_release_attached(connection, retired[at]);
    }
}

/** Ends a stand-in's holdings; at 0 with no call in flight it is let go and what was handed to it is released. */
void engine_stand_in_subtract(engine_connection *connection, engine_stand_in *stand_in, uint64_t call,
                              uint32_t count, int send) {
    engine_stand_in *emptied[1];
    uint64_t retired[1];
    size_t retired_count = 0;
    weivel_standard_lock_acquire(connection->lock);
    if (subtract_holding(&stand_in->holdings, call, count) && stand_in->count >= count) {
        stand_in->count -= count;
        if (stand_in->count == 0) {
            emptied[0] = stand_in;
            retired_count = retire_emptied(connection, emptied, 1, retired);
        }
    } else {
        send = 0;
    }
    weivel_standard_lock_release(connection->lock);
    if (send) {
        engine_send_release(connection, stand_in->target, call, count);
    }
    if (retired_count > 0) {
        engine_release_attached(connection, retired[0]);
    }
}

/**
 * Subtracts one holding of `call` from an entry, freeing a definition entry at 0 with no call in flight; answers the
 * entry's id when it was freed, 0 otherwise. The caller holds the lock.
 */
static uint64_t subtract_entry(engine_connection *connection, engine_entry *entry, uint64_t call, uint32_t count,
                               int *refused) {
    if (!subtract_holding(&entry->holdings, call, count) || entry->count < count) {
        *refused = 1;
        return 0;
    }
    entry->count -= count;
    if (entry->count == 0 && entry->calls == 0) {
        uint64_t id = entry->id;
        engine_entry_unlink(connection, entry);
        engine_entry_free(entry);
        return id;
    }
    return 0;
}

void engine_end_holdings_of_call(engine_connection *connection, uint64_t call, const uint64_t *ids, size_t count,
                                 int lender) {
    size_t at;
    uint64_t freed[64];
    size_t freed_count = 0;
    if (lender) {
        weivel_standard_lock_acquire(connection->lock);
        for (at = 0; at < count; at++) {
            engine_entry *entry = engine_entry_find(connection, ids[at]);
            int refused = 0;
            uint64_t gone = entry == NULL ? 0 : subtract_entry(connection, entry, call, 1, &refused);
            if (gone != 0 && freed_count < 64) {
                freed[freed_count++] = gone;
            }
        }
        weivel_standard_lock_release(connection->lock);
        for (at = 0; at < freed_count; at++) {
            engine_release_attached(connection, freed[at]);
        }
        return;
    }
    for (at = 0; at < count; at++) {
        engine_stand_in *stand_in;
        weivel_standard_lock_acquire(connection->lock);
        stand_in = engine_stand_in_find(connection, ids[at]);
        weivel_standard_lock_release(connection->lock);
        if (stand_in != NULL) {
            engine_stand_in_subtract(connection, stand_in, call, 1, 0);
        }
    }
}

/** Attaches the holdings of `call` among the stand-ins `ids` name to `target`, which ends them when it goes. */
void engine_attach_holdings(engine_connection *connection, uint64_t call, const uint64_t *ids, size_t count,
                            uint64_t target) {
    size_t at;
    weivel_standard_lock_acquire(connection->lock);
    for (at = 0; at < count; at++) {
        engine_stand_in *stand_in = engine_stand_in_find(connection, ids[at]);
        engine_holding *holding = stand_in == NULL ? NULL : holding_of(&stand_in->holdings, call, 0);
        if (holding != NULL) {
            holding->attached_to = target;
        }
    }
    weivel_standard_lock_release(connection->lock);
}

/** Sends the RELEASE for each holding of `call` the stand-ins hold, as the last handle the call answered went. */
void engine_release_holdings_of_call(engine_connection *connection, uint64_t call) {
    owed_releases owed = {NULL, 0, 0};
    engine_stand_in *emptied[256];
    uint64_t retired[256];
    size_t emptied_count = 0;
    size_t retired_count;
    size_t at;
    engine_stand_in *stand_in;
    weivel_standard_lock_acquire(connection->lock);
    for (stand_in = connection->stand_ins; stand_in != NULL; stand_in = stand_in->next_on_connection) {
        engine_holding *holding = holding_of(&stand_in->holdings, call, 0);
        if (holding != NULL && holding->attached_to == 0) {
            uint32_t count = holding->count;
            owe(&owed, stand_in->target, call, count);
            subtract_holding(&stand_in->holdings, call, count);
            stand_in->count -= count;
            if (stand_in->count == 0 && emptied_count < 256) {
                emptied[emptied_count++] = stand_in;
            }
        }
    }
    retired_count = retire_emptied(connection, emptied, emptied_count, retired);
    weivel_standard_lock_release(connection->lock);
    pay(connection, &owed);
    for (at = 0; at < retired_count; at++) {
        engine_release_attached(connection, retired[at]);
    }
}

engine_outcome engine_read_release(engine_connection *connection, const uint8_t *payload, size_t length) {
    uint64_t id;
    uint64_t call;
    uint32_t count;
    engine_entry *entry;
    int refused = 0;
    uint64_t freed = 0;
    if (length != 20) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    id = wire_get_u64(payload);
    call = wire_get_u64(payload + 8);
    count = wire_get_u32(payload + 16);
    if (count == 0) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    weivel_standard_lock_acquire(connection->lock);
    entry = engine_entry_find(connection, id);
    if (entry == NULL || entry->thing != THING_DEFINITION) {
        refused = 1;
    } else {
        uint64_t key = holding_of(&entry->holdings, call | ENGINE_OWN_CALL, 0) != NULL ? call | ENGINE_OWN_CALL : call;
        freed = subtract_entry(connection, entry, key, count, &refused);
    }
    weivel_standard_lock_release(connection->lock);
    weivel_standard_lock_wake_waiters(connection->lock);
    if (refused) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    if (freed != 0) {
        engine_release_attached(connection, freed);
    }
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/* The crossing and the codec's handles. */

void engine_crossing_begin(engine_crossing *crossing, engine_connection *connection, engine_shape *shape,
                           uint32_t part, size_t operation, uint64_t call, uint64_t target) {
    memset(crossing, 0, sizeof *crossing);
    crossing->operation = operation;
    crossing->connection = connection;
    crossing->shape = shape;
    crossing->part = part;
    crossing->call = call;
    crossing->target = target;
}

void engine_crossing_free(engine_crossing *crossing) {
    weivel_standard_memory_release(crossing->ids);
    weivel_standard_memory_release(crossing->handles);
    crossing->ids = NULL;
    crossing->handles = NULL;
    crossing->count = 0;
    crossing->handle_count = 0;
}

static int append_id(uint64_t **ids, size_t *count, size_t *capacity, uint64_t id) {
    if (*count == *capacity) {
        size_t grown_capacity = *capacity == 0 ? 8 : *capacity * 2;
        uint64_t *grown = weivel_standard_memory_reallocate(*ids, grown_capacity * sizeof *grown);
        if (grown == NULL) {
            return 0;
        }
        *ids = grown;
        *capacity = grown_capacity;
    }
    (*ids)[(*count)++] = id;
    return 1;
}

static int entries_full(const engine_connection *connection) {
    return connection->entry_count >= connection->engine->bounds.entries;
}

static engine_entry *add_entry(engine_connection *connection, uint32_t thing, void *pointer) {
    engine_entry *entry = weivel_standard_memory_allocate_zeroed(1, sizeof *entry);
    if (entry == NULL) {
        return NULL;
    }
    entry->id = engine_next_id(connection->engine);
    entry->thing = thing;
    entry->pointer = pointer;
    entry->next = connection->entries;
    connection->entries = entry;
    connection->entry_count++;
    return entry;
}

static size_t release_of_handle(const engine_shape *shape, const char *type) {
    size_t at;
    for (at = 0; at < shape->operation_count; at++) {
        const weivel_standard_described_operation *operation = &shape->description->operations[at];
        if (operation->returns == (uint32_t)WEIVEL_STANDARD_DESCRIBED_NOTHING && operation->parameter_count == 2 &&
            operation->parameters[1].kind == (uint32_t)WEIVEL_STANDARD_DESCRIBED_HANDLE &&
            operation->parameters[1].type != NULL && strcmp(operation->parameters[1].type, type) == 0) {
            return at;
        }
    }
    return SIZE_MAX;
}

static weivel_status identify(void *context, const char *type, void *handle, uint64_t *id) {
    engine_crossing *crossing = context;
    engine_connection *connection = crossing->connection;
    weivel_status status = WEIVEL_STATUS_OK;
    weivel_standard_lock_acquire(connection->lock);
    if (crossing->part == (uint32_t)WEIVEL_STANDARD_WIRE_INPUTS) {
        engine_received_handle *received;
        for (received = connection->received_handles; received != NULL && (void *)received != handle;
             received = received->next) {
        }
        if (received == NULL || strcmp(received->type, type) != 0) {
            status = WEIVEL_STATUS_REFUSED;
        } else {
            *id = received->id;
        }
    } else if (entries_full(connection)) {
        crossing->refused_by_bound = 1;
        status = WEIVEL_STATUS_REFUSED;
    } else {
        engine_entry *entry = add_entry(connection, THING_HANDLE, handle);
        if (entry == NULL || !append_id(&crossing->handles, &crossing->handle_count, &crossing->handle_capacity,
                                        entry->id)) {
            if (entry != NULL) {
                engine_entry_unlink(connection, entry);
                engine_entry_free(entry);
            }
            status = WEIVEL_STATUS_OUT_OF_MEMORY;
        } else {
            entry->handle_type = type;
            entry->shape = crossing->shape;
            entry->provider = crossing->provider;
            entry->definition = crossing->definition;
            entry->release = release_of_handle(crossing->shape, type);
            entry->target = crossing->target;
            *id = entry->id;
        }
    }
    weivel_standard_lock_release(connection->lock);
    return status;
}

static weivel_status find(void *context, const char *type, uint64_t id, void **handle) {
    engine_crossing *crossing = context;
    engine_connection *connection = crossing->connection;
    weivel_status status = WEIVEL_STATUS_OK;
    weivel_standard_lock_acquire(connection->lock);
    if (crossing->part == (uint32_t)WEIVEL_STANDARD_WIRE_INPUTS) {
        engine_entry *entry = engine_entry_find(connection, id);
        if (entry == NULL || entry->thing != THING_HANDLE || strcmp(entry->handle_type, type) != 0) {
            status = WEIVEL_STATUS_REFUSED;
        } else {
            *handle = entry->pointer;
        }
    } else {
        engine_received_handle *received = weivel_standard_memory_allocate_zeroed(1, sizeof *received);
        if (received == NULL) {
            status = WEIVEL_STATUS_OUT_OF_MEMORY;
        } else {
            received->id = id;
            received->type = type;
            received->target = crossing->target;
            received->next = connection->received_handles;
            connection->received_handles = received;
            *handle = received;
            append_id(&crossing->handles, &crossing->handle_count, &crossing->handle_capacity,
                      (uint64_t)(uintptr_t)received);
        }
    }
    weivel_standard_lock_release(connection->lock);
    return status;
}

/** The shape of a description a part names: the contract's own or a nested one, or a received one copied. */
static engine_shape *shape_for(engine_crossing *crossing, const weivel_standard_description *description) {
    const weivel_standard_wire_contract *nested =
        weivel_standard_wire_contract_nested(crossing->shape->wire, description->definition);
    if (crossing->shape->description == description) {
        return crossing->shape;
    }
    if (nested != NULL && weivel_standard_wire_contract_description(nested) == description) {
        return engine_shape_of(crossing->connection->engine, description, nested, 0);
    }
    return engine_shape_of(crossing->connection->engine, description, NULL, 1);
}

static weivel_status name_definition(void *context, const weivel_standard_description *description,
                                     const void *definition, uint32_t *whose, uint64_t *id) {
    engine_crossing *crossing = context;
    engine_connection *connection = crossing->connection;
    engine_stand_in *stand_in = NULL;
    engine_shape *shape;
    engine_entry *entry;
    weivel_status status = WEIVEL_STATUS_OK;
    if (engine_stand_in_owns(connection->engine, definition, &stand_in) && stand_in->connection == connection &&
        stand_in->backend == BACKEND_DEFINITION) {
        *whose = WEIVEL_STANDARD_WIRE_RECEIVERS;
        *id = stand_in->target;
        return WEIVEL_STATUS_OK;
    }
    shape = shape_for(crossing, description);
    if (shape == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    weivel_standard_lock_acquire(connection->lock);
    entry = definition_entry_of(connection, definition, shape);
    if (entry == NULL && entries_full(connection)) {
        crossing->refused_by_bound = 1;
        status = WEIVEL_STATUS_REFUSED;
    } else if (entry == NULL) {
        entry = add_entry(connection, THING_DEFINITION, (void *)definition);
        if (entry == NULL) {
            status = WEIVEL_STATUS_OUT_OF_MEMORY;
        } else {
            entry->shape = shape;
        }
    }
    if (status == WEIVEL_STATUS_OK) {
        engine_holding *holding = holding_of(&entry->holdings, crossing->call, 1);
        if (holding == NULL || !append_id(&crossing->ids, &crossing->count, &crossing->capacity, entry->id)) {
            status = WEIVEL_STATUS_OUT_OF_MEMORY;
        } else {
            holding->count++;
            entry->count++;
            *whose = WEIVEL_STANDARD_WIRE_SENDERS;
            *id = entry->id;
        }
    }
    weivel_standard_lock_release(connection->lock);
    return status;
}

static weivel_status find_own_definition(engine_connection *connection, uint64_t id,
                                         const weivel_standard_description **recorded, const void **definition) {
    engine_entry *entry;
    weivel_status status = WEIVEL_STATUS_OK;
    weivel_standard_lock_acquire(connection->lock);
    entry = engine_entry_find(connection, id);
    if (entry == NULL || entry->thing != THING_DEFINITION) {
        status = WEIVEL_STATUS_REFUSED;
    } else {
        *recorded = entry->shape->description;
        *definition = entry->pointer;
    }
    weivel_standard_lock_release(connection->lock);
    return status;
}

static int stand_ins_full(const engine_connection *connection) {
    return connection->stand_in_count >= connection->engine->bounds.stand_ins;
}

static engine_stand_in *new_stand_in(engine_crossing *crossing, const weivel_standard_description *description,
                                     uint64_t id, const uint8_t *offered) {
    engine_connection *connection = crossing->connection;
    engine_shape *shape;
    engine_stand_in *stand_in;
    int copies = description != crossing->shape->description &&
                 weivel_standard_wire_contract_nested(crossing->shape->wire, description->definition) == NULL;
    if (copies && connection->received_descriptions >= connection->engine->bounds.descriptions) {
        return NULL;
    }
    shape = shape_for(crossing, description);
    if (shape == NULL) {
        return NULL;
    }
    stand_in = engine_stand_in_make(connection->engine, shape, BACKEND_DEFINITION, offered);
    if (stand_in == NULL) {
        return NULL;
    }
    stand_in->connection = connection;
    stand_in->target = id;
    stand_in->reference = engine_next_id(connection->engine);
    connection->received_descriptions += (size_t)copies;
    return stand_in;
}

static weivel_status find_definition(void *context, const weivel_standard_description *description, uint32_t whose,
                                     uint64_t id, const uint8_t *offered, size_t offered_length,
                                     const weivel_standard_description **recorded, const void **definition) {
    engine_crossing *crossing = context;
    engine_connection *connection = crossing->connection;
    engine_stand_in *stand_in;
    engine_holding *holding;
    weivel_status status = WEIVEL_STATUS_OK;
    (void)offered_length;
    if (whose == (uint32_t)WEIVEL_STANDARD_WIRE_RECEIVERS) {
        return find_own_definition(connection, id, recorded, definition);
    }
    weivel_standard_lock_acquire(connection->lock);
    stand_in = engine_stand_in_find(connection, id);
    if (stand_in == NULL) {
        if (stand_ins_full(connection)) {
            weivel_standard_lock_release(connection->lock);
            return WEIVEL_STATUS_REFUSED;
        }
        weivel_standard_lock_release(connection->lock);
        stand_in = new_stand_in(crossing, description, id, offered);
        if (stand_in == NULL) {
            return WEIVEL_STATUS_REFUSED;
        }
        weivel_standard_lock_acquire(connection->lock);
        stand_in->next_on_connection = connection->stand_ins;
        connection->stand_ins = stand_in;
        connection->stand_in_count++;
    }
    holding = holding_of(&stand_in->holdings, crossing->call, 1);
    if (holding == NULL || !append_id(&crossing->ids, &crossing->count, &crossing->capacity, id)) {
        status = WEIVEL_STATUS_OUT_OF_MEMORY;
    } else {
        holding->count++;
        stand_in->count++;
        *recorded = stand_in->shape->description;
        *definition = stand_in->definition;
    }
    weivel_standard_lock_release(connection->lock);
    return status;
}

static weivel_status hold_answer(void *context, size_t parameter, const void *answer, uint64_t *id) {
    engine_crossing *crossing = context;
    engine_connection *connection = crossing->connection;
    const weivel_standard_described_operation *operation;
    engine_entry *entry;
    weivel_status status = WEIVEL_STATUS_OK;
    weivel_standard_lock_acquire(connection->lock);
    if (entries_full(connection)) {
        crossing->refused_by_bound = 1;
        status = WEIVEL_STATUS_REFUSED;
    } else {
        entry = add_entry(connection, THING_HELD_ANSWER, (void *)answer);
        if (entry == NULL) {
            status = WEIVEL_STATUS_OUT_OF_MEMORY;
        } else {
            operation = crossing->shape->description->operations + crossing->operation;
            entry->shape = crossing->shape;
            entry->provider = crossing->provider;
            entry->definition = crossing->definition;
            entry->lending_call = crossing->call;
            entry->release = engine_release_named(crossing->shape, operation->parameters[parameter + 1].release);
            entry->target = crossing->target;
            crossing->held = entry;
            *id = entry->id;
        }
    }
    weivel_standard_lock_release(connection->lock);
    return status;
}

static weivel_status held_answer(void *context, size_t parameter, const void *answer, uint64_t id) {
    engine_crossing *crossing = context;
    engine_connection *connection = crossing->connection;
    engine_received_held *held = weivel_standard_memory_allocate_zeroed(1, sizeof *held);
    (void)parameter;
    if (held == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    held->id = id;
    held->answer = answer;
    held->target = crossing->target;
    held->call = crossing->call;
    held->operation = crossing->operation;
    weivel_standard_lock_acquire(connection->lock);
    held->next = connection->received_held;
    connection->received_held = held;
    weivel_standard_lock_release(connection->lock);
    crossing->received_held = held;
    return WEIVEL_STATUS_OK;
}

weivel_standard_wire_handles engine_handles_for(engine_crossing *crossing) {
    weivel_standard_wire_handles handles;
    memset(&handles, 0, sizeof handles);
    handles.size = (uint32_t)sizeof handles;
    handles.context = crossing;
    handles.identify = identify;
    handles.find = find;
    handles.name_definition = name_definition;
    handles.find_definition = find_definition;
    handles.hold_answer = hold_answer;
    handles.held_answer = held_answer;
    return handles;
}

/** Undoes what a refused encode named: each definition's count and holding, each handle and held answer made. */
void engine_crossing_undo(engine_crossing *crossing) {
    engine_connection *connection = crossing->connection;
    size_t at;
    if (crossing->part == (uint32_t)WEIVEL_STANDARD_WIRE_ANSWERS || crossing->part == (uint32_t)WEIVEL_STANDARD_WIRE_INPUTS) {
        engine_end_holdings_of_call(connection, crossing->call, crossing->ids, crossing->count, 1);
    }
    weivel_standard_lock_acquire(connection->lock);
    for (at = 0; at < crossing->handle_count && crossing->part == (uint32_t)WEIVEL_STANDARD_WIRE_ANSWERS; at++) {
        engine_entry *entry = engine_entry_find(connection, crossing->handles[at]);
        if (entry != NULL) {
            engine_entry_unlink(connection, entry);
            engine_entry_free(entry);
        }
    }
    if (crossing->held != NULL) {
        engine_entry_unlink(connection, crossing->held);
        engine_entry_free(crossing->held);
        crossing->held = NULL;
    }
    weivel_standard_lock_release(connection->lock);
    crossing->count = 0;
    crossing->handle_count = 0;
}

/** Hands the held answer the definitions its part carried, so its release ends them. */
void engine_crossing_carry(engine_crossing *crossing) {
    uint64_t *copy;
    size_t bytes = crossing->count * sizeof *crossing->ids;
    if (crossing->count == 0 || (crossing->held == NULL && crossing->received_held == NULL)) {
        return;
    }
    copy = weivel_standard_memory_allocate(bytes);
    if (copy == NULL) {
        return;
    }
    memcpy(copy, crossing->ids, bytes);
    weivel_standard_lock_acquire(crossing->connection->lock);
    if (crossing->held != NULL) {
        crossing->held->carried = copy;
        crossing->held->carried_count = crossing->count;
    } else {
        crossing->received_held->carried = copy;
        crossing->received_held->carried_count = crossing->count;
    }
    weivel_standard_lock_release(crossing->connection->lock);
}

void engine_tables_end(engine_connection *connection) {
    while (connection->entries != NULL) {
        engine_entry *entry = connection->entries;
        connection->entries = entry->next;
        engine_entry_free(entry);
    }
    connection->entry_count = 0;
    while (connection->received_handles != NULL) {
        engine_received_handle *received = connection->received_handles;
        connection->received_handles = received->next;
        weivel_standard_memory_release(received->lent);
        weivel_standard_memory_release(received);
    }
    while (connection->received_held != NULL) {
        engine_received_held *held = connection->received_held;
        connection->received_held = held->next;
        weivel_standard_memory_release(held->carried);
        weivel_standard_memory_release(held);
    }
    while (connection->stand_ins != NULL) {
        engine_stand_in *stand_in = connection->stand_ins;
        connection->stand_ins = stand_in->next_on_connection;
        engine_stand_in_let_go(stand_in);
    }
    connection->stand_in_count = 0;
}
