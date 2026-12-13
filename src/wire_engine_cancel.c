#include "wire_engine_internal.h"

#include "allocation.h"
#include "described_paths.h"
#include "sized.h"

#include <string.h>

/**
 * @file
 * Cancelling what a dropped connection was serving (spec 9.12): for each call served on it whose operation a cancel of
 * its description names, a run of the cancelling operation on the same provider, its inputs copied from the running
 * call's, made under the connection's lock while the running call's inputs cannot be freed.
 */

typedef weivel_standard_described_type described_type;
typedef weivel_standard_described_operation described_operation;
typedef weivel_standard_described_parameter described_parameter;

/** Keeps a block the cancel run owns, freed with it; 0 when out of memory, the block then freed here. */
static int keep_block(engine_run *run, void *block) {
    void **grown;
    if (block == NULL) {
        return 0;
    }
    grown = weivel_standard_memory_reallocate(run->blocks, (run->block_count + 1) * sizeof *grown);
    if (grown == NULL) {
        weivel_standard_memory_release(block);
        return 0;
    }
    run->blocks = grown;
    run->blocks[run->block_count++] = block;
    return 1;
}

static void set_leading_size(const described_type *type, unsigned char *made) {
    uint32_t size = (uint32_t)type->size;
    if (type->member_count > 0 && described_is_leading_size(&type->members[0])) {
        memcpy(made, &size, sizeof size);
    }
}

/** A zeroed struct of `type` with its `size` set and every struct it points at made too, into `*made`. */
static int make_struct(engine_run *run, const weivel_standard_description *description, const described_type *type,
                       void **made) {
    unsigned char *block;
    size_t at;
    if (type == NULL) {
        return 0;
    }
    block = weivel_standard_memory_allocate_zeroed(1, type->size == 0 ? 1 : type->size);
    if (!keep_block(run, block)) {
        return 0;
    }
    set_leading_size(type, block);
    for (at = 0; at < type->member_count; at++) {
        const weivel_standard_described_member *member = &type->members[at];
        void *pointed = NULL;
        if (member->kind != WEIVEL_STANDARD_DESCRIBED_POINTER) {
            continue;
        }
        if (!make_struct(run, description, described_type_named(description, member->type), &pointed)) {
            return 0;
        }
        memcpy(block + member->offset, &pointed, sizeof pointed);
    }
    *made = block;
    return 1;
}

/** Gives each input of the cancel that points at a struct a struct of its own, so every copy has a place. */
static int make_input_structs(engine_run *run, const weivel_standard_description *description,
                              const described_operation *operation) {
    size_t at;
    for (at = 1; at < operation->parameter_count; at++) {
        const described_parameter *parameter = &operation->parameters[at];
        void *made = NULL;
        if (parameter->role != WEIVEL_STANDARD_DESCRIBED_INPUT ||
            parameter->kind != WEIVEL_STANDARD_DESCRIBED_POINTER) {
            continue;
        }
        if (!make_struct(run, description, described_type_named(description, parameter->type), &made)) {
            return 0;
        }
        memcpy(&run->variables[at - 1], &made, sizeof made);
    }
    return 1;
}

static char *copy_text(const char *text) {
    size_t length = strlen(text) + 1;
    char *copy = weivel_standard_memory_allocate(length);
    if (copy != NULL) {
        memcpy(copy, text, length);
    }
    return copy;
}

/** Copies one leaf; a TEXT is copied whole, since the running call may answer and free its own before the cancel runs. */
static int copy_leaf(engine_run *cancel, const weivel_standard_description *description,
                     const described_operation *cancelled, const described_operation *operation,
                     const weivel_standard_described_copy *copy, void *const *running) {
    described_path_end end;
    const unsigned char *from = described_path_address(description, cancelled, copy->from, running);
    unsigned char *to = described_path_address(description, operation, copy->to, (void *const *)cancel->arguments);
    const char *text;
    char *copied;
    if (to == NULL || !described_path_resolve(description, operation, copy->to, &end)) {
        return 0;
    }
    if (from == NULL) {
        return 1;
    }
    if (end.kind != WEIVEL_STANDARD_DESCRIBED_TEXT) {
        memcpy(to, from, described_copied_size(end.kind));
        return 1;
    }
    memcpy(&text, from, sizeof text);
    if (text == NULL) {
        return 1;
    }
    copied = copy_text(text);
    if (!keep_block(cancel, copied)) {
        return 0;
    }
    memcpy(to, &copied, sizeof copied);
    return 1;
}

static size_t operation_index(const weivel_standard_description *description, const char *name) {
    size_t at;
    for (at = 0; at < description->operation_count; at++) {
        if (strcmp(description->operations[at].name, name) == 0) {
            return at;
        }
    }
    return SIZE_MAX;
}

/** The cancel of `description` naming the running call's operation, or NULL when none cancels it. */
static const weivel_standard_described_cancel *cancel_of(const weivel_standard_description *description,
                                                          const char *operation) {
    weivel_standard_description own;
    size_t at;
    weivel_standard_sized_read(&own, sizeof own, description);
    for (at = 0; at < own.cancel_count; at++) {
        if (strcmp(own.cancels[at].cancelled, operation) == 0) {
            return &own.cancels[at];
        }
    }
    return NULL;
}

/** Counts a cancel run in as a served run counts in, so the drop waits for it and its provider stays served. */
static void count_cancel_in(engine_connection *connection, engine_run *cancel) {
    engine_entry *entry;
    connection->runs_in_flight++;
    if (cancel->provider != NULL) {
        engine_provider_count(connection->engine, cancel->provider, 1);
    }
    entry = cancel->entry == 0 ? NULL : engine_entry_find(connection, cancel->entry);
    if (entry != NULL) {
        entry->calls++;
    } else {
        cancel->entry = 0;
    }
}

/** The run cancelling `running`, its inputs copied; NULL when nothing cancels it or memory runs out. */
static engine_run *cancel_for(engine_connection *connection, const engine_run *running) {
    const weivel_standard_description *description = running->shape->description;
    const described_operation *cancelled = &description->operations[running->operation];
    const weivel_standard_described_cancel *cancel = cancel_of(description, cancelled->name);
    size_t operation = cancel == NULL ? SIZE_MAX : operation_index(description, cancel->operation);
    engine_run *made;
    size_t at;
    if (operation == SIZE_MAX) {
        return NULL;
    }
    made = engine_run_prepare(connection->engine, running->shape, operation);
    if (made == NULL || !make_input_structs(made, description, &description->operations[operation])) {
        engine_run_free(made);
        return NULL;
    }
    for (at = 0; at < cancel->copy_count; at++) {
        if (!copy_leaf(made, description, cancelled, &description->operations[operation], &cancel->copies[at],
                       (void *const *)running->arguments)) {
            engine_run_free(made);
            return NULL;
        }
    }
    made->kind = RUN_CANCEL;
    made->invoker = NULL;
    made->blocking = 0;
    made->connection = connection;
    engine_connection_retain(connection);
    made->provider = running->provider;
    made->definition = running->definition;
    made->target = running->target;
    made->entry = running->entry;
    return made;
}

engine_run *engine_cancels_take_locked(engine_connection *connection) {
    engine_run *cancels = NULL;
    engine_run *running;
    for (running = connection->serving_runs; running != NULL; running = running->serving_next) {
        engine_run *cancel;
        if (running->cancel_queued) {
            continue;
        }
        running->cancel_queued = 1;
        cancel = cancel_for(connection, running);
        if (cancel != NULL) {
            count_cancel_in(connection, cancel);
            cancel->next = cancels;
            cancels = cancel;
        }
    }
    return cancels;
}
