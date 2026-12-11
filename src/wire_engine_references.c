#include "wire_engine_internal.h"

#include "allocation.h"
#include "sized.h"

#include <string.h>

/**
 * @file
 * The references a binding's staged values carry (spec 10.3 and 10.4): what it adopted, the handles and descriptions
 * it was handed, and the stand-ins of the definitions it was handed or calls, which keep the reference they were made
 * with. The staged form's handles map them to and from the C memory the wire's own walk reads and writes.
 */

enum { BY_ID = 0, BY_POINTER = 1, BY_TOKEN = 2 };

static uint64_t key_of(const engine_reference *reference, int index) {
    if (index == BY_ID) {
        return reference->id;
    }
    return index == BY_POINTER ? (uint64_t)(uintptr_t)reference->pointer : reference->token;
}

static size_t bucket_in(size_t bucket_count, uint64_t key) {
    key ^= key >> 31;
    key *= UINT64_C(0x9E3779B97F4A7C15);
    return (size_t)(key >> 32) & (bucket_count - 1);
}

static size_t bucket_of(const engine_reference_index *index, uint64_t key) {
    return bucket_in(index->bucket_count, key);
}

/** Doubles the buckets once the chains average two; a failed growth keeps the index as it is, only slower. */
static void grow_locked(engine_reference_index *index, int which) {
    size_t count = index->bucket_count == 0 ? 64 : index->bucket_count * 2;
    engine_reference **buckets;
    size_t at;
    if (index->bucket_count != 0 && index->count < index->bucket_count * 2) {
        return;
    }
    buckets = weivel_standard_memory_allocate_zeroed(count, sizeof *buckets);
    if (buckets == NULL) {
        return;
    }
    for (at = 0; at < index->bucket_count; at++) {
        while (index->buckets[at] != NULL) {
            engine_reference *moved = index->buckets[at];
            size_t bucket = bucket_in(count, key_of(moved, which));
            index->buckets[at] = moved->index_next[which];
            moved->index_next[which] = buckets[bucket];
            buckets[bucket] = moved;
        }
    }
    weivel_standard_memory_release(index->buckets);
    index->buckets = buckets;
    index->bucket_count = count;
}

static int index_add_locked(engine_reference_index *index, int which, engine_reference *reference) {
    size_t bucket;
    grow_locked(index, which);
    if (index->bucket_count == 0) {
        return 0;
    }
    bucket = bucket_of(index, key_of(reference, which));
    reference->index_next[which] = index->buckets[bucket];
    index->buckets[bucket] = reference;
    index->count++;
    return 1;
}

static void index_remove_locked(engine_reference_index *index, int which, engine_reference *gone) {
    engine_reference **link;
    if (index->bucket_count == 0) {
        return;
    }
    for (link = &index->buckets[bucket_of(index, key_of(gone, which))]; *link != NULL;
         link = &(*link)->index_next[which]) {
        if (*link == gone) {
            *link = gone->index_next[which];
            index->count--;
            return;
        }
    }
}

static engine_reference *index_find_locked(const engine_reference_index *index, int which, uint64_t key) {
    engine_reference *reference;
    if (index->bucket_count == 0) {
        return NULL;
    }
    for (reference = index->buckets[bucket_of(index, key)];
         reference != NULL && key_of(reference, which) != key; reference = reference->index_next[which]) {
    }
    return reference;
}

static engine_reference *reference_of_id_locked(engine *engine, uint64_t id) {
    return index_find_locked(&engine->references_by_id, BY_ID, id);
}

static engine_reference *adopted_of_pointer_locked(engine *engine, const void *pointer) {
    return index_find_locked(&engine->adopted_by_pointer, BY_POINTER, (uint64_t)(uintptr_t)pointer);
}

static engine_reference *adopted_of_token_locked(engine *engine, uint64_t token) {
    return index_find_locked(&engine->adopted_by_token, BY_TOKEN, token);
}

static engine_reference **owned_list_of(engine_reference *reference) {
    return reference->kind == REFERENCE_DESCRIPTION ? &reference->owner->owned_descriptions
                                                    : &reference->owner->owned_references;
}

static void detach_locked(engine_reference *reference) {
    if (reference->owner == NULL) {
        return;
    }
    if (reference->owned_previous != NULL) {
        reference->owned_previous->owned_next = reference->owned_next;
    } else {
        *owned_list_of(reference) = reference->owned_next;
    }
    if (reference->owned_next != NULL) {
        reference->owned_next->owned_previous = reference->owned_previous;
    }
    reference->owner->owned_count--;
    reference->owner = NULL;
    reference->owned_previous = NULL;
    reference->owned_next = NULL;
}

static void unlink_locked(engine *engine, engine_reference *gone) {
    index_remove_locked(&engine->references_by_id, BY_ID, gone);
    if (gone->kind == REFERENCE_ADOPTED) {
        index_remove_locked(&engine->adopted_by_pointer, BY_POINTER, gone);
        index_remove_locked(&engine->adopted_by_token, BY_TOKEN, gone);
    }
    detach_locked(gone);
}

static void free_reference(engine_reference *reference) {
    if (reference->kind == REFERENCE_DESCRIPTION) {
        engine_description_free(reference->pointer);
    }
    weivel_standard_memory_release(reference->handle_type);
    weivel_standard_memory_release(reference);
}

static void free_index(engine_reference_index *index) {
    weivel_standard_memory_release(index->buckets);
    memset(index, 0, sizeof *index);
}

void engine_references_free(engine *engine) {
    size_t at;
    for (at = 0; at < engine->references_by_id.bucket_count; at++) {
        while (engine->references_by_id.buckets[at] != NULL) {
            engine_reference *reference = engine->references_by_id.buckets[at];
            engine->references_by_id.buckets[at] = reference->index_next[BY_ID];
            free_reference(reference);
        }
    }
    free_index(&engine->references_by_id);
    free_index(&engine->adopted_by_pointer);
    free_index(&engine->adopted_by_token);
}

size_t engine_reference_count(engine *engine) {
    size_t count;
    weivel_standard_lock_acquire(engine->references_lock);
    count = engine->references_by_id.count;
    weivel_standard_lock_release(engine->references_lock);
    return count;
}

uint32_t engine_connection_reference_count(engine *engine, engine_connection *connection) {
    uint32_t count;
    weivel_standard_lock_acquire(engine->references_lock);
    count = connection->owned_count;
    weivel_standard_lock_release(engine->references_lock);
    return count;
}

/** A reference not yet linked, its pointer the reference itself when `pointer` is NULL. */
static engine_reference *new_reference(engine *engine, uint32_t kind, void *pointer, const char *handle_type) {
    engine_reference *made = weivel_standard_memory_allocate_zeroed(1, sizeof *made);
    if (made == NULL) {
        return NULL;
    }
    if (handle_type != NULL) {
        size_t length = strlen(handle_type) + 1;
        made->handle_type = weivel_standard_memory_allocate(length);
        if (made->handle_type == NULL) {
            weivel_standard_memory_release(made);
            return NULL;
        }
        memcpy(made->handle_type, handle_type, length);
    }
    made->id = engine_next_id(engine);
    made->kind = kind;
    made->pointer = pointer == NULL ? (void *)made : pointer;
    return made;
}

/** 1 when one more reference made for `owner` (NULL for none) stays within the connection's and the program's bound. */
static int within_bounds_locked(const engine *engine, const engine_connection *owner) {
    return engine->references_by_id.count < engine->references_per_program &&
           (owner == NULL || owner->owned_count < engine->references_per_connection);
}

/** Links a new reference made for `owner`; 0, leaving it unlinked, past a bound or when an index cannot grow. */
static int link_locked(engine *engine, engine_reference *made, engine_connection *owner) {
    if (!within_bounds_locked(engine, owner) || !index_add_locked(&engine->references_by_id, BY_ID, made)) {
        return 0;
    }
    if (made->kind == REFERENCE_ADOPTED) {
        if (!index_add_locked(&engine->adopted_by_pointer, BY_POINTER, made)) {
            index_remove_locked(&engine->references_by_id, BY_ID, made);
            return 0;
        }
        if (!index_add_locked(&engine->adopted_by_token, BY_TOKEN, made)) {
            index_remove_locked(&engine->adopted_by_pointer, BY_POINTER, made);
            index_remove_locked(&engine->references_by_id, BY_ID, made);
            return 0;
        }
    }
    if (owner != NULL) {
        made->owner = owner;
        made->owned_next = *owned_list_of(made);
        if (made->owned_next != NULL) {
            made->owned_next->owned_previous = made;
        }
        *owned_list_of(made) = made;
        owner->owned_count++;
    }
    return 1;
}

/** Links a reference made with new_reference, freeing it when it cannot be linked; 0 then. */
static int link_reference(engine *engine, engine_reference *made, engine_connection *owner) {
    int linked;
    weivel_standard_lock_acquire(engine->references_lock);
    linked = link_locked(engine, made, owner);
    weivel_standard_lock_release(engine->references_lock);
    if (!linked) {
        weivel_standard_memory_release(made->handle_type);
        weivel_standard_memory_release(made);
    }
    return linked;
}

static engine_reference *make_reference(engine *engine, uint32_t kind, void *pointer, const char *handle_type,
                                        engine_connection *owner) {
    engine_reference *made = new_reference(engine, kind, pointer, handle_type);
    return made != NULL && link_reference(engine, made, owner) ? made : NULL;
}

/* What a staging handed, undone when its part or its record does not reach the binding. */

/** Undoes one handing of `id`: a description or a received handle handed more than once keeps its other handings. */
static void undo_handing(engine *engine, uint64_t id) {
    engine_reference *reference;
    engine_reference *gone = NULL;
    weivel_standard_lock_acquire(engine->references_lock);
    reference = reference_of_id_locked(engine, id);
    if (reference != NULL &&
        !((reference->kind == REFERENCE_DESCRIPTION || reference->kind == REFERENCE_HANDLE) &&
          --reference->handings > 0)) {
        unlink_locked(engine, reference);
        gone = reference;
    }
    weivel_standard_lock_release(engine->references_lock);
    if (gone != NULL) {
        free_reference(gone);
    }
}

void engine_references_undo(engine *engine, const uint64_t *made, size_t count) {
    size_t at;
    for (at = 0; at < count; at++) {
        undo_handing(engine, made[at]);
    }
}

/** Notes a handing of `id` the staging made; one that cannot be noted is undone at once. */
static weivel_status note_made(engine_staging *staging, uint64_t id) {
    if (staging->made_count == staging->made_capacity) {
        size_t capacity = staging->made_capacity == 0 ? 8 : staging->made_capacity * 2;
        uint64_t *grown = weivel_standard_memory_allocate(capacity * sizeof *grown);
        if (grown == NULL) {
            undo_handing(staging->engine, id);
            return WEIVEL_STATUS_OUT_OF_MEMORY;
        }
        if (staging->made_count > 0) {
            memcpy(grown, staging->made, staging->made_count * sizeof *grown);
        }
        weivel_standard_memory_release(staging->made);
        staging->made = grown;
        staging->made_capacity = capacity;
    }
    staging->made[staging->made_count++] = id;
    return WEIVEL_STATUS_OK;
}

void engine_staging_discard(engine_staging *staging) {
    engine_references_undo(staging->engine, staging->made, staging->made_count);
    weivel_standard_memory_release(staging->made);
    staging->made = NULL;
    staging->made_count = 0;
    staging->made_capacity = 0;
}

void engine_staging_end(engine_staging *staging) {
    weivel_standard_memory_release(staging->made);
    staging->made = NULL;
    staging->made_count = 0;
    staging->made_capacity = 0;
}

uint64_t *engine_staging_take(engine_staging *staging, size_t *count) {
    uint64_t *made = staging->made;
    *count = staging->made_count;
    staging->made = NULL;
    staging->made_count = 0;
    staging->made_capacity = 0;
    return made;
}

/* The staged form's handles. */

/**
 * The reference of a handle the staging's connection received, made on its first handing; the received handle is
 * found among the live ones by address, so a freed one is never named.
 */
static weivel_status identify_received(engine_staging *staging, const char *type, void *handle, uint64_t *id) {
    engine_connection *connection = staging->connection;
    engine *engine = staging->engine;
    engine_received_handle *received;
    engine_reference *made = NULL;
    weivel_status status = WEIVEL_STATUS_REFUSED;
    if (connection == NULL) {
        return status;
    }
    weivel_standard_lock_acquire(connection->lock);
    for (received = connection->received_handles; received != NULL && (void *)received != handle;
         received = received->next) {
    }
    if (received != NULL) {
        engine_reference *named = NULL;
        weivel_standard_lock_acquire(engine->references_lock);
        if (received->reference != 0) {
            named = reference_of_id_locked(engine, received->reference);
        }
        if (named != NULL) {
            named->handings++;
            *id = named->id;
        }
        weivel_standard_lock_release(engine->references_lock);
        if (named != NULL) {
            status = WEIVEL_STATUS_OK;
        } else {
            made = new_reference(engine, REFERENCE_HANDLE, handle, type);
            if (made != NULL) {
                made->answered_by = received->target;
                made->handings = 1;
            }
            if (made != NULL && !link_reference(engine, made, connection)) {
                made = NULL;
            }
            if (made != NULL) {
                received->reference = made->id;
                *id = made->id;
                status = WEIVEL_STATUS_OK;
            }
        }
    }
    weivel_standard_lock_release(connection->lock);
    if (made != NULL) {
        return note_made(staging, made->id);
    }
    return status == WEIVEL_STATUS_OK ? note_made(staging, *id) : status;
}

static weivel_status identify_handle(void *context, const char *type, void *handle, uint64_t *id) {
    engine_staging *staging = context;
    engine *engine = staging->engine;
    engine_reference *reference;
    weivel_standard_lock_acquire(engine->references_lock);
    reference = adopted_of_pointer_locked(engine, handle);
    *id = reference == NULL ? 0 : reference->id;
    weivel_standard_lock_release(engine->references_lock);
    if (reference != NULL) {
        return WEIVEL_STATUS_OK;
    }
    return identify_received(staging, type, handle, id);
}

static int names_a_handle(const engine_reference *reference, const char *type) {
    return (reference->kind == REFERENCE_ADOPTED || reference->kind == REFERENCE_HANDLE) && !reference->ended &&
           reference->handle_type != NULL && type != NULL && strcmp(reference->handle_type, type) == 0;
}

static weivel_status find_handle(void *context, const char *type, uint64_t id, void **handle) {
    const engine_staging *staging = context;
    engine *engine = staging->engine;
    engine_reference *reference;
    weivel_status status = WEIVEL_STATUS_REFUSED;
    weivel_standard_lock_acquire(engine->references_lock);
    reference = reference_of_id_locked(engine, id);
    if (reference != NULL && names_a_handle(reference, type) &&
        !(staging->adopted_handles_only && reference->kind != REFERENCE_ADOPTED)) {
        *handle = reference->pointer;
        status = WEIVEL_STATUS_OK;
    }
    weivel_standard_lock_release(engine->references_lock);
    return status;
}

static weivel_status name_definition(void *context, const weivel_standard_description *description,
                                     const void *definition, uint32_t *whose, uint64_t *id) {
    engine_stand_in *stand_in = NULL;
    (void)description;
    if (!engine_stand_in_owns(((engine_staging *)context)->engine, definition, &stand_in) || stand_in->reference == 0) {
        return WEIVEL_STATUS_REFUSED;
    }
    *whose = WEIVEL_STANDARD_WIRE_SENDERS;
    *id = stand_in->reference;
    return WEIVEL_STATUS_OK;
}

static weivel_status find_definition(void *context, const weivel_standard_description *description, uint32_t whose,
                                     uint64_t id, const uint8_t *offered, size_t offered_length,
                                     const weivel_standard_description **recorded, const void **definition) {
    engine *engine = ((engine_staging *)context)->engine;
    engine_stand_in *stand_in = NULL;
    const void *found = NULL;
    (void)description;
    (void)whose;
    (void)offered;
    (void)offered_length;
    if (engine_stand_in_call_api((weivel_standard_wire_engine *)(void *)engine, id, &found) !=
            WEIVEL_STANDARD_WIRE_ENGINE_DONE ||
        !engine_stand_in_owns(engine, found, &stand_in)) {
        return WEIVEL_STATUS_REFUSED;
    }
    *recorded = stand_in->shape->description;
    *definition = found;
    return WEIVEL_STATUS_OK;
}

static int same_blocking(const weivel_standard_description *first, const weivel_standard_description *second) {
    size_t at;
    if (first->blocking_count != second->blocking_count || first->definition_count != second->definition_count) {
        return 0;
    }
    for (at = 0; at < first->blocking_count; at++) {
        if (strcmp(first->blocking[at], second->blocking[at]) != 0) {
            return 0;
        }
    }
    for (at = 0; at < first->definition_count; at++) {
        if (!same_blocking(first->definitions[at], second->definitions[at])) {
            return 0;
        }
    }
    return 1;
}

static int same_description(const weivel_standard_description *first, const weivel_standard_description *second) {
    int equal = 0;
    return weivel_standard_wire_descriptions_equal(first, second, &equal) == WEIVEL_STATUS_OK && equal &&
           same_blocking(first, second);
}

/** A description the connection already handed and the binding still holds, handed once more; 0 for none. */
static uint64_t hand_again(engine *engine, engine_connection *connection,
                           const weivel_standard_description *description) {
    engine_reference *reference;
    uint64_t id = 0;
    weivel_standard_lock_acquire(engine->references_lock);
    for (reference = connection->owned_descriptions; reference != NULL && id == 0;
         reference = reference->owned_next) {
        if (same_description(reference->pointer, description)) {
            reference->handings++;
            id = reference->id;
        }
    }
    weivel_standard_lock_release(engine->references_lock);
    return id;
}

static weivel_status identify_description(void *context, const weivel_standard_description *description,
                                          uint64_t *reference) {
    engine_staging *staging = context;
    weivel_standard_description *copy;
    engine_reference *made;
    uint64_t again = staging->connection == NULL ? 0 : hand_again(staging->engine, staging->connection, description);
    if (again != 0) {
        *reference = again;
        return note_made(staging, again);
    }
    copy = engine_description_copy(description);
    if (copy == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    made = new_reference(staging->engine, REFERENCE_DESCRIPTION, copy, NULL);
    if (made == NULL) {
        engine_description_free(copy);
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    made->handings = 1;
    if (!link_reference(staging->engine, made, staging->connection)) {
        engine_description_free(copy);
        return WEIVEL_STATUS_REFUSED;
    }
    *reference = made->id;
    return note_made(staging, made->id);
}

static weivel_status find_description(void *context, uint64_t id, const weivel_standard_description **description) {
    engine *engine = ((engine_staging *)context)->engine;
    engine_reference *reference;
    weivel_status status = WEIVEL_STATUS_REFUSED;
    weivel_standard_lock_acquire(engine->references_lock);
    reference = reference_of_id_locked(engine, id);
    if (reference != NULL && reference->kind == REFERENCE_DESCRIPTION) {
        *description = reference->pointer;
        status = WEIVEL_STATUS_OK;
    }
    weivel_standard_lock_release(engine->references_lock);
    return status;
}

void engine_staging_begin(engine_staging *staging, engine *engine, engine_connection *connection) {
    memset(staging, 0, sizeof *staging);
    staging->engine = engine;
    staging->connection = connection;
    staging->handles.size = (uint32_t)sizeof staging->handles;
    staging->handles.context = staging;
    staging->handles.identify = identify_handle;
    staging->handles.find = find_handle;
    staging->handles.name_definition = name_definition;
    staging->handles.find_definition = find_definition;
    staging->staged.context = staging;
    staging->staged.identify_description = identify_description;
    staging->staged.find_description = find_description;
}

/* Ending what a freed thing named. */

static void end_locked(engine_reference *reference) {
    if (reference->kind == REFERENCE_HANDLE) {
        reference->ended = 1;
        reference->pointer = NULL;
    }
    detach_locked(reference);
}

void engine_reference_end(engine *engine, uint64_t id) {
    engine_reference *reference;
    if (id == 0) {
        return;
    }
    weivel_standard_lock_acquire(engine->references_lock);
    reference = reference_of_id_locked(engine, id);
    if (reference != NULL && reference->kind == REFERENCE_HANDLE) {
        end_locked(reference);
    }
    weivel_standard_lock_release(engine->references_lock);
}

void engine_references_detach(engine_connection *connection) {
    engine *engine = connection->engine;
    weivel_standard_lock_acquire(engine->references_lock);
    while (connection->owned_references != NULL) {
        end_locked(connection->owned_references);
    }
    while (connection->owned_descriptions != NULL) {
        detach_locked(connection->owned_descriptions);
    }
    weivel_standard_lock_release(engine->references_lock);
}

/* Adopted handles. */

int engine_adopted_token(engine *engine, const void *pointer, uint64_t *token) {
    engine_reference *reference;
    weivel_standard_lock_acquire(engine->references_lock);
    reference = adopted_of_pointer_locked(engine, pointer);
    if (reference != NULL) {
        *token = reference->token;
    }
    weivel_standard_lock_release(engine->references_lock);
    return reference != NULL;
}

void engine_adopted_crossed(engine *engine, const void *pointer, int change) {
    engine_reference *reference;
    engine_reference *gone = NULL;
    weivel_standard_lock_acquire(engine->references_lock);
    reference = adopted_of_pointer_locked(engine, pointer);
    if (reference != NULL) {
        if (change > 0) {
            reference->crossings++;
        } else if (reference->crossings > 0 && --reference->crossings == 0) {
            unlink_locked(engine, reference);
            gone = reference;
        }
    }
    weivel_standard_lock_release(engine->references_lock);
    if (gone != NULL) {
        engine_record_let_go(engine, gone->token, gone->id, gone->generation);
        free_reference(gone);
    }
}

static int adopts_a_handle(const weivel_standard_wire_engine_adoption *read) {
    return read->kind == (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_ADOPT_HANDLE && read->handle_type != NULL &&
           read->handle_type[0] != 0;
}

static int adopts_a_definition(const weivel_standard_wire_engine_adoption *read) {
    return read->kind == (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_ADOPT_DEFINITION && read->description != NULL &&
           weivel_standard_description_check(read->description, NULL) == WEIVEL_STATUS_OK &&
           (read->offered == NULL || read->offered_length == (read->description->operation_count + 7) / 8);
}

/** 1 when what the token was adopted as is what it is adopted as again: the same handle type, or a definition. */
static int adopted_alike(const engine_reference *found, const weivel_standard_wire_engine_adoption *read) {
    if (found->handle_type == NULL || read->kind != (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_ADOPT_HANDLE) {
        return found->handle_type == NULL && read->kind == (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_ADOPT_DEFINITION;
    }
    return strcmp(found->handle_type, read->handle_type) == 0;
}

/**
 * A definition the binding lends: a stand-in whose calls from across are served as SERVE records naming its token,
 * through a HOST provider of its own, and whose struct is what the codec lends under an entry like any C definition.
 * The reference is made unlinked, for engine_adopt to link.
 */
static engine_reference *adopt_definition(engine *engine, const weivel_standard_wire_engine_adoption *read) {
    engine_shape *shape = engine_shape_of(engine, read->description, NULL, 1);
    engine_stand_in *stand_in = shape == NULL ? NULL : engine_stand_in_make(engine, shape, BACKEND_HOST, read->offered);
    engine_provider *host;
    engine_reference *made;
    if (stand_in == NULL) {
        return NULL;
    }
    host = weivel_standard_memory_allocate_zeroed(1, sizeof *host);
    made = host == NULL ? NULL : new_reference(engine, REFERENCE_ADOPTED, stand_in->definition, NULL);
    if (made == NULL) {
        weivel_standard_memory_release(host);
        engine_stand_in_let_go(stand_in);
        return NULL;
    }
    host->serving = (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST;
    host->token = read->token;
    stand_in->host = host;
    stand_in->token = read->token;
    stand_in->reference = made->id;
    return made;
}

/** Undoes an adoption that lost the race to link its token, or could not be linked. */
static void discard_adopted(engine *engine, engine_reference *made) {
    engine_stand_in *stand_in = NULL;
    if (made->handle_type == NULL && engine_stand_in_owns(engine, made->pointer, &stand_in)) {
        engine_stand_in_let_go(stand_in);
    }
    free_reference(made);
}

/** Adopts a token once: the lookup and the link are one step under the references lock, so a token has one reference. */
engine_outcome engine_adopt(engine *engine, const weivel_standard_wire_engine_adoption *adoption, uint64_t *reference,
                            uint64_t *generation) {
    weivel_standard_wire_engine_adoption read;
    engine_reference *found;
    engine_reference *made;
    engine_outcome outcome = WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    weivel_standard_sized_read(&read, sizeof read, adoption);
    if (read.token == 0 || !(adopts_a_handle(&read) || adopts_a_definition(&read))) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    weivel_standard_lock_acquire(engine->references_lock);
    found = adopted_of_token_locked(engine, read.token);
    if (found != NULL) {
        *reference = found->id;
        *generation = found->generation;
        outcome = adopted_alike(found, &read) ? WEIVEL_STANDARD_WIRE_ENGINE_DONE : WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    weivel_standard_lock_release(engine->references_lock);
    if (found != NULL) {
        return outcome;
    }
    made = adopts_a_handle(&read) ? new_reference(engine, REFERENCE_ADOPTED, NULL, read.handle_type)
                                  : adopt_definition(engine, &read);
    if (made == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    made->token = read.token;
    made->generation = made->id;
    weivel_standard_lock_acquire(engine->references_lock);
    found = adopted_of_token_locked(engine, read.token);
    if (found != NULL) {
        outcome = adopted_alike(found, &read) ? WEIVEL_STANDARD_WIRE_ENGINE_DONE : WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    } else if (link_locked(engine, made, NULL)) {
        found = made;
        made = NULL;
    } else {
        outcome = WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    if (found != NULL) {
        *reference = found->id;
        *generation = found->generation;
    }
    weivel_standard_lock_release(engine->references_lock);
    if (made != NULL) {
        discard_adopted(engine, made);
    }
    return outcome;
}

/* Held answers a binding's calls were answered. */

uint64_t engine_hold_received_answer(engine *engine, engine_connection *connection, uint64_t call, size_t parameter,
                                     uint64_t answered_by, size_t release) {
    engine_received_held *held;
    engine_reference *made = make_reference(engine, REFERENCE_HELD_ANSWER, NULL, NULL, connection);
    if (made == NULL) {
        return 0;
    }
    made->answered_by = answered_by;
    made->release = release;
    weivel_standard_lock_acquire(connection->lock);
    for (held = connection->received_held; held != NULL && !(held->call == call && held->parameter == parameter);
         held = held->next) {
    }
    if (held != NULL) {
        held->answer = made->pointer;
    }
    weivel_standard_lock_release(connection->lock);
    if (held == NULL) {
        weivel_standard_lock_acquire(engine->references_lock);
        unlink_locked(engine, made);
        weivel_standard_lock_release(engine->references_lock);
        free_reference(made);
        return 0;
    }
    return made->id;
}

/* Releasing what the binding holds. */

/** What naming no held reference answers: ENDED for an id this engine gave, MALFORMED otherwise. */
static engine_outcome not_held(engine *engine, uint64_t id) {
    uint64_t last;
    weivel_standard_lock_acquire(engine->ids);
    last = engine->last_id;
    weivel_standard_lock_release(engine->ids);
    return id == 0 || id > last ? WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED : WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
}

/** Whether releasing `reference` ends it now: an adopted handle still crossed, or a description handed again, stays. */
static int ends_at_release_locked(engine_reference *reference) {
    if (reference->kind == REFERENCE_ADOPTED) {
        return reference->crossings == 0;
    }
    if (reference->kind == REFERENCE_DESCRIPTION && reference->handings > 1) {
        reference->handings--;
        return 0;
    }
    return 1;
}

/**
 * Ends the binding's holding: an adopted handle no call answered across is let go at once, one that crossed when the
 * peer releases it; a handle or a held answer the other side answered is released across, and one whose handle was
 * freed answers ENDED; a description is freed at its last handing; a received definition ends what calls into it
 * answered.
 */
engine_outcome engine_reference_release(engine *engine, uint64_t id) {
    engine_reference *reference;
    int let_go = 0;
    weivel_standard_lock_acquire(engine->references_lock);
    reference = reference_of_id_locked(engine, id);
    if (reference != NULL) {
        let_go = ends_at_release_locked(reference);
        if (let_go) {
            unlink_locked(engine, reference);
        }
    }
    weivel_standard_lock_release(engine->references_lock);
    if (reference == NULL) {
        return engine_release_received_definition(engine, id) == WEIVEL_STANDARD_WIRE_ENGINE_DONE
                   ? WEIVEL_STANDARD_WIRE_ENGINE_DONE
                   : not_held(engine, id);
    }
    if (!let_go) {
        return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    }
    if (reference->ended) {
        free_reference(reference);
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    if (reference->kind == REFERENCE_ADOPTED) {
        engine_stand_in *adopted = NULL;
        if (reference->handle_type == NULL && engine_stand_in_owns(engine, reference->pointer, &adopted)) {
            engine_stand_in_let_go(adopted);
        }
        engine_record_let_go(engine, reference->token, reference->id, reference->generation);
    } else if (reference->kind == REFERENCE_HANDLE) {
        engine_outcome outcome =
            engine_release_received_handle(engine, reference->answered_by, reference->id, reference->handle_type);
        free_reference(reference);
        return outcome;
    } else if (reference->kind == REFERENCE_HELD_ANSWER) {
        engine_release_received_answer(engine, reference->answered_by, reference->release, reference->pointer);
    }
    free_reference(reference);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

engine_outcome engine_reference_description(engine *engine, uint64_t id,
                                            const weivel_standard_description **description) {
    engine_staging staging;
    engine_staging_begin(&staging, engine, NULL);
    if (find_description(&staging, id, description) == WEIVEL_STATUS_OK) {
        return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    }
    return not_held(engine, id);
}
