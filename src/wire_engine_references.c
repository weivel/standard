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

static engine_reference *reference_of_id_locked(engine *engine, uint64_t id) {
    engine_reference *reference;
    for (reference = engine->references; reference != NULL && reference->id != id; reference = reference->next) {
    }
    return reference;
}

static engine_reference *reference_of_pointer_locked(engine *engine, const void *pointer) {
    engine_reference *reference;
    for (reference = engine->references; reference != NULL && reference->pointer != pointer;
         reference = reference->next) {
    }
    return reference;
}

static engine_reference *adopted_of_token_locked(engine *engine, uint64_t token) {
    engine_reference *reference;
    for (reference = engine->references;
         reference != NULL && !(reference->kind == REFERENCE_ADOPTED && reference->token == token);
         reference = reference->next) {
    }
    return reference;
}

static void unlink_locked(engine *engine, engine_reference *gone) {
    engine_reference **link;
    for (link = &engine->references; *link != NULL; link = &(*link)->next) {
        if (*link == gone) {
            *link = gone->next;
            return;
        }
    }
}

static void free_reference(engine_reference *reference) {
    if (reference->kind == REFERENCE_DESCRIPTION) {
        engine_description_free(reference->pointer);
    }
    weivel_standard_memory_release(reference->handle_type);
    weivel_standard_memory_release(reference);
}

void engine_references_free(engine *engine) {
    while (engine->references != NULL) {
        engine_reference *reference = engine->references;
        engine->references = reference->next;
        free_reference(reference);
    }
}

/** Makes a reference and links it, its pointer the reference itself when `pointer` is NULL. */
static engine_reference *make_reference(engine *engine, uint32_t kind, void *pointer, const char *handle_type) {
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
    weivel_standard_lock_acquire(engine->references_lock);
    made->next = engine->references;
    engine->references = made;
    weivel_standard_lock_release(engine->references_lock);
    return made;
}

/* The staged form's handles. */

static weivel_status identify_handle(void *context, const char *type, void *handle, uint64_t *id) {
    engine *engine = context;
    engine_reference *reference;
    weivel_standard_lock_acquire(engine->references_lock);
    reference = reference_of_pointer_locked(engine, handle);
    *id = reference == NULL ? 0 : reference->id;
    weivel_standard_lock_release(engine->references_lock);
    if (reference != NULL) {
        return WEIVEL_STATUS_OK;
    }
    reference = make_reference(engine, REFERENCE_HANDLE, handle, type);
    if (reference == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    *id = reference->id;
    return WEIVEL_STATUS_OK;
}

static int names_a_handle(const engine_reference *reference, const char *type) {
    return (reference->kind == REFERENCE_ADOPTED || reference->kind == REFERENCE_HANDLE) &&
           reference->handle_type != NULL && type != NULL && strcmp(reference->handle_type, type) == 0;
}

static weivel_status find_handle(void *context, const char *type, uint64_t id, void **handle) {
    engine *engine = context;
    engine_reference *reference;
    weivel_status status = WEIVEL_STATUS_REFUSED;
    weivel_standard_lock_acquire(engine->references_lock);
    reference = reference_of_id_locked(engine, id);
    if (reference != NULL && names_a_handle(reference, type)) {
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
    if (!engine_stand_in_owns(context, definition, &stand_in) || stand_in->reference == 0) {
        return WEIVEL_STATUS_REFUSED;
    }
    *whose = WEIVEL_STANDARD_WIRE_SENDERS;
    *id = stand_in->reference;
    return WEIVEL_STATUS_OK;
}

static weivel_status find_definition(void *context, const weivel_standard_description *description, uint32_t whose,
                                     uint64_t id, const uint8_t *offered, size_t offered_length,
                                     const weivel_standard_description **recorded, const void **definition) {
    engine *engine = context;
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

static weivel_status identify_description(void *context, const weivel_standard_description *description,
                                          uint64_t *reference) {
    weivel_standard_description *copy = engine_description_copy(description);
    engine_reference *made;
    if (copy == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    made = make_reference(context, REFERENCE_DESCRIPTION, copy, NULL);
    if (made == NULL) {
        engine_description_free(copy);
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    *reference = made->id;
    return WEIVEL_STATUS_OK;
}

static weivel_status find_description(void *context, uint64_t id, const weivel_standard_description **description) {
    engine *engine = context;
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

void engine_staging_begin(engine_staging *staging, engine *engine) {
    memset(staging, 0, sizeof *staging);
    staging->engine = engine;
    staging->handles.size = (uint32_t)sizeof staging->handles;
    staging->handles.context = engine;
    staging->handles.identify = identify_handle;
    staging->handles.find = find_handle;
    staging->handles.name_definition = name_definition;
    staging->handles.find_definition = find_definition;
    staging->staged.context = engine;
    staging->staged.identify_description = identify_description;
    staging->staged.find_description = find_description;
}

/* Adopted handles. */

int engine_adopted_token(engine *engine, const void *pointer, uint64_t *token) {
    engine_reference *reference;
    weivel_standard_lock_acquire(engine->references_lock);
    reference = reference_of_pointer_locked(engine, pointer);
    if (reference != NULL && reference->kind == REFERENCE_ADOPTED) {
        *token = reference->token;
    } else {
        reference = NULL;
    }
    weivel_standard_lock_release(engine->references_lock);
    return reference != NULL;
}

void engine_adopted_crossed(engine *engine, const void *pointer, int change) {
    engine_reference *reference;
    engine_reference *gone = NULL;
    weivel_standard_lock_acquire(engine->references_lock);
    reference = reference_of_pointer_locked(engine, pointer);
    if (reference != NULL && reference->kind == REFERENCE_ADOPTED) {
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
    made = host == NULL ? NULL : make_reference(engine, REFERENCE_ADOPTED, stand_in->definition, NULL);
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

engine_outcome engine_adopt(engine *engine, const weivel_standard_wire_engine_adoption *adoption, uint64_t *reference,
                            uint64_t *generation) {
    weivel_standard_wire_engine_adoption read;
    engine_reference *found;
    weivel_standard_sized_read(&read, sizeof read, adoption);
    if (read.token == 0 || !(adopts_a_handle(&read) || adopts_a_definition(&read))) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    weivel_standard_lock_acquire(engine->references_lock);
    found = adopted_of_token_locked(engine, read.token);
    if (found != NULL) {
        *reference = found->id;
        *generation = found->generation;
    }
    weivel_standard_lock_release(engine->references_lock);
    if (found != NULL) {
        return adopted_alike(found, &read) ? WEIVEL_STANDARD_WIRE_ENGINE_DONE : WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    found = adopts_a_handle(&read) ? make_reference(engine, REFERENCE_ADOPTED, NULL, read.handle_type)
                                   : adopt_definition(engine, &read);
    if (found == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_OUT_OF_MEMORY;
    }
    found->token = read.token;
    found->generation = found->id;
    *reference = found->id;
    *generation = found->generation;
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/* Held answers a binding's calls were answered. */

uint64_t engine_hold_received_answer(engine *engine, engine_connection *connection, uint64_t call, size_t parameter,
                                     uint64_t answered_by, size_t release) {
    engine_received_held *held;
    engine_reference *made = make_reference(engine, REFERENCE_HELD_ANSWER, NULL, NULL);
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

/**
 * Ends the binding's holding: an adopted handle no call answered across is let go at once, one that crossed when the
 * peer releases it; a handle or a held answer the other side answered is released across; a description is freed; a
 * received definition ends what calls into it answered.
 */
engine_outcome engine_reference_release(engine *engine, uint64_t id) {
    engine_reference *reference;
    engine_reference held = {0};
    int let_go = 0;
    weivel_standard_lock_acquire(engine->references_lock);
    reference = reference_of_id_locked(engine, id);
    if (reference != NULL) {
        held = *reference;
        let_go = reference->kind != REFERENCE_ADOPTED || reference->crossings == 0;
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
    if (held.kind == REFERENCE_ADOPTED) {
        engine_stand_in *adopted = NULL;
        if (held.handle_type == NULL && engine_stand_in_owns(engine, held.pointer, &adopted)) {
            engine_stand_in_let_go(adopted);
        }
        engine_record_let_go(engine, held.token, held.id, held.generation);
    } else if (held.kind == REFERENCE_HANDLE) {
        engine_release_received_handle(engine, held.pointer, held.handle_type);
    } else if (held.kind == REFERENCE_HELD_ANSWER) {
        engine_release_received_answer(engine, held.answered_by, held.release, held.pointer);
    }
    free_reference(reference);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

engine_outcome engine_reference_description(engine *engine, uint64_t id,
                                            const weivel_standard_description **description) {
    if (find_description(engine, id, description) == WEIVEL_STATUS_OK) {
        return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    }
    return not_held(engine, id);
}
