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
    uint8_t numbered = (uint8_t)((call & ENGINE_OWN_CALL) != 0 ? NUMBERED_BY_SENDER : NUMBERED_BY_RECEIVER);
    engine_frame_begin(&frame, WEIVEL_STANDARD_WIRE_RELEASE, 0, 0, WEIVEL_STATUS_OK);
    engine_put_u64(&frame, id);
    engine_put_u64(&frame, call & ~ENGINE_OWN_CALL);
    engine_put_bytes(&frame, &numbered, 1);
    engine_put_u32(&frame, count);
    engine_send(connection, &frame, FRAME_OWED);
}

/** Stand-ins gathered under a lock and acted on after it, as many as there are. */
typedef struct stand_in_list {
    engine_stand_in **items;
    size_t count;
    size_t capacity;
} stand_in_list;

static void list_add(stand_in_list *list, engine_stand_in *stand_in) {
    if (list->count == list->capacity) {
        size_t capacity = list->capacity == 0 ? 8 : list->capacity * 2;
        engine_stand_in **grown = weivel_standard_memory_reallocate(list->items, capacity * sizeof *grown);
        if (grown == NULL) {
            return;
        }
        list->items = grown;
        list->capacity = capacity;
    }
    list->items[list->count++] = stand_in;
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

/** The connection's use of a received description, its place in the list, or `description_count` for none. */
static size_t use_of(const engine_connection *connection, const engine_shape *shape) {
    size_t at;
    for (at = 0; at < connection->description_count && connection->descriptions[at].shape != shape; at++) {
    }
    return at;
}

/** Counts one more stand-in of a received shape on the connection; 0 when memory ran out. The caller holds the lock. */
static int use_description(engine_connection *connection, engine_shape *shape) {
    size_t at = use_of(connection, shape);
    if (at == connection->description_count) {
        engine_description_use *grown = weivel_standard_memory_reallocate(
            connection->descriptions, (connection->description_count + 1) * sizeof *grown);
        if (grown == NULL) {
            return 0;
        }
        connection->descriptions = grown;
        grown[at].shape = shape;
        grown[at].stand_ins = 0;
        connection->description_count++;
    }
    connection->descriptions[at].stand_ins++;
    return 1;
}

/** Counts a stand-in of a received shape off the connection; the last one ends the use. The caller holds the lock. */
static void unuse_description(engine_connection *connection, const engine_shape *shape) {
    size_t at = use_of(connection, shape);
    if (at == connection->description_count) {
        return;
    }
    if (--connection->descriptions[at].stand_ins == 0) {
        connection->descriptions[at] = connection->descriptions[connection->description_count - 1];
        connection->description_count--;
    }
}

static void unlink_stand_in(engine_connection *connection, engine_stand_in *stand_in) {
    engine_stand_in **link;
    for (link = &connection->stand_ins; *link != NULL; link = &(*link)->next_on_connection) {
        if (*link == stand_in) {
            *link = stand_in->next_on_connection;
            connection->stand_in_count--;
            if (stand_in->shape->owned_description != NULL) {
                unuse_description(connection, stand_in->shape);
            }
            return;
        }
    }
}

/**
 * Collects the RELEASE frames owed for holdings of stand-ins attached to `target`, the local object they were handed
 * to, which is gone. The caller holds the lock.
 */
static void collect_attached(engine_connection *connection, uint64_t target, owed_releases *owed,
                             stand_in_list *emptied) {
    engine_stand_in *stand_in;
    for (stand_in = connection->stand_ins; stand_in != NULL; stand_in = stand_in->next_on_connection) {
        engine_holding **link = &stand_in->holdings;
        int ended = 0;
        while (*link != NULL) {
            engine_holding *holding = *link;
            if (holding->attached_to == target && target != 0) {
                owe(owed, stand_in->target, holding->call, holding->count);
                stand_in->count -= holding->count;
                *link = holding->next;
                weivel_standard_memory_release(holding);
                ended = 1;
            } else {
                link = &holding->next;
            }
        }
        if (ended && stand_in->count == 0) {
            list_add(emptied, stand_in);
        }
    }
}

/**
 * Unlinks the emptied stand-ins no call is in flight into, to be retired after the lock; one a call is still in has
 * its retirement left to that call's return. The caller holds the connection's lock.
 */
static void unlink_emptied(engine_connection *connection, stand_in_list *emptied, stand_in_list *retiring) {
    size_t at;
    for (at = 0; at < emptied->count; at++) {
        engine_stand_in *stand_in = emptied->items[at];
        int idle;
        weivel_standard_lock_acquire(connection->engine->counts);
        idle = stand_in->count == 0 && stand_in->held && stand_in->calls == 0;
        if (idle) {
            stand_in->held = 0;
        } else if (stand_in->count == 0 && stand_in->held) {
            stand_in->retire_when_idle = 1;
        }
        weivel_standard_lock_release(connection->engine->counts);
        if (idle) {
            unlink_stand_in(connection, stand_in);
            list_add(retiring, stand_in);
        }
    }
    weivel_standard_memory_release(emptied->items);
    emptied->items = NULL;
    emptied->count = 0;
    emptied->capacity = 0;
}

/** Retires each stand-in unlinked, and releases across what was handed to it. Called with no lock held. */
static void retire_unlinked(engine_connection *connection, stand_in_list *retiring) {
    size_t at;
    for (at = 0; at < retiring->count; at++) {
        uint64_t reference = retiring->items[at]->reference;
        engine_stand_in_retire(retiring->items[at]);
        engine_release_attached(connection, reference);
    }
    weivel_standard_memory_release(retiring->items);
    retiring->items = NULL;
    retiring->count = 0;
}

void engine_release_attached(engine_connection *connection, uint64_t target) {
    owed_releases owed = {NULL, 0, 0};
    stand_in_list emptied = {NULL, 0, 0};
    stand_in_list retiring = {NULL, 0, 0};
    weivel_standard_lock_acquire(connection->lock);
    collect_attached(connection, target, &owed, &emptied);
    unlink_emptied(connection, &emptied, &retiring);
    weivel_standard_lock_release(connection->lock);
    pay(connection, &owed);
    retire_unlinked(connection, &retiring);
}

void engine_stand_in_retire_idle(engine_connection *connection, engine_stand_in *stand_in) {
    stand_in_list emptied = {NULL, 0, 0};
    stand_in_list retiring = {NULL, 0, 0};
    if (connection == NULL) {
        return;
    }
    weivel_standard_lock_acquire(connection->lock);
    list_add(&emptied, stand_in);
    unlink_emptied(connection, &emptied, &retiring);
    weivel_standard_lock_release(connection->lock);
    retire_unlinked(connection, &retiring);
}

/** Ends a stand-in's holdings; at 0 with no call in flight it is retired and what was handed to it is released. */
void engine_stand_in_subtract(engine_connection *connection, engine_stand_in *stand_in, uint64_t call,
                              uint32_t count, int send) {
    stand_in_list emptied = {NULL, 0, 0};
    stand_in_list retiring = {NULL, 0, 0};
    uint64_t target = stand_in->target;
    weivel_standard_lock_acquire(connection->lock);
    if (subtract_holding(&stand_in->holdings, call, count) && stand_in->count >= count) {
        stand_in->count -= count;
        if (stand_in->count == 0) {
            list_add(&emptied, stand_in);
            unlink_emptied(connection, &emptied, &retiring);
        }
    } else {
        send = 0;
    }
    weivel_standard_lock_release(connection->lock);
    if (send) {
        engine_send_release(connection, target, call, count);
    }
    retire_unlinked(connection, &retiring);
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
            engine_release_attached(connection, ENGINE_ENTRY_TARGET(freed[at]));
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
    stand_in_list emptied = {NULL, 0, 0};
    stand_in_list retiring = {NULL, 0, 0};
    engine_stand_in *stand_in;
    weivel_standard_lock_acquire(connection->lock);
    for (stand_in = connection->stand_ins; stand_in != NULL; stand_in = stand_in->next_on_connection) {
        engine_holding *holding = holding_of(&stand_in->holdings, call, 0);
        if (holding != NULL && holding->attached_to == 0) {
            uint32_t count = holding->count;
            owe(&owed, stand_in->target, call, count);
            subtract_holding(&stand_in->holdings, call, count);
            stand_in->count -= count;
            if (stand_in->count == 0) {
                list_add(&emptied, stand_in);
            }
        }
    }
    unlink_emptied(connection, &emptied, &retiring);
    weivel_standard_lock_release(connection->lock);
    pay(connection, &owed);
    retire_unlinked(connection, &retiring);
}

engine_outcome engine_read_release(engine_connection *connection, const uint8_t *payload, size_t length) {
    uint64_t id;
    uint64_t call;
    uint32_t count;
    uint8_t numbered;
    engine_entry *entry;
    int refused = 0;
    uint64_t freed = 0;
    if (length != 21) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    id = wire_get_u64(payload);
    call = wire_get_u64(payload + 8);
    numbered = payload[16];
    count = wire_get_u32(payload + 17);
    if (count == 0 || (call & ENGINE_OWN_CALL) != 0 ||
        (numbered != NUMBERED_BY_RECEIVER && numbered != NUMBERED_BY_SENDER)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    weivel_standard_lock_acquire(connection->lock);
    entry = engine_entry_find(connection, id);
    if (entry == NULL || entry->thing != THING_DEFINITION) {
        refused = 1;
    } else {
        freed = subtract_entry(connection, entry, numbered == NUMBERED_BY_RECEIVER ? call | ENGINE_OWN_CALL : call,
                               count, &refused);
    }
    weivel_standard_lock_release(connection->lock);
    weivel_standard_lock_wake_waiters(connection->lock);
    if (refused) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    if (freed != 0) {
        engine_release_attached(connection, ENGINE_ENTRY_TARGET(freed));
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
    entry->id = ++connection->last_id;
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
        } else if (!append_id(&crossing->handles, &crossing->handle_count, &crossing->handle_capacity,
                              received->id)) {
            status = WEIVEL_STATUS_OUT_OF_MEMORY;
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

/**
 * The handle a call names, counted in for it, so its release waits until the call returned; one released already is as
 * unknown as one never answered. The caller holds the lock.
 */
static weivel_status hand_to_call(engine_crossing *crossing, const char *type, uint64_t id, void **handle) {
    engine_entry *entry = engine_entry_find(crossing->connection, id);
    if (entry == NULL || entry->thing != THING_HANDLE || entry->released || strcmp(entry->handle_type, type) != 0) {
        return WEIVEL_STATUS_REFUSED;
    }
    if (!append_id(&crossing->handles, &crossing->handle_count, &crossing->handle_capacity, id)) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    entry->calls++;
    *handle = entry->pointer;
    return WEIVEL_STATUS_OK;
}

static weivel_status find(void *context, const char *type, uint64_t id, void **handle) {
    engine_crossing *crossing = context;
    engine_connection *connection = crossing->connection;
    weivel_status status = WEIVEL_STATUS_OK;
    weivel_standard_lock_acquire(connection->lock);
    if (crossing->part == (uint32_t)WEIVEL_STANDARD_WIRE_INPUTS) {
        status = hand_to_call(crossing, type, id, handle);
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
    if (engine_stand_in_owns(connection->engine, definition, &stand_in) && stand_in->backend == BACKEND_DEFINITION) {
        engine_connection *owner = engine_stand_in_connection(stand_in);
        int ours = owner == connection;
        uint64_t target = stand_in->target;
        engine_connection_release(owner);
        if (ours) {
            *whose = WEIVEL_STANDARD_WIRE_RECEIVERS;
            *id = target;
            return WEIVEL_STATUS_OK;
        }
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

/** 1 when the connection uses a description equal to `description` already, or below its bound of distinct ones. */
static int has_room_for_description(engine_connection *connection, const weivel_standard_description *description) {
    engine_shape *known = engine_received_shape_find(connection->engine, description);
    int room;
    weivel_standard_lock_acquire(connection->lock);
    room = (known != NULL && use_of(connection, known) < connection->description_count) ||
           connection->description_count < connection->engine->bounds.descriptions;
    weivel_standard_lock_release(connection->lock);
    return room;
}

static engine_stand_in *new_stand_in(engine_crossing *crossing, const weivel_standard_description *description,
                                     uint64_t id, const uint8_t *offered) {
    engine_connection *connection = crossing->connection;
    engine_shape *shape;
    engine_stand_in *stand_in;
    int copies = description != crossing->shape->description &&
                 weivel_standard_wire_contract_nested(crossing->shape->wire, description->definition) == NULL;
    if (copies && !has_room_for_description(connection, description)) {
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
    weivel_standard_lock_acquire(connection->engine->counts);
    stand_in->connection = connection;
    weivel_standard_lock_release(connection->engine->counts);
    stand_in->target = id;
    stand_in->reference = engine_next_id(connection->engine);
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
        if (stand_in->shape->owned_description != NULL && !use_description(connection, stand_in->shape)) {
            status = WEIVEL_STATUS_OUT_OF_MEMORY;
        }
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
            crossing->held_answer = answer;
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
    if (held == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    held->id = id;
    held->answer = answer;
    held->target = crossing->target;
    held->call = crossing->call;
    held->operation = crossing->operation;
    held->parameter = parameter;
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
        crossing->held_answer = NULL;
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
    engine_references_detach(connection);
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
    connection->stand_ins = NULL;
    connection->stand_in_count = 0;
}
