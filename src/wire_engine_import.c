#include "wire_engine_internal.h"

#include "allocation.h"
#include "utf8.h"
#include "wire_bytes.h"

#include <stdio.h>
#include <string.h>

/**
 * @file
 * The import side: the list and its updates read, a mirror stood for each entry, the host's report of what it made
 * of one, and a mirror forgotten, which releases across what is still held of it.
 */

typedef struct list_reader {
    const uint8_t *at;
    size_t left;
} list_reader;

static int read_u32(list_reader *reader, uint32_t *value) {
    if (reader->left < 4) {
        return 0;
    }
    *value = wire_get_u32(reader->at);
    reader->at += 4;
    reader->left -= 4;
    return 1;
}

static char *read_text(list_reader *reader) {
    uint32_t length;
    char *text;
    if (!read_u32(reader, &length) || length == 0 || length > reader->left ||
        weivel_standard_first_invalid_utf8((const char *)reader->at, length) != length ||
        memchr(reader->at, 0, length) != NULL) {
        return NULL;
    }
    text = weivel_standard_memory_allocate((size_t)length + 1);
    if (text == NULL) {
        return NULL;
    }
    memcpy(text, reader->at, length);
    text[length] = 0;
    reader->at += length;
    reader->left -= length;
    return text;
}

static void free_mirror(engine_mirror *mirror) {
    weivel_standard_memory_release(mirror->capability);
    weivel_standard_memory_release(mirror->import_name);
    weivel_standard_memory_release(mirror->identity);
    weivel_standard_memory_release(mirror->offered);
    weivel_standard_memory_release(mirror);
}

/** 1 when a mask sets no bit past its operations and every release, as a sender must. */
static int mask_is_whole(const engine_contract *contract, const uint8_t *mask, uint32_t count) {
    uint32_t at;
    for (at = count; at < ((count + 7u) / 8u) * 8u; at++) {
        if ((mask[at / 8] >> (at % 8)) & 1u) {
            return 0;
        }
    }
    for (at = 0; contract != NULL && at < count; at++) {
        if (contract->shape->description->operations[at].returns == (uint32_t)WEIVEL_STANDARD_DESCRIBED_NOTHING &&
            !((mask[at / 8] >> (at % 8)) & 1u)) {
            return 0;
        }
    }
    return 1;
}

static uint32_t verdict_of(const engine_contract *contract, const uint8_t *fingerprint) {
    if (contract == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_VERDICT_UNKNOWN;
    }
    return memcmp(contract->fingerprint, fingerprint, WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES) == 0
               ? WEIVEL_STANDARD_WIRE_ENGINE_VERDICT_OK
               : WEIVEL_STANDARD_WIRE_ENGINE_VERDICT_DIFFERENT;
}

engine_contract *engine_contract_for(engine *engine, const char *capability);

/** Reads one entry into a mirror of its own; NULL when it cannot be read, which stops the list there. */
static engine_mirror *read_entry(engine_connection *connection, list_reader *reader, uint32_t index) {
    engine_mirror *mirror = weivel_standard_memory_allocate_zeroed(1, sizeof *mirror);
    uint8_t fingerprint[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES];
    size_t mask_length;
    if (mirror == NULL) {
        return NULL;
    }
    mirror->capability = read_text(reader);
    mirror->import_name = read_text(reader);
    mirror->identity = read_text(reader);
    if (mirror->capability == NULL || mirror->import_name == NULL || mirror->identity == NULL ||
        reader->left < sizeof fingerprint || (memcpy(fingerprint, reader->at, sizeof fingerprint), 0)) {
        free_mirror(mirror);
        return NULL;
    }
    reader->at += sizeof fingerprint;
    reader->left -= sizeof fingerprint;
    if (!read_u32(reader, &mirror->operation_count)) {
        free_mirror(mirror);
        return NULL;
    }
    mask_length = ((size_t)mirror->operation_count + 7u) / 8u;
    if (mask_length > reader->left || mirror->operation_count > 65536u) {
        free_mirror(mirror);
        return NULL;
    }
    mirror->offered = weivel_standard_memory_allocate(mask_length == 0 ? 1 : mask_length);
    if (mirror->offered == NULL) {
        free_mirror(mirror);
        return NULL;
    }
    memcpy(mirror->offered, reader->at, mask_length);
    reader->at += mask_length;
    reader->left -= mask_length;
    mirror->contract = engine_contract_for(connection->engine, mirror->capability);
    mirror->verdict = verdict_of(mirror->contract, fingerprint);
    if (mirror->verdict == (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_VERDICT_OK &&
        (mirror->operation_count != mirror->contract->operation_count ||
         !mask_is_whole(mirror->contract, mirror->offered, mirror->operation_count))) {
        free_mirror(mirror);
        return NULL;
    }
    mirror->connection = connection;
    mirror->index = index;
    mirror->id = engine_next_id(connection->engine);
    return mirror;
}

/** The most mirrors one connection lists, and the most every connection of the program holds at once. */
#define MIRRORS_PER_CONNECTION 1024u
#define MIRRORS_PER_PROGRAM 16384u

/** The mirror's connection, held for the caller until it is released, or NULL once the connection is gone. */
static engine_connection *connection_of_mirror(engine *engine, engine_mirror *mirror) {
    engine_connection *connection;
    weivel_standard_lock_acquire(engine->counts);
    connection = mirror->connection;
    if (connection != NULL) {
        connection->references++;
    }
    weivel_standard_lock_release(engine->counts);
    return connection;
}

/**
 * Takes an index for the mirror under its connection, and keeps a mirror the host will report on in the engine's
 * registry; a mirror of another verdict is never reported on and keeps only its index. Answers 0 past a bound.
 */
static int keep_mirror(engine_connection *connection, engine_mirror *mirror) {
    engine *engine = connection->engine;
    int registers = mirror->verdict == (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_VERDICT_OK;
    int kept = 0;
    weivel_standard_lock_acquire(engine->registry);
    if (!registers || engine->mirror_count < MIRRORS_PER_PROGRAM) {
        weivel_standard_lock_acquire(connection->lock);
        if (connection->mirror_count < MIRRORS_PER_CONNECTION) {
            engine_mirror **grown = weivel_standard_memory_reallocate(
                connection->mirrors, (connection->mirror_count + 1) * sizeof *grown);
            uint8_t *withdrawn = grown == NULL ? NULL
                                               : weivel_standard_memory_reallocate(connection->mirror_withdrawn,
                                                                                    connection->mirror_count + 1);
            if (grown != NULL) {
                connection->mirrors = grown;
            }
            if (withdrawn != NULL) {
                connection->mirror_withdrawn = withdrawn;
                withdrawn[connection->mirror_count] = 0;
                grown[connection->mirror_count++] = registers ? mirror : NULL;
                kept = 1;
            }
        }
        weivel_standard_lock_release(connection->lock);
    }
    if (kept && registers) {
        mirror->next = engine->all_mirrors;
        engine->all_mirrors = mirror;
        engine->mirror_count++;
    }
    weivel_standard_lock_release(engine->registry);
    return kept;
}

/** A log line about a connection, past its rate dropped (spec 10.3, a peer cannot fill the log). */
static void log_for(engine_connection *connection, const char *text) {
    if (engine_may_log(connection)) {
        engine_log(connection->engine, WEIVEL_STANDARD_WIRE_ENGINE_WARNING, text);
    }
}

/** Logs an entry this side cannot mirror, which keeps only its index. */
static void log_unmirrored(engine_connection *connection, const engine_mirror *mirror) {
    char text[256];
    snprintf(text, sizeof text, "the export's %s is not imported: %s", mirror->capability,
             mirror->verdict == (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_VERDICT_UNKNOWN
                 ? "no library loaded here publishes its contract"
                 : "the contract a library here publishes differs from the export's");
    log_for(connection, text);
}

/** The entries of one list or list update this side mirrors, before they are grouped per provider. */
typedef struct entry_batch {
    engine_mirror **entries;
    size_t count;
} entry_batch;

/**
 * Reads `count` entries, each after its index when `indexed`, keeping each; an entry of another verdict is logged and
 * keeps only its index. 0 when one cannot be read or kept, which ends the connection.
 */
static int read_batch(engine_connection *connection, list_reader *reader, uint32_t count, int indexed,
                      entry_batch *batch) {
    uint32_t at;
    batch->entries = weivel_standard_memory_allocate_zeroed(count == 0 ? 1 : count, sizeof *batch->entries);
    batch->count = 0;
    if (batch->entries == NULL) {
        return 0;
    }
    for (at = 0; at < count; at++) {
        size_t expected;
        uint32_t index;
        engine_mirror *mirror;
        weivel_standard_lock_acquire(connection->lock);
        expected = connection->mirror_count;
        weivel_standard_lock_release(connection->lock);
        if (indexed && (!read_u32(reader, &index) || index != expected)) {
            return 0;
        }
        mirror = read_entry(connection, reader, (uint32_t)expected);
        if (mirror == NULL) {
            return 0;
        }
        if (!keep_mirror(connection, mirror)) {
            free_mirror(mirror);
            return 0;
        }
        if (mirror->verdict == (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_VERDICT_OK) {
            batch->entries[batch->count++] = mirror;
        } else {
            log_unmirrored(connection, mirror);
            free_mirror(mirror);
        }
    }
    return 1;
}

static int same_provider(const engine_mirror *one, const engine_mirror *other) {
    return strcmp(one->import_name, other->import_name) == 0 && strcmp(one->identity, other->identity) == 0;
}

/** 1 when a mirror group of the connection, not withdrawn, stands for the entry's provider. Under the registry lock. */
static int provider_stands(engine *engine, engine_connection *connection, const engine_mirror *entry) {
    engine_mirror_group *group;
    for (group = engine->mirror_groups; group != NULL; group = group->next) {
        int withdrawn;
        weivel_standard_lock_acquire(engine->counts);
        withdrawn = group->withdrawn != 0;
        weivel_standard_lock_release(engine->counts);
        if (group->connection == connection->id && !withdrawn && same_provider(group->members[0], entry)) {
            return 1;
        }
    }
    return 0;
}

/** Makes and registers the group of every entry of the batch from `first` on that names the provider `first` names. */
static engine_mirror_group *stand_group(engine_connection *connection, entry_batch *batch, size_t first) {
    engine *engine = connection->engine;
    engine_mirror_group *group = weivel_standard_memory_allocate_zeroed(1, sizeof *group);
    size_t at;
    if (group == NULL ||
        (group->members = weivel_standard_memory_allocate_zeroed(batch->count - first, sizeof *group->members)) ==
            NULL) {
        weivel_standard_memory_release(group);
        return NULL;
    }
    for (at = first; at < batch->count; at++) {
        if (batch->entries[at]->group == NULL && same_provider(batch->entries[first], batch->entries[at])) {
            batch->entries[at]->group = group;
            group->members[group->member_count++] = batch->entries[at];
        }
    }
    group->id = engine_next_id(engine);
    group->connection = connection->id;
    weivel_standard_lock_acquire(engine->registry);
    group->next = engine->mirror_groups;
    engine->mirror_groups = group;
    weivel_standard_lock_release(engine->registry);
    return group;
}

/**
 * Stands one mirror group per provider the batch names and reports each in a MIRROR record. An update naming a provider
 * the connection already mirrors answers 0, which ends the connection: an update adds whole providers.
 */
static int stand_groups(engine_connection *connection, entry_batch *batch, int update, uint32_t *groups) {
    engine *engine = connection->engine;
    size_t at;
    int standing = 0;
    if (update) {
        weivel_standard_lock_acquire(engine->registry);
        for (at = 0; at < batch->count && !standing; at++) {
            standing = provider_stands(engine, connection, batch->entries[at]);
        }
        weivel_standard_lock_release(engine->registry);
        if (standing) {
            log_for(connection, "the export added a capability to a provider it listed already");
            return 0;
        }
    }
    for (at = 0; at < batch->count; at++) {
        engine_mirror_group *group;
        if (batch->entries[at]->group != NULL) {
            continue;
        }
        group = stand_group(connection, batch, at);
        if (group == NULL) {
            return 0;
        }
        engine_record_mirror(engine, connection, group);
        (*groups)++;
    }
    return 1;
}

/** Reads a batch and stands its groups; 0 ends the connection. */
static int reads_and_stands(engine_connection *connection, list_reader *reader, uint32_t count, int update,
                            uint32_t *groups) {
    entry_batch batch;
    int read = read_batch(connection, reader, count, update, &batch);
    int stood = read && stand_groups(connection, &batch, update, groups);
    weivel_standard_memory_release(batch.entries);
    return stood;
}

engine_outcome engine_read_list(engine_connection *connection, const uint8_t *payload, size_t length) {
    list_reader reader = {payload, length};
    uint32_t version;
    uint32_t count;
    uint32_t groups = 0;
    if (!read_u32(&reader, &version) || !read_u32(&reader, &count)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    if (version != (uint32_t)WEIVEL_STANDARD_WIRE_VERSION) {
        char text[160];
        snprintf(text, sizeof text, "the export speaks wire version %u and this program %u", (unsigned)version,
                 (unsigned)WEIVEL_STANDARD_WIRE_VERSION);
        log_for(connection, text);
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    weivel_standard_lock_acquire(connection->lock);
    connection->state = STATE_OPEN;
    weivel_standard_lock_release(connection->lock);
    engine_announce_deadline(connection->engine);
    if (!reads_and_stands(connection, &reader, count, 0, &groups)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    engine_record_listed(connection->engine, connection, groups);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/**
 * Marks an index withdrawn: the first index of a mirror group the host holds makes it hear WITHDRAWN, and an index it
 * holds nothing of is answered at once. 0 for an index never listed or withdrawn twice.
 */
static int withdraw_mirror(engine_connection *connection, uint32_t index) {
    engine *engine = connection->engine;
    engine_mirror *mirror = NULL;
    engine_mirror_group *group = NULL;
    int known = 0;
    weivel_standard_lock_acquire(connection->lock);
    if (index < connection->mirror_count && !connection->mirror_withdrawn[index]) {
        connection->mirror_withdrawn[index] = 1;
        mirror = connection->mirrors[index];
        known = 1;
        if (mirror != NULL) {
            mirror->withdrawn = 1;
            weivel_standard_lock_acquire(engine->counts);
            if (!mirror->group->withdrawn) {
                mirror->group->withdrawn = 1;
                group = mirror->group;
            }
            weivel_standard_lock_release(engine->counts);
        }
    }
    weivel_standard_lock_release(connection->lock);
    if (!known) {
        return 0;
    }
    if (mirror == NULL) {
        weivel_standard_wire_buffer frame;
        engine_frame_begin(&frame, WEIVEL_STANDARD_WIRE_WITHDRAWN, 0, 0, WEIVEL_STATUS_OK);
        engine_put_u32(&frame, index);
        engine_send(connection, &frame, 1);
        return 1;
    }
    if (group != NULL) {
        engine_record_u64(engine, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_WITHDRAWN, connection, group->id);
    }
    return 1;
}

engine_outcome engine_read_list_update(engine_connection *connection, const uint8_t *payload, size_t length) {
    list_reader reader = {payload, length};
    uint32_t withdrawn;
    uint32_t added;
    uint32_t groups = 0;
    uint32_t at;
    if (!read_u32(&reader, &withdrawn)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    for (at = 0; at < withdrawn; at++) {
        uint32_t index;
        if (!read_u32(&reader, &index) || !withdraw_mirror(connection, index)) {
            return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
        }
    }
    if (!read_u32(&reader, &added) || !reads_and_stands(connection, &reader, added, 1, &groups)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

engine_mirror *engine_mirror_of(engine *engine, uint64_t id) {
    engine_mirror *mirror;
    weivel_standard_lock_acquire(engine->registry);
    for (mirror = engine->all_mirrors; mirror != NULL && mirror->id != id; mirror = mirror->next) {
    }
    weivel_standard_lock_release(engine->registry);
    return mirror;
}

/** Takes a mirror group out of the registry, so no later report or forget finds it; NULL for an unknown id. */
static engine_mirror_group *unregister_group(engine *engine, uint64_t id) {
    engine_mirror_group **link;
    engine_mirror_group *group = NULL;
    weivel_standard_lock_acquire(engine->registry);
    for (link = &engine->mirror_groups; *link != NULL; link = &(*link)->next) {
        if ((*link)->id == id) {
            group = *link;
            *link = group->next;
            break;
        }
    }
    weivel_standard_lock_release(engine->registry);
    return group;
}

static engine_outcome forget_group(engine *engine, uint64_t id);

engine_outcome engine_mirrored_call(weivel_standard_wire_engine *handle, uint64_t id, uint32_t outcome) {
    engine *engine = ENGINE_OF(handle);
    engine_mirror_group *group;
    if (engine == NULL || (outcome != (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_ACTIVE &&
                           outcome != (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_REFUSED)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    weivel_standard_lock_acquire(engine->registry);
    for (group = engine->mirror_groups; group != NULL && group->id != id; group = group->next) {
    }
    if (group != NULL) {
        group->state = outcome;
    }
    weivel_standard_lock_release(engine->registry);
    if (group == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    if (outcome == (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_REFUSED) {
        forget_group(engine, id);
    }
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/** The ONE_WAY releasing a handle or a held answer the other side keeps, through a mirror's entry or a definition. */
static void send_one_way_release(engine_connection *connection, uint32_t kind, uint64_t target, size_t operation,
                                 uint64_t id) {
    weivel_standard_wire_buffer frame;
    engine_frame_begin(&frame, kind, 0, (uint32_t)operation, WEIVEL_STATUS_OK);
    if (kind == (uint32_t)WEIVEL_STANDARD_WIRE_ONE_WAY) {
        engine_put_u32(&frame, (uint32_t)target);
    } else {
        engine_put_u64(&frame, target);
    }
    engine_put_u64(&frame, id);
    engine_send(connection, &frame, 0);
}

void engine_send_release_of(engine_connection *connection, const engine_stand_in *stand_in, size_t operation,
                            uint64_t id) {
    if (stand_in->backend == BACKEND_ENTRY) {
        send_one_way_release(connection, WEIVEL_STANDARD_WIRE_ONE_WAY, stand_in->target, operation, id);
    } else {
        send_one_way_release(connection, WEIVEL_STANDARD_WIRE_DEFINITION_ONE_WAY, stand_in->target, operation, id);
    }
}

size_t engine_release_of_handle_type(const engine_shape *shape, const char *type) {
    size_t at;
    for (at = 0; at < shape->operation_count; at++) {
        const weivel_standard_described_operation *operation = &shape->description->operations[at];
        if (operation->returns == (uint32_t)WEIVEL_STANDARD_DESCRIBED_NOTHING && operation->parameter_count == 2 &&
            operation->parameters[1].kind == (uint32_t)WEIVEL_STANDARD_DESCRIBED_HANDLE &&
            strcmp(operation->parameters[1].type, type) == 0) {
            return at;
        }
    }
    return SIZE_MAX;
}

/** Releases across every handle and held answer a mirror answered that this side's consumers still hold. */
static void release_held_of(engine_connection *connection, engine_mirror *mirror) {
    engine_stand_in *stand_in = mirror->stand_in;
    for (;;) {
        engine_received_handle *handle = NULL;
        engine_received_handle **link;
        weivel_standard_lock_acquire(connection->lock);
        for (link = &connection->received_handles; *link != NULL; link = &(*link)->next) {
            if ((*link)->target == mirror->id) {
                handle = *link;
                *link = handle->next;
                break;
            }
        }
        weivel_standard_lock_release(connection->lock);
        if (handle == NULL) {
            break;
        }
        if (stand_in != NULL) {
            engine_send_release_of(connection, stand_in, engine_release_of_handle_type(stand_in->shape, handle->type),
                                   handle->id);
        }
        weivel_standard_memory_release(handle->lent);
        weivel_standard_memory_release(handle);
    }
    for (;;) {
        engine_received_held *held = NULL;
        engine_received_held **link;
        weivel_standard_lock_acquire(connection->lock);
        for (link = &connection->received_held; *link != NULL; link = &(*link)->next) {
            if ((*link)->target == mirror->id) {
                held = *link;
                *link = held->next;
                break;
            }
        }
        weivel_standard_lock_release(connection->lock);
        if (held == NULL) {
            break;
        }
        if (stand_in != NULL) {
            const weivel_standard_described_operation *operation =
                &stand_in->shape->description->operations[held->operation];
            size_t at;
            for (at = 1; at < operation->parameter_count; at++) {
                if (operation->parameters[at].release != NULL &&
                    weivel_standard_wire_answer_is_held(stand_in->shape->wire, held->operation, at - 1)) {
                    engine_send_release_of(connection, stand_in,
                                           engine_release_named(stand_in->shape, operation->parameters[at].release),
                                           held->id);
                }
            }
        }
        engine_end_holdings_of_call(connection, held->call, held->carried, held->carried_count, 0);
        weivel_standard_memory_release(held->carried);
        weivel_standard_memory_release(held);
    }
}

/** Takes a mirror out of the registry, so no later call finds it; NULL for an id it holds no mirror under. */
static engine_mirror *unregister_mirror(engine *engine, uint64_t id) {
    engine_mirror **link;
    engine_mirror *mirror = NULL;
    weivel_standard_lock_acquire(engine->registry);
    for (link = &engine->all_mirrors; *link != NULL; link = &(*link)->next) {
        if ((*link)->id == id) {
            mirror = *link;
            *link = mirror->next;
            engine->mirror_count--;
            break;
        }
    }
    weivel_standard_lock_release(engine->registry);
    return mirror;
}

/** Takes the mirror off its connection's index; answers whether the export withdrew it and whether it ended. */
static void unindex_mirror(engine_connection *connection, engine_mirror *mirror, int *withdrawn, int *ended) {
    weivel_standard_lock_acquire(connection->lock);
    if (mirror->index < connection->mirror_count && connection->mirrors[mirror->index] == mirror) {
        connection->mirrors[mirror->index] = NULL;
        *withdrawn = connection->mirror_withdrawn[mirror->index] != 0;
    }
    *ended = connection->state == STATE_ENDED;
    weivel_standard_lock_release(connection->lock);
}

/** Forgets one entry: its stand-ins answer REFUSED from now on, and what is held of it is released across. */
static void forget_entry(engine *engine, engine_mirror *entry) {
    engine_mirror *mirror = unregister_mirror(engine, entry->id);
    engine_connection *connection;
    int withdrawn = 0;
    int ended = 1;
    if (mirror == NULL) {
        return;
    }
    connection = connection_of_mirror(engine, mirror);
    if (connection != NULL) {
        unindex_mirror(connection, mirror, &withdrawn, &ended);
    }
    if (mirror->stand_in != NULL) {
        weivel_standard_lock_acquire(engine->counts);
        mirror->stand_in->held = 0;
        mirror->stand_in->connection = NULL;
        weivel_standard_lock_release(engine->counts);
    }
    if (connection != NULL && !ended) {
        release_held_of(connection, mirror);
        engine_release_attached(connection, mirror->id);
        if (withdrawn) {
            weivel_standard_wire_buffer frame;
            engine_frame_begin(&frame, WEIVEL_STANDARD_WIRE_WITHDRAWN, 0, 0, WEIVEL_STATUS_OK);
            engine_put_u32(&frame, mirror->index);
            engine_send(connection, &frame, 0);
        }
    }
    engine_connection_release(connection);
    free_mirror(mirror);
}

static engine_outcome forget_group(engine *engine, uint64_t id) {
    engine_mirror_group *group = unregister_group(engine, id);
    size_t at;
    if (group == NULL) {
        return engine_no_connection(engine, id);
    }
    for (at = 0; at < group->member_count; at++) {
        forget_entry(engine, group->members[at]);
    }
    weivel_standard_memory_release(group->members);
    weivel_standard_memory_release(group);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

engine_outcome engine_forget_call(weivel_standard_wire_engine *handle, uint64_t id) {
    engine *engine = ENGINE_OF(handle);
    if (engine == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    return forget_group(engine, id);
}

void engine_mirrors_end(engine_connection *connection) {
    engine *engine = connection->engine;
    uint64_t *withdrawing;
    size_t count = 0;
    size_t at;
    weivel_standard_lock_acquire(connection->lock);
    withdrawing = weivel_standard_memory_allocate((connection->mirror_count + 1) * sizeof *withdrawing);
    for (at = 0; withdrawing != NULL && at < connection->mirror_count; at++) {
        engine_mirror *mirror = connection->mirrors[at];
        if (mirror != NULL && !connection->mirror_withdrawn[at]) {
            connection->mirror_withdrawn[at] = 1;
            weivel_standard_lock_acquire(engine->counts);
            if (!mirror->group->withdrawn) {
                mirror->group->withdrawn = 1;
                withdrawing[count++] = mirror->group->id;
            }
            weivel_standard_lock_release(engine->counts);
        }
    }
    weivel_standard_lock_release(connection->lock);
    for (at = 0; at < count; at++) {
        engine_record_u64(engine, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_WITHDRAWN, NULL, withdrawing[at]);
    }
    weivel_standard_memory_release(withdrawing);
}

/** The stand-in a mirror's capability is provided by, made on first request. */
engine_outcome engine_mirror_stand_in(engine *engine, engine_mirror *mirror, const void **definition) {
    engine_connection *connection;
    engine_stand_in *made;
    weivel_standard_lock_acquire(engine->registry);
    made = mirror->stand_in;
    weivel_standard_lock_release(engine->registry);
    if (made != NULL) {
        *definition = made->definition;
        return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    }
    connection = connection_of_mirror(engine, mirror);
    if (connection == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    made = engine_stand_in_make(engine, mirror->contract->shape, BACKEND_ENTRY, mirror->offered);
    if (made == NULL) {
        engine_connection_release(connection);
        return WEIVEL_STANDARD_WIRE_ENGINE_REFUSED;
    }
    made->target = mirror->index;
    made->reference = mirror->id;
    made->mirror = mirror;
    weivel_standard_lock_acquire(engine->registry);
    if (mirror->stand_in == NULL) {
        mirror->stand_in = made;
    } else {
        engine_stand_in_let_go(made);
        made = mirror->stand_in;
    }
    weivel_standard_lock_release(engine->registry);
    weivel_standard_lock_acquire(connection->lock);
    weivel_standard_lock_acquire(engine->counts);
    if (made->connection == NULL && made->held && connection->state != STATE_ENDED &&
        !connection->mirror_withdrawn[mirror->index]) {
        made->connection = connection;
    } else if (made->connection == NULL) {
        made->held = 0;
    }
    weivel_standard_lock_release(engine->counts);
    weivel_standard_lock_release(connection->lock);
    engine_connection_release(connection);
    *definition = made->definition;
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}
