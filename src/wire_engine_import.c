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

static int is_mirrored(const engine_mirror *entry) {
    return entry->verdict == (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_VERDICT_OK;
}

/**
 * One list or list update, read, checked and grouped whole before any of it is indexed, so an entry that fails leaves
 * nothing of its batch behind.
 */
typedef struct entry_batch {
    /** Every entry in the order listed; once indexed, a mirrored one belongs to the registry and its slot is NULL. */
    engine_mirror **entries;
    size_t count;
    engine_mirror_group **groups;
    size_t group_count;
    /** The MIRROR record of each group, then a list's LISTED, linked in that order. */
    engine_record *records;
    /** The index the batch's first entry takes. */
    uint32_t first;
} entry_batch;

static void free_mirror_group(engine_mirror_group *group) {
    weivel_standard_memory_release(group->withdrawn_record);
    weivel_standard_memory_release(group->members);
    weivel_standard_memory_release(group);
}

/** Releases what the batch still owns: everything when it was not indexed, the unmirrored entries when it was. */
static void batch_release(entry_batch *batch) {
    size_t at;
    for (at = 0; at < batch->count; at++) {
        if (batch->entries[at] != NULL) {
            free_mirror(batch->entries[at]);
        }
    }
    for (at = 0; at < batch->group_count; at++) {
        free_mirror_group(batch->groups[at]);
    }
    while (batch->records != NULL) {
        engine_record *record = batch->records;
        batch->records = record->next;
        weivel_standard_memory_release(record);
    }
    weivel_standard_memory_release(batch->entries);
    weivel_standard_memory_release(batch->groups);
}

/** Reads `count` entries, each after its index when `indexed`; 0 when one cannot be read or the batch is too many. */
static int read_batch(engine_connection *connection, list_reader *reader, uint32_t count, int indexed,
                      entry_batch *batch) {
    uint32_t at;
    weivel_standard_lock_acquire(connection->lock);
    batch->first = (uint32_t)connection->mirror_count;
    weivel_standard_lock_release(connection->lock);
    if (count > MIRRORS_PER_CONNECTION - batch->first) {
        return 0;
    }
    batch->entries = weivel_standard_memory_allocate_zeroed(count == 0 ? 1 : count, sizeof *batch->entries);
    if (batch->entries == NULL) {
        return 0;
    }
    for (at = 0; at < count; at++) {
        uint32_t index;
        engine_mirror *mirror;
        if (indexed && (!read_u32(reader, &index) || index != batch->first + at)) {
            return 0;
        }
        mirror = read_entry(connection, reader, batch->first + at);
        if (mirror == NULL) {
            return 0;
        }
        batch->entries[batch->count++] = mirror;
    }
    return 1;
}

/**
 * 1 unless the batch names one import name for two identities or one capability twice for a provider: a provider is
 * known by its import name alone, as the core knows a plugin, and the export side refuses both.
 */
static int names_each_once(engine_connection *connection, const entry_batch *batch) {
    size_t at;
    size_t other;
    for (at = 0; at < batch->count; at++) {
        const engine_mirror *one = batch->entries[at];
        for (other = at + 1; other < batch->count; other++) {
            const engine_mirror *two = batch->entries[other];
            if (strcmp(one->import_name, two->import_name) != 0) {
                continue;
            }
            if (strcmp(one->identity, two->identity) != 0) {
                log_for(connection, "the export listed one import name for two providers");
                return 0;
            }
            if (strcmp(one->capability, two->capability) == 0) {
                log_for(connection, "the export listed one capability twice for one provider");
                return 0;
            }
        }
    }
    return 1;
}

/** Makes one mirror group per provider the batch mirrors an entry of, registering nothing; 0 when out of memory. */
static int group_batch(engine_connection *connection, entry_batch *batch) {
    size_t at;
    batch->groups = weivel_standard_memory_allocate_zeroed(batch->count == 0 ? 1 : batch->count, sizeof *batch->groups);
    if (batch->groups == NULL) {
        return 0;
    }
    for (at = 0; at < batch->count; at++) {
        engine_mirror_group *group;
        size_t other;
        if (!is_mirrored(batch->entries[at]) || batch->entries[at]->group != NULL) {
            continue;
        }
        group = weivel_standard_memory_allocate_zeroed(1, sizeof *group);
        if (group == NULL ||
            (group->members = weivel_standard_memory_allocate_zeroed(batch->count - at, sizeof *group->members)) ==
                NULL) {
            weivel_standard_memory_release(group);
            return 0;
        }
        for (other = at; other < batch->count; other++) {
            engine_mirror *entry = batch->entries[other];
            if (is_mirrored(entry) && strcmp(batch->entries[at]->import_name, entry->import_name) == 0) {
                entry->group = group;
                group->members[group->member_count++] = entry;
            }
        }
        group->id = engine_next_id(connection->engine);
        group->connection = connection->id;
        batch->groups[batch->group_count++] = group;
        group->withdrawn_record =
            engine_record_make_u64(NULL, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_WITHDRAWN, group->id);
        if (group->withdrawn_record == NULL) {
            return 0;
        }
    }
    return 1;
}

/** Makes the records the batch is told by, before any of it is indexed; 0 when out of memory. */
static int make_batch_records(engine_connection *connection, entry_batch *batch, int list) {
    engine_record **link = &batch->records;
    size_t at;
    for (at = 0; at < batch->group_count; at++) {
        *link = engine_record_make_mirror(connection, batch->groups[at]);
        if (*link == NULL) {
            return 0;
        }
        link = &(*link)->next;
    }
    if (list) {
        *link = engine_record_make_listed(connection, (uint32_t)batch->group_count);
    }
    return !list || *link != NULL;
}

/** Queues the batch's records, answering 1 when the caller must wake. Under the connection's lock. */
static int link_batch_records(engine *engine, entry_batch *batch) {
    int wakes = 0;
    while (batch->records != NULL) {
        engine_record *record = batch->records;
        batch->records = record->next;
        record->next = NULL;
        wakes |= engine_record_link(engine, record);
    }
    return wakes;
}

/** 1 when a mirror group of the connection, not withdrawn, stands for the import name. Under the registry lock. */
static int provider_stands(engine *engine, engine_connection *connection, const char *import_name) {
    engine_mirror_group *group;
    for (group = engine->mirror_groups; group != NULL; group = group->next) {
        int withdrawn;
        weivel_standard_lock_acquire(engine->counts);
        withdrawn = group->withdrawn != 0;
        weivel_standard_lock_release(engine->counts);
        if (group->connection == connection->id && !withdrawn &&
            strcmp(group->members[0]->import_name, import_name) == 0) {
            return 1;
        }
    }
    return 0;
}

/** 1 when an update names a provider the connection mirrors already: an update adds whole providers. */
static int names_a_standing_provider(engine *engine, engine_connection *connection, const entry_batch *batch) {
    size_t at;
    for (at = 0; at < batch->group_count; at++) {
        if (provider_stands(engine, connection, batch->groups[at]->members[0]->import_name)) {
            return 1;
        }
    }
    return 0;
}

/**
 * 1 when the connection takes the batch: it has not begun ending, a list arrives while one is awaited and an update
 * after it, and nothing was indexed since the batch was read. A list never reopens an ended connection. Under its lock.
 */
static int takes_batch(engine_connection *connection, const entry_batch *batch, int list) {
    return connection->state == (list ? (uint32_t)STATE_AWAITING_LIST : (uint32_t)STATE_OPEN) &&
           connection->mirror_count == batch->first;
}

/** Grows the connection's index by `count` places; 0 when out of memory. Under its lock. */
static int grow_index(engine_connection *connection, size_t count) {
    engine_mirror **grown;
    uint8_t *withdrawn;
    if (count == 0) {
        return 1;
    }
    grown = weivel_standard_memory_reallocate(connection->mirrors, (connection->mirror_count + count) * sizeof *grown);
    if (grown == NULL) {
        return 0;
    }
    connection->mirrors = grown;
    withdrawn = weivel_standard_memory_reallocate(connection->mirror_withdrawn, connection->mirror_count + count);
    if (withdrawn == NULL) {
        return 0;
    }
    connection->mirror_withdrawn = withdrawn;
    return 1;
}

/** Indexes every entry and registers every mirror and group of the batch, which gives them to the registry. */
static void index_whole_batch(engine *engine, engine_connection *connection, entry_batch *batch) {
    size_t at;
    for (at = 0; at < batch->count; at++) {
        engine_mirror *entry = batch->entries[at];
        connection->mirror_withdrawn[connection->mirror_count] = 0;
        connection->mirrors[connection->mirror_count++] = is_mirrored(entry) ? entry : NULL;
        if (is_mirrored(entry)) {
            entry->next = engine->all_mirrors;
            engine->all_mirrors = entry;
            engine->mirror_count++;
            batch->entries[at] = NULL;
        }
    }
    for (at = 0; at < batch->group_count; at++) {
        batch->groups[at]->next = engine->mirror_groups;
        engine->mirror_groups = batch->groups[at];
    }
}

static size_t mirrored_in(const entry_batch *batch) {
    size_t mirrored = 0;
    size_t at;
    for (at = 0; at < batch->group_count; at++) {
        mirrored += batch->groups[at]->member_count;
    }
    return mirrored;
}

/**
 * Indexes the whole batch and queues its MIRROR records, and a list's LISTED, under the connection's lock, so a
 * connection that ends meanwhile either indexes nothing or withdraws all of it after its records. 0 indexes nothing.
 */
static int index_batch(engine_connection *connection, entry_batch *batch, int list, int *standing) {
    engine *engine = connection->engine;
    int indexed = 0;
    int wakes = 0;
    weivel_standard_lock_acquire(engine->registry);
    *standing = !list && names_a_standing_provider(engine, connection, batch);
    if (!*standing && engine->mirror_count + mirrored_in(batch) <= MIRRORS_PER_PROGRAM) {
        weivel_standard_lock_acquire(connection->lock);
        indexed = takes_batch(connection, batch, list) && grow_index(connection, batch->count);
        if (indexed) {
            index_whole_batch(engine, connection, batch);
            if (list) {
                connection->state = STATE_OPEN;
            }
        }
        weivel_standard_lock_release(engine->registry);
        if (indexed) {
            wakes = link_batch_records(engine, batch);
        }
        weivel_standard_lock_release(connection->lock);
    } else {
        weivel_standard_lock_release(engine->registry);
    }
    if (indexed) {
        batch->group_count = 0;
    }
    if (wakes) {
        engine_wake(engine);
    }
    return indexed;
}

/** Reads, checks, groups and indexes a list (`list`) or an update's additions; 0 indexes nothing and ends it. */
static int reads_and_indexes(engine_connection *connection, list_reader *reader, uint32_t count, int list) {
    entry_batch batch;
    int standing = 0;
    int indexed = 0;
    size_t at;
    memset(&batch, 0, sizeof batch);
    if (read_batch(connection, reader, count, !list, &batch) && names_each_once(connection, &batch) &&
        group_batch(connection, &batch) && make_batch_records(connection, &batch, list)) {
        indexed = index_batch(connection, &batch, list, &standing);
    }
    if (standing) {
        log_for(connection, "the export added a capability to a provider it listed already");
    }
    for (at = 0; indexed && at < batch.count; at++) {
        if (batch.entries[at] != NULL) {
            log_unmirrored(connection, batch.entries[at]);
        }
    }
    batch_release(&batch);
    return indexed;
}

engine_outcome engine_read_list(engine_connection *connection, const uint8_t *payload, size_t length) {
    list_reader reader = {payload, length};
    uint32_t version;
    uint32_t count;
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
    if (!reads_and_indexes(connection, &reader, count, 1)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    engine_announce_deadline(connection->engine);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/** The mirror group an index stands in, or NULL for one it mirrors nothing of. Under the connection's lock. */
static const engine_mirror_group *group_at(const engine_connection *connection, uint32_t index) {
    return connection->mirrors[index] == NULL ? NULL : connection->mirrors[index]->group;
}

/**
 * 1 when every index is listed, not yet withdrawn and named once, and every mirror group they reach has each of its
 * indexes still standing among them: withdrawals are per provider, as additions are. Under the connection's lock.
 */
static int withdraws_whole_providers(const engine_connection *connection, const uint32_t *indexes, size_t count) {
    size_t at;
    size_t other;
    for (at = 0; at < count; at++) {
        if (indexes[at] >= connection->mirror_count || connection->mirror_withdrawn[indexes[at]]) {
            return 0;
        }
        for (other = at + 1; other < count; other++) {
            if (indexes[other] == indexes[at]) {
                return 0;
            }
        }
    }
    for (at = 0; at < count; at++) {
        const engine_mirror_group *group = group_at(connection, indexes[at]);
        size_t named = 0;
        size_t standing = 0;
        if (group == NULL) {
            continue;
        }
        for (other = 0; other < count; other++) {
            named += group_at(connection, indexes[other]) == group;
        }
        for (other = 0; other < connection->mirror_count; other++) {
            standing += group_at(connection, (uint32_t)other) == group && !connection->mirror_withdrawn[other];
        }
        if (named != standing) {
            return 0;
        }
    }
    return 1;
}

/**
 * Queues the group's WITHDRAWN record, once, counted against `owner`, NULL for none; answers 1 when the caller must
 * wake. Under the connection's lock, so it is never queued after the connection's ENDED.
 */
static int withdraw_mirror_group(engine *engine, engine_mirror_group *group, engine_connection *owner) {
    engine_record *record = group->withdrawn_record;
    int first;
    weivel_standard_lock_acquire(engine->counts);
    first = !group->withdrawn;
    group->withdrawn = 1;
    weivel_standard_lock_release(engine->counts);
    if (!first) {
        return 0;
    }
    group->withdrawn_record = NULL;
    record->owner = owner;
    return engine_record_link(engine, record);
}

/**
 * Marks the indexes withdrawn, naming each it mirrors nothing of in `answered`, for the caller to answer at once, and
 * telling the host of each mirror group; answers 1 when the caller must wake. Under the connection's lock.
 */
static int mark_withdrawn(engine_connection *connection, const uint32_t *indexes, size_t count, uint32_t *answered,
                          size_t *answered_count) {
    int wakes = 0;
    size_t at;
    for (at = 0; at < count; at++) {
        engine_mirror *mirror = connection->mirrors[indexes[at]];
        connection->mirror_withdrawn[indexes[at]] = 1;
        if (mirror == NULL) {
            answered[(*answered_count)++] = indexes[at];
            continue;
        }
        mirror->withdrawn = 1;
        wakes |= withdraw_mirror_group(connection->engine, mirror->group, connection);
    }
    return wakes;
}

static int read_indexes(list_reader *reader, uint32_t *indexes, uint32_t count) {
    uint32_t at;
    for (at = 0; at < count; at++) {
        if (!read_u32(reader, &indexes[at])) {
            return 0;
        }
    }
    return 1;
}

/** Reads an update's withdrawals whole and withdraws them only when each provider they reach goes whole; 0 ends it. */
static int withdraws(engine_connection *connection, list_reader *reader, uint32_t count) {
    size_t slots = count == 0 ? 1 : count;
    uint32_t *indexes = NULL;
    uint32_t *answered = NULL;
    size_t answered_count = 0;
    size_t at;
    int whole = 0;
    int wakes = 0;
    if (count <= MIRRORS_PER_CONNECTION &&
        (indexes = weivel_standard_memory_allocate(slots * sizeof *indexes)) != NULL &&
        (answered = weivel_standard_memory_allocate(slots * sizeof *answered)) != NULL &&
        read_indexes(reader, indexes, count)) {
        weivel_standard_lock_acquire(connection->lock);
        whole = connection->state == STATE_OPEN && withdraws_whole_providers(connection, indexes, count);
        if (whole) {
            wakes = mark_withdrawn(connection, indexes, count, answered, &answered_count);
        }
        weivel_standard_lock_release(connection->lock);
        if (!whole) {
            log_for(connection, "the export withdrew an index it never listed, twice, or part of a provider");
        }
    }
    if (wakes) {
        engine_wake(connection->engine);
    }
    for (at = 0; at < answered_count; at++) {
        weivel_standard_wire_buffer frame;
        engine_frame_begin(&frame, WEIVEL_STANDARD_WIRE_WITHDRAWN, 0, 0, WEIVEL_STATUS_OK);
        engine_put_u32(&frame, answered[at]);
        engine_send(connection, &frame, 1);
    }
    weivel_standard_memory_release(indexes);
    weivel_standard_memory_release(answered);
    return whole;
}

engine_outcome engine_read_list_update(engine_connection *connection, const uint8_t *payload, size_t length) {
    list_reader reader = {payload, length};
    uint32_t withdrawn;
    uint32_t added;
    if (!read_u32(&reader, &withdrawn) || !withdraws(connection, &reader, withdrawn) || !read_u32(&reader, &added) ||
        !reads_and_indexes(connection, &reader, added, 0)) {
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
        engine_reference_end(connection->engine, handle->reference);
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
    free_mirror_group(group);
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
    int wakes = 0;
    size_t at;
    weivel_standard_lock_acquire(connection->lock);
    for (at = 0; at < connection->mirror_count; at++) {
        engine_mirror *mirror = connection->mirrors[at];
        if (mirror != NULL && !connection->mirror_withdrawn[at]) {
            connection->mirror_withdrawn[at] = 1;
            wakes |= withdraw_mirror_group(engine, mirror->group, NULL);
        }
    }
    weivel_standard_lock_release(connection->lock);
    if (wakes) {
        engine_wake(engine);
    }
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
