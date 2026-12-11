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

/** Keeps a mirror under its connection's index and in the engine's registry. */
static int keep_mirror(engine_connection *connection, engine_mirror *mirror) {
    engine *engine = connection->engine;
    engine_mirror **grown;
    weivel_standard_lock_acquire(connection->lock);
    grown = weivel_standard_memory_reallocate(connection->mirrors, (connection->mirror_count + 1) * sizeof *grown);
    if (grown != NULL) {
        connection->mirrors = grown;
        grown[connection->mirror_count++] = mirror;
    }
    weivel_standard_lock_release(connection->lock);
    if (grown == NULL) {
        return 0;
    }
    weivel_standard_lock_acquire(engine->registry);
    mirror->next = engine->all_mirrors;
    engine->all_mirrors = mirror;
    weivel_standard_lock_release(engine->registry);
    return 1;
}

static void announce_mirror(engine *engine, const engine_mirror *mirror) {
    char text[256];
    if (mirror->verdict != (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_VERDICT_OK) {
        snprintf(text, sizeof text, "the export's %s is not imported: %s", mirror->capability,
                 mirror->verdict == (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_VERDICT_UNKNOWN
                     ? "no library loaded here publishes its contract"
                     : "the contract a library here publishes differs from the export's");
        engine_log(engine, WEIVEL_STANDARD_WIRE_ENGINE_WARNING, text);
    }
    engine_record_mirror(engine, mirror);
}

engine_outcome engine_read_list(engine_connection *connection, const uint8_t *payload, size_t length) {
    list_reader reader = {payload, length};
    uint32_t version;
    uint32_t count;
    uint32_t at;
    if (!read_u32(&reader, &version) || !read_u32(&reader, &count)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    if (version != (uint32_t)WEIVEL_STANDARD_WIRE_VERSION) {
        char text[160];
        snprintf(text, sizeof text, "the export speaks wire version %u and this program %u", (unsigned)version,
                 (unsigned)WEIVEL_STANDARD_WIRE_VERSION);
        engine_log(connection->engine, WEIVEL_STANDARD_WIRE_ENGINE_WARNING, text);
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    weivel_standard_lock_acquire(connection->lock);
    connection->state = STATE_OPEN;
    weivel_standard_lock_release(connection->lock);
    for (at = 0; at < count; at++) {
        engine_mirror *mirror = read_entry(connection, &reader, at);
        if (mirror == NULL) {
            break;
        }
        if (!keep_mirror(connection, mirror)) {
            free_mirror(mirror);
            break;
        }
        announce_mirror(connection->engine, mirror);
    }
    engine_announce_deadline(connection->engine);
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

/** Marks a mirror withdrawn and queues WITHDRAWN for its host; 0 for an index never listed or withdrawn twice. */
static int withdraw_mirror(engine_connection *connection, uint32_t index) {
    engine_mirror *mirror = NULL;
    weivel_standard_lock_acquire(connection->lock);
    if (index < connection->mirror_count && !connection->mirrors[index]->withdrawn) {
        mirror = connection->mirrors[index];
        mirror->withdrawn = 1;
    }
    weivel_standard_lock_release(connection->lock);
    if (mirror == NULL) {
        return 0;
    }
    if (mirror->verdict != (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_VERDICT_OK) {
        weivel_standard_wire_buffer frame;
        engine_frame_begin(&frame, WEIVEL_STANDARD_WIRE_WITHDRAWN, 0, 0, WEIVEL_STATUS_OK);
        engine_put_u32(&frame, index);
        engine_send(connection, &frame, 1);
        return 1;
    }
    engine_record_u64(connection->engine, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_WITHDRAWN, connection, mirror->id);
    return 1;
}

engine_outcome engine_read_list_update(engine_connection *connection, const uint8_t *payload, size_t length) {
    list_reader reader = {payload, length};
    uint32_t withdrawn;
    uint32_t added;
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
    if (!read_u32(&reader, &added)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    for (at = 0; at < added; at++) {
        uint32_t index;
        engine_mirror *mirror;
        size_t expected;
        weivel_standard_lock_acquire(connection->lock);
        expected = connection->mirror_count;
        weivel_standard_lock_release(connection->lock);
        if (!read_u32(&reader, &index) || index != expected) {
            return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
        }
        mirror = read_entry(connection, &reader, index);
        if (mirror == NULL) {
            return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
        }
        if (!keep_mirror(connection, mirror)) {
            free_mirror(mirror);
            return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
        }
        announce_mirror(connection->engine, mirror);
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

engine_outcome engine_mirrored_call(weivel_standard_wire_engine *handle, uint64_t id, uint32_t outcome) {
    engine *engine = ENGINE_OF(handle);
    engine_mirror *mirror;
    if (engine == NULL || (outcome != (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_ACTIVE &&
                           outcome != (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_REFUSED)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    mirror = engine_mirror_of(engine, id);
    if (mirror == NULL || mirror->verdict != (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_VERDICT_OK) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    weivel_standard_lock_acquire(mirror->connection->lock);
    mirror->state = outcome;
    weivel_standard_lock_release(mirror->connection->lock);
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

engine_outcome engine_forget_call(weivel_standard_wire_engine *handle, uint64_t id) {
    engine *engine = ENGINE_OF(handle);
    engine_mirror *mirror;
    engine_connection *connection;
    int answer_withdrawal;
    int ended;
    if (engine == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    mirror = engine_mirror_of(engine, id);
    if (mirror == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    connection = mirror->connection;
    weivel_standard_lock_acquire(connection->lock);
    if (mirror->forgotten) {
        weivel_standard_lock_release(connection->lock);
        return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
    }
    mirror->forgotten = 1;
    answer_withdrawal = mirror->withdrawn;
    ended = connection->state == STATE_ENDED;
    weivel_standard_lock_release(connection->lock);
    if (mirror->stand_in != NULL) {
        engine_stand_in_let_go(mirror->stand_in);
    }
    if (ended) {
        return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    }
    release_held_of(connection, mirror);
    engine_release_attached(connection, mirror->id);
    if (answer_withdrawal) {
        weivel_standard_wire_buffer frame;
        engine_frame_begin(&frame, WEIVEL_STANDARD_WIRE_WITHDRAWN, 0, 0, WEIVEL_STATUS_OK);
        engine_put_u32(&frame, mirror->index);
        engine_send(connection, &frame, 0);
    }
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

void engine_mirrors_end(engine_connection *connection) {
    size_t at;
    for (at = 0; at < connection->mirror_count; at++) {
        engine_mirror *mirror = connection->mirrors[at];
        int withdraws;
        weivel_standard_lock_acquire(connection->lock);
        withdraws = !mirror->withdrawn && !mirror->forgotten &&
                    mirror->verdict == (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_VERDICT_OK;
        mirror->withdrawn = 1;
        weivel_standard_lock_release(connection->lock);
        if (mirror->stand_in != NULL) {
            engine_stand_in_let_go(mirror->stand_in);
        }
        if (withdraws) {
            engine_record_u64(connection->engine, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_WITHDRAWN, NULL, mirror->id);
        }
    }
}

/** The stand-in a mirror's capability is provided by, made on first request. */
engine_outcome engine_mirror_stand_in(engine *engine, engine_mirror *mirror, const void **definition) {
    engine_stand_in *made = NULL;
    weivel_standard_lock_acquire(mirror->connection->lock);
    made = mirror->stand_in;
    weivel_standard_lock_release(mirror->connection->lock);
    if (made == NULL) {
        if (mirror->verdict != (uint32_t)WEIVEL_STANDARD_WIRE_ENGINE_VERDICT_OK || mirror->forgotten) {
            return WEIVEL_STANDARD_WIRE_ENGINE_ENDED;
        }
        made = engine_stand_in_make(engine, mirror->contract->shape, BACKEND_ENTRY, mirror->offered);
        if (made == NULL) {
            return WEIVEL_STANDARD_WIRE_ENGINE_REFUSED;
        }
        made->connection = mirror->connection;
        made->target = mirror->index;
        made->reference = mirror->id;
        made->mirror = mirror;
        weivel_standard_lock_acquire(mirror->connection->lock);
        if (mirror->stand_in == NULL) {
            mirror->stand_in = made;
            if (mirror->withdrawn || mirror->connection->state == STATE_ENDED) {
                engine_stand_in_let_go(made);
            }
        } else {
            engine_stand_in_let_go(made);
            made = mirror->stand_in;
        }
        weivel_standard_lock_release(mirror->connection->lock);
    }
    *definition = made->definition;
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}
