#include "contract_nesting.h"

#include "allocation.h"
#include "described_paths.h"

#include "weivel/contracts.h"

#include <string.h>

/** A definition on the walk: `entered` while those it nests are walked, `lines` and `height` with them once `left`. */
typedef struct visit {
    int entered;
    int left;
    size_t lines;
    size_t height;
} visit;

typedef struct nesting {
    contract_text *text;
    const contract_definition *definitions;
    size_t count;
    visit *visits;
    /** How many definitions the walk has entered, so the next one entered must be the one standing there. */
    size_t entered;
    contract_take take;
    void *context;
} nesting;

/** A struct whose members are being walked, `member` the next. */
typedef struct walked_struct {
    const weivel_standard_described_type *type;
    size_t member;
} walked_struct;

/**
 * The definitions one description reaches, by their place in the contract; the structs already walked for it; and those
 * being walked, each reached from the one before.
 */
typedef struct reaching {
    const nesting *state;
    const weivel_standard_description *description;
    size_t *reached;
    size_t reached_count;
    unsigned char *walked;
    walked_struct *open;
    size_t open_count;
} reaching;

static size_t place_of(const nesting *state, const char *name) {
    size_t at;
    for (at = 0; name != NULL && at < state->count; at++) {
        if (strcmp(state->definitions[at].description->definition, name) == 0) {
            return at;
        }
    }
    return state->count;
}

/** A name no definition of the contract has is left to the check of the description, which refuses it by its path. */
static void reach_definition(reaching *walk, const char *name) {
    size_t place = place_of(walk->state, name);
    size_t at;
    for (at = 0; at < walk->reached_count; at++) {
        if (walk->reached[at] == place) {
            return;
        }
    }
    if (place < walk->state->count) {
        walk->reached[walk->reached_count++] = place;
    }
}

static void open_struct(reaching *walk, const char *name) {
    const weivel_standard_described_type *type = name == NULL ? NULL : described_type_named(walk->description, name);
    size_t at = type == NULL ? 0 : (size_t)(type - walk->description->types);
    if (type != NULL && !walk->walked[at]) {
        walk->walked[at] = 1;
        walk->open[walk->open_count].type = type;
        walk->open[walk->open_count++].member = 0;
    }
}

static void take_reference(reaching *walk, uint32_t kind, uint32_t element, const char *type) {
    if (kind == WEIVEL_STANDARD_DESCRIBED_DEFINITION) {
        reach_definition(walk, type);
    } else if (kind == WEIVEL_STANDARD_DESCRIBED_STRUCT || element == WEIVEL_STANDARD_DESCRIBED_STRUCT) {
        open_struct(walk, type);
    }
}

/** @implNote A list and no recursion, since a chain of pointers may be as long as a definition has structs. */
static void walk_open_structs(reaching *walk) {
    while (walk->open_count > 0) {
        walked_struct *innermost = &walk->open[walk->open_count - 1];
        if (innermost->member == innermost->type->member_count) {
            walk->open_count--;
        } else {
            const weivel_standard_described_member *member = &innermost->type->members[innermost->member++];
            take_reference(walk, member->kind, member->element, member->type);
        }
    }
}

static void reach_reference(reaching *walk, uint32_t kind, uint32_t element, const char *type) {
    take_reference(walk, kind, element, type);
    walk_open_structs(walk);
}

static void reach_operations(reaching *walk) {
    size_t at;
    size_t parameter;
    for (at = 0; at < walk->description->operation_count; at++) {
        const weivel_standard_described_operation *operation = &walk->description->operations[at];
        for (parameter = 0; parameter < operation->parameter_count; parameter++) {
            const weivel_standard_described_parameter *held = &operation->parameters[parameter];
            reach_reference(walk, held->kind, held->element, held->type);
        }
    }
}

static const char *name_at(const nesting *state, size_t at) {
    return state->definitions[at].description->definition;
}

static int refuse(nesting *state, size_t at, const char *what, const char *word, const char *fix) {
    return contract_text_refuse(state->text, WEIVEL_STANDARD_REFUSAL_INVALID_VALUE, state->definitions[at].line, what,
                                word, fix);
}

/** The walk enters the definitions in the order they stand in. */
static int stands_in_its_place(nesting *state, size_t at) {
    if (at == state->entered) {
        state->entered++;
        return 1;
    }
    return refuse(state, state->entered, "holds a definition where `%s` belongs, which is reached first",
                  name_at(state, at), "write `%s` before it, and leave out a definition nothing reaches");
}

static int visit_definition(nesting *state, size_t at, unsigned depth);

/** Visits the definitions `at` reaches, and notes how high and how long it is with them. */
static int visit_reached(nesting *state, size_t at, unsigned depth, const reaching *walk) {
    visit *own = &state->visits[at];
    size_t index;
    own->lines = state->definitions[at].lines;
    for (index = 0; index < walk->reached_count; index++) {
        const visit *nested = &state->visits[walk->reached[index]];
        if (!visit_definition(state, walk->reached[index], depth + 1)) {
            return 0;
        }
        own->height = nested->height + 1 > own->height ? nested->height + 1 : own->height;
        own->lines += nested->lines;
        if (own->lines > WEIVEL_STANDARD_CONTRACT_LINE_LIMIT) {
            break;
        }
    }
    if (own->lines > WEIVEL_STANDARD_CONTRACT_LINE_LIMIT) {
        return refuse(state, at, "holds the definition `%s`, which comes to too many lines with those it nests",
                      name_at(state, at), "nest fewer definitions in `%s`, or split its contract");
    }
    return own->height <= WEIVEL_STANDARD_DESCRIPTION_DEPTH_LIMIT ||
           refuse(state, at, "holds the definition `%s`, below which others nest too deep", name_at(state, at),
                  "nest the definitions below `%s` less deep");
}

static int set_definitions(nesting *state, size_t at, const reaching *walk) {
    const weivel_standard_description **nested;
    size_t index;
    if (walk->reached_count == 0) {
        return 1;
    }
    nested = state->take(state->context, walk->reached_count, sizeof *nested);
    if (nested == NULL) {
        return contract_text_out_of_memory(state->text);
    }
    for (index = 0; index < walk->reached_count; index++) {
        nested[index] = state->definitions[walk->reached[index]].description;
    }
    state->definitions[at].description->definitions = nested;
    state->definitions[at].description->definition_count = walk->reached_count;
    return 1;
}

static int visit_what_it_reaches(nesting *state, size_t at, unsigned depth) {
    reaching walk = {state, state->definitions[at].description, NULL, 0, NULL, NULL, 0};
    int visited = 0;
    walk.reached = weivel_standard_memory_allocate(state->count * sizeof *walk.reached);
    walk.walked = weivel_standard_memory_allocate_zeroed(walk.description->type_count + 1, 1);
    walk.open = weivel_standard_memory_allocate((walk.description->type_count + 1) * sizeof *walk.open);
    if (walk.reached == NULL || walk.walked == NULL || walk.open == NULL) {
        contract_text_out_of_memory(state->text);
    } else {
        open_struct(&walk, walk.description->definition);
        walk_open_structs(&walk);
        reach_operations(&walk);
        visited = visit_reached(state, at, depth, &walk) && set_definitions(state, at, &walk);
    }
    weivel_standard_memory_release(walk.reached);
    weivel_standard_memory_release(walk.walked);
    weivel_standard_memory_release(walk.open);
    return visited;
}

static int visit_definition(nesting *state, size_t at, unsigned depth) {
    visit *own = &state->visits[at];
    if (own->left) {
        return 1;
    }
    if (own->entered) {
        return refuse(state, at, "holds the definition `%s`, which nests itself", name_at(state, at),
                      "break the circle through which `%s` reaches itself");
    }
    if (depth > WEIVEL_STANDARD_DESCRIPTION_DEPTH_LIMIT) {
        return refuse(state, at, "holds the definition `%s`, which nests too deep", name_at(state, at),
                      "nest `%s` less deep");
    }
    own->entered = 1;
    if (!stands_in_its_place(state, at) || !visit_what_it_reaches(state, at, depth)) {
        return 0;
    }
    own->left = 1;
    return 1;
}

int contract_nest(contract_text *text, const contract_definition *definitions, size_t count, contract_take take,
                  void *context) {
    nesting state = {text, definitions, count, NULL, 0, take, context};
    int nested;
    state.visits = weivel_standard_memory_allocate_zeroed(count, sizeof *state.visits);
    if (state.visits == NULL) {
        return contract_text_out_of_memory(text);
    }
    nested = visit_definition(&state, 0, 0) &&
             (state.entered == count ||
              refuse(&state, state.entered, "holds the definition `%s`, which nothing of its contract reaches",
                     name_at(&state, state.entered), "leave `%s` out, or give it a contract of its own"));
    weivel_standard_memory_release(state.visits);
    return nested;
}
