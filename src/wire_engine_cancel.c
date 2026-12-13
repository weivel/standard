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
    if (block == NULL) {
        return 0;
    }
    if (run->block_count == run->block_capacity) {
        size_t capacity = run->block_capacity == 0 ? 4 : run->block_capacity * 2;
        void **grown = weivel_standard_memory_reallocate(run->blocks, capacity * sizeof *grown);
        if (grown == NULL) {
            weivel_standard_memory_release(block);
            return 0;
        }
        run->blocks = grown;
        run->block_capacity = capacity;
    }
    run->blocks[run->block_count++] = block;
    return 1;
}

/** A zeroed struct of `type`, its `size` set, kept by the cancel run `context`, for a pointer a copy leads through. */
static void *make_struct(void *context, const described_type *type) {
    engine_run *run = context;
    unsigned char *block = weivel_standard_memory_allocate_zeroed(1, type->size == 0 ? 1 : type->size);
    uint32_t size = (uint32_t)type->size;
    if (!keep_block(run, block)) {
        return NULL;
    }
    if (type->member_count > 0 && described_is_leading_size(&type->members[0])) {
        memcpy(block, &size, sizeof size);
    }
    return block;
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
    unsigned char *to;
    const char *text;
    char *copied;
    if (from == NULL) {
        return 1;
    }
    to = described_path_address_making(description, operation, copy->to, (void *const *)cancel->arguments,
                                       make_struct, cancel);
    if (to == NULL || !described_path_resolve(description, operation, copy->to, &end)) {
        return 0;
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
    connection->cancels_running++;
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
    if (made == NULL) {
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
