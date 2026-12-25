#include "contract_layout.h"

#include "allocation.h"
#include "described_paths.h"
#include "natural_layout.h"

#include "weivel/contracts.h"

#include <string.h>

/** The structs of one definition being laid out, a mark for each. */
typedef struct laying_out {
    const contract_definition *definition;
    natural_layout layout;
    unsigned char *marks;
    /** How many structs deep each holds others by value, itself the first, once it is laid out. */
    size_t *heights;
    /** How many structs are being laid out, each held by the one before. */
    size_t open;
    /** Why a struct was refused here, NULL while none was. */
    const char *why;
} laying_out;

enum { NOT_LAID_OUT = 0, LAYING_OUT = 1, LAID_OUT = 2 };

static int refuse(laying_out *state, const char *why) {
    if (state->why == NULL) {
        state->why = why;
    }
    return 0;
}

/** Turns the number of members counted into the first shape into the offset it ends at. */
static void end_first_shape(weivel_standard_described_type *type, size_t members) {
    const weivel_standard_described_member *last = members == 0 ? NULL : &type->members[members - 1];
    type->first_shape = last == NULL ? type->size : last->offset + last->size;
}

static size_t height_of(const laying_out *state, const weivel_standard_described_type *type) {
    const weivel_standard_description *description = state->definition->description;
    size_t height = 0;
    size_t at;
    for (at = 0; at < type->member_count; at++) {
        const weivel_standard_described_type *held =
            type->members[at].kind != WEIVEL_STANDARD_DESCRIBED_STRUCT || type->members[at].type == NULL
                ? NULL
                : described_type_named(description, type->members[at].type);
        size_t below = held == NULL ? 0 : state->heights[held - description->types];
        height = below > height ? below : height;
    }
    return height + 1;
}

static int refuse_depth(laying_out *state) {
    return refuse(state, "its structs hold each other by value deeper than a contract may");
}

static int lay_out_struct(void *context, size_t at) {
    laying_out *state = context;
    weivel_standard_described_type *type =
        (weivel_standard_described_type *)(void *)state->definition->description->types + at;
    if (state->marks[at] == LAID_OUT) {
        return 1;
    }
    if (state->marks[at] == LAYING_OUT) {
        return refuse(state, "a struct holds itself by value");
    }
    if (state->open == WEIVEL_STANDARD_CONTRACT_HELD_LIMIT) {
        return refuse_depth(state);
    }
    state->marks[at] = LAYING_OUT;
    state->open++;
    if (!weivel_standard_lay_out_naturally(&state->layout, at)) {
        return state->layout.refused != NULL && refuse(state, state->layout.refused);
    }
    end_first_shape(type, type->first_shape);
    state->open--;
    state->heights[at] = height_of(state, type);
    if (state->heights[at] > WEIVEL_STANDARD_CONTRACT_HELD_LIMIT) {
        return refuse_depth(state);
    }
    state->marks[at] = LAID_OUT;
    return 1;
}

/** A definition's first shape that counts operations ends at the last of them, past every member. */
static void end_definition_first_shape(const contract_definition *definition) {
    const weivel_standard_description *description = definition->description;
    size_t counted = definition->operations_in_first_shape;
    size_t at;
    for (at = 0; counted > 0 && at < description->type_count; at++) {
        if (weivel_standard_is_definition_struct(description, at)) {
            ((weivel_standard_described_type *)(void *)description->types)[at].first_shape =
                description->operations[counted - 1].offset + sizeof(void (*)(void));
        }
    }
}

static int lay_out_structs(laying_out *state) {
    size_t at;
    for (at = 0; at < state->definition->description->type_count; at++) {
        if (!lay_out_struct(state, at)) {
            return 0;
        }
    }
    end_definition_first_shape(state->definition);
    return 1;
}

weivel_status contract_lay_out(const contract_definition *definition, const char **why) {
    size_t count = definition->description->type_count + 1;
    laying_out state = {definition, {definition->description, NULL, lay_out_struct, NULL, NULL}, NULL, NULL, 0, NULL};
    weivel_status status = WEIVEL_STATUS_OUT_OF_MEMORY;
    state.layout.context = &state;
    state.layout.alignments = weivel_standard_memory_allocate_zeroed(count, sizeof *state.layout.alignments);
    state.marks = weivel_standard_memory_allocate_zeroed(count, 1);
    state.heights = weivel_standard_memory_allocate_zeroed(count, sizeof *state.heights);
    if (state.layout.alignments != NULL && state.marks != NULL && state.heights != NULL) {
        status = lay_out_structs(&state) ? WEIVEL_STATUS_OK : WEIVEL_STATUS_REFUSED;
    }
    weivel_standard_memory_release(state.layout.alignments);
    weivel_standard_memory_release(state.marks);
    weivel_standard_memory_release(state.heights);
    *why = state.why;
    return status;
}
