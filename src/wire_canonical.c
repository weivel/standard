#include "wire_canonical.h"

#include "sized.h"
#include "wire_bytes.h"
#include "wire_walk.h"

#include <string.h>

typedef struct emitting {
    const wire_canonical_sink *sink;
    int for_serving;
    wire_canonical_fault fault;
} emitting;

static int put(emitting *state, const void *bytes, size_t length) {
    if (state->sink->put(state->sink->context, bytes, length)) {
        return 1;
    }
    state->fault = WIRE_CANONICAL_SINK;
    return 0;
}

static int put_u8(emitting *state, uint8_t value) {
    return put(state, &value, 1);
}

static int put_u32(emitting *state, uint32_t value) {
    uint8_t encoded[4];
    wire_put_u32(encoded, value);
    return put(state, encoded, sizeof encoded);
}

static int put_count(emitting *state, size_t count) {
    if (count > UINT32_MAX) {
        state->fault = WIRE_CANONICAL_TOO_LONG;
        return 0;
    }
    return put_u32(state, (uint32_t)count);
}

/** A name as the codec writes a TEXT: a presence byte, then a `u32` length and the bytes. */
static int put_text(emitting *state, const char *text) {
    size_t length;
    if (text == NULL) {
        return put_u8(state, 0);
    }
    length = strlen(text);
    if (!weivel_standard_wire_text_is_clean(text, length)) {
        state->fault = WIRE_CANONICAL_UNCLEAN;
        return 0;
    }
    return put_u8(state, 1) && put_count(state, length) && put(state, text, length);
}

static int put_member(emitting *state, const weivel_standard_described_member *member) {
    return put_text(state, member->name) && put_u32(state, member->kind) && put_u32(state, member->element) &&
           put_text(state, member->type) && put_text(state, member->count) && put_text(state, member->release);
}

static int put_types(emitting *state, const weivel_standard_description *description) {
    size_t type;
    size_t member;
    if (!put_count(state, description->type_count)) {
        return 0;
    }
    for (type = 0; type < description->type_count; type++) {
        const weivel_standard_described_type *described = &description->types[type];
        if (!put_text(state, described->name) || !put_count(state, described->member_count)) {
            return 0;
        }
        for (member = 0; member < described->member_count; member++) {
            if (!put_member(state, &described->members[member])) {
                return 0;
            }
        }
    }
    return 1;
}

static int put_enums(emitting *state, const weivel_standard_description *description) {
    size_t number;
    size_t entry;
    if (!put_count(state, description->enum_count)) {
        return 0;
    }
    for (number = 0; number < description->enum_count; number++) {
        const weivel_standard_described_enum *described = &description->enums[number];
        if (!put_text(state, described->name) || !put_count(state, described->entry_count)) {
            return 0;
        }
        for (entry = 0; entry < described->entry_count; entry++) {
            if (!put_text(state, described->entries[entry].name) ||
                !put_u32(state, described->entries[entry].number)) {
                return 0;
            }
        }
    }
    return 1;
}

static int put_parameter(emitting *state, const weivel_standard_described_parameter *parameter) {
    return put_text(state, parameter->name) && put_u32(state, parameter->kind) && put_u32(state, parameter->role) &&
           put_u32(state, parameter->element) && put_text(state, parameter->type) &&
           put_text(state, parameter->count) && put_text(state, parameter->release);
}

static int put_operations(emitting *state, const weivel_standard_description *description) {
    size_t operation;
    size_t at;
    if (!put_count(state, description->operation_count)) {
        return 0;
    }
    for (operation = 0; operation < description->operation_count; operation++) {
        const weivel_standard_described_operation *described = &description->operations[operation];
        if (!put_text(state, described->name) || !put_u32(state, described->returns) ||
            !put_count(state, described->parameter_count)) {
            return 0;
        }
        for (at = 0; at < described->parameter_count; at++) {
            if (!put_parameter(state, &described->parameters[at])) {
                return 0;
            }
        }
    }
    return 1;
}

static int put_names(emitting *state, const char *const *names, size_t count) {
    size_t at;
    if (!put_count(state, count)) {
        return 0;
    }
    for (at = 0; at < count; at++) {
        if (!put_text(state, names[at])) {
            return 0;
        }
    }
    return 1;
}

static int put_cancel(emitting *state, const weivel_standard_described_cancel *cancel) {
    size_t at;
    if (!put_text(state, cancel->operation) || !put_text(state, cancel->cancelled) ||
        !put_count(state, cancel->copy_count)) {
        return 0;
    }
    for (at = 0; at < cancel->copy_count; at++) {
        if (!put_text(state, cancel->copies[at].to) || !put_text(state, cancel->copies[at].from)) {
            return 0;
        }
    }
    return 1;
}

static int put_cancels(emitting *state, const weivel_standard_description *description) {
    size_t at;
    if (!put_count(state, description->cancel_count)) {
        return 0;
    }
    for (at = 0; at < description->cancel_count; at++) {
        if (!put_cancel(state, &description->cancels[at])) {
            return 0;
        }
    }
    return 1;
}

static int put_description(emitting *state, const weivel_standard_description *given) {
    weivel_standard_description own;
    size_t at;
    weivel_standard_sized_read(&own, sizeof own, given);
    if (!put_text(state, own.definition) || !put_types(state, &own) || !put_enums(state, &own) ||
        !put_operations(state, &own)) {
        return 0;
    }
    if (state->for_serving && !put_names(state, own.blocking, own.blocking_count)) {
        return 0;
    }
    if (!put_names(state, own.borrowing, own.borrowing_count) || (state->for_serving && !put_cancels(state, &own)) ||
        !put_count(state, own.definition_count)) {
        return 0;
    }
    for (at = 0; at < own.definition_count; at++) {
        if (!put_description(state, own.definitions[at])) {
            return 0;
        }
    }
    return 1;
}

wire_canonical_fault weivel_standard_wire_canonical_emit(const weivel_standard_description *description,
                                                         int for_serving, const wire_canonical_sink *sink) {
    emitting state;
    state.sink = sink;
    state.for_serving = for_serving;
    state.fault = WIRE_CANONICAL_DONE;
    put_description(&state, description);
    return state.fault;
}

size_t weivel_standard_wire_canonical_nodes(const weivel_standard_description *given) {
    weivel_standard_description own;
    size_t nodes;
    size_t at;
    weivel_standard_sized_read(&own, sizeof own, given);
    nodes = 1 + own.type_count + own.enum_count + own.operation_count + own.blocking_count + own.borrowing_count +
            own.cancel_count;
    for (at = 0; at < own.cancel_count; at++) {
        nodes += own.cancels[at].copy_count;
    }
    for (at = 0; at < own.type_count; at++) {
        nodes += own.types[at].member_count;
    }
    for (at = 0; at < own.enum_count; at++) {
        nodes += own.enums[at].entry_count;
    }
    for (at = 0; at < own.operation_count; at++) {
        nodes += own.operations[at].parameter_count;
    }
    for (at = 0; at < own.definition_count; at++) {
        nodes += weivel_standard_wire_canonical_nodes(own.definitions[at]);
    }
    return nodes;
}

size_t weivel_standard_wire_canonical_most_types(const weivel_standard_description *given) {
    weivel_standard_description own;
    size_t most;
    size_t at;
    weivel_standard_sized_read(&own, sizeof own, given);
    most = own.type_count;
    for (at = 0; at < own.definition_count; at++) {
        size_t nested = weivel_standard_wire_canonical_most_types(own.definitions[at]);
        most = nested > most ? nested : most;
    }
    return most;
}
