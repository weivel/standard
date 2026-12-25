#include "contract.h"

#include <string.h>

#include "allocation.h"
#include "contract_layout.h"
#include "contract_origins.h"
#include "reading.h"
#include "tokens.h"

typedef weivel_standard_description description_t;

/** A block the description being made is built of, freed with it. */
typedef union made_block {
    union made_block *next;
    double number;
    uint64_t whole;
} made_block;

/** A nested definition of the model already described, or being described while `description` is unfinished. */
typedef struct made_definition {
    const char *name;
    description_t *description;
    int is_finished;
} made_definition;

typedef struct making {
    const describe_model *model;
    const describe_contract_request *request;
    describe_refusal *refusal;
    made_block *blocks;
    made_definition *definitions;
    size_t definition_count;
} making;

static void *take(making *state, size_t count, size_t size) {
    made_block *block = weivel_standard_memory_allocate_zeroed(1, sizeof *block + count * size);
    if (block == NULL) {
        return NULL;
    }
    block->next = state->blocks;
    state->blocks = block;
    return block + 1;
}

/** Room for `count` items, NULL for none; 0 when memory ran out. */
static int take_items(making *state, size_t count, size_t size, void **items) {
    *items = count == 0 ? NULL : take(state, count, size);
    return count == 0 || *items != NULL;
}

/* The parts, each as the model holds it. */

static int make_operation(making *state, const describe_operation *read, weivel_standard_described_operation *made) {
    void *items = NULL;
    size_t at;
    if (!take_items(state, read->parameter_count, sizeof(weivel_standard_described_parameter), &items)) {
        return 0;
    }
    made->name = read->name;
    made->returns = read->returns;
    made->parameters = items;
    made->parameter_count = read->parameter_count;
    for (at = 0; at < read->parameter_count; at++) {
        const describe_item *item = &read->parameters[at];
        const weivel_standard_described_parameter parameter = {item->name, item->kind,  item->role,   item->element,
                                                               item->type, item->count, item->release};
        ((weivel_standard_described_parameter *)items)[at] = parameter;
    }
    return 1;
}

static int make_cancel(making *state, const describe_operation *read, weivel_standard_described_cancel *made) {
    void *items = NULL;
    size_t at;
    if (!take_items(state, read->copy_count, sizeof(weivel_standard_described_copy), &items)) {
        return 0;
    }
    made->operation = read->name;
    made->cancelled = read->cancelled;
    made->copies = items;
    made->copy_count = read->copy_count;
    for (at = 0; at < read->copy_count; at++) {
        const weivel_standard_described_copy copy = {read->copies[at].to, read->copies[at].from};
        ((weivel_standard_described_copy *)items)[at] = copy;
    }
    return 1;
}

static int make_operations(making *state, const describe_type *read, description_t *made) {
    void *operations = NULL;
    void *blocking = NULL;
    void *borrowing = NULL;
    void *cancels = NULL;
    size_t count = read->operation_count;
    size_t at;
    if (!take_items(state, count, sizeof(weivel_standard_described_operation), &operations) ||
        !take_items(state, count, sizeof(const char *), &blocking) ||
        !take_items(state, count, sizeof(const char *), &borrowing) ||
        !take_items(state, count, sizeof(weivel_standard_described_cancel), &cancels)) {
        return 0;
    }
    made->operations = operations;
    made->operation_count = count;
    made->blocking = blocking;
    made->borrowing = borrowing;
    made->cancels = cancels;
    for (at = 0; at < count; at++) {
        const describe_operation *operation = &read->operations[at];
        if (!make_operation(state, operation, (weivel_standard_described_operation *)operations + at)) {
            return 0;
        }
        if (operation->blocking) {
            ((const char **)blocking)[made->blocking_count++] = operation->name;
        }
        if (operation->borrowing) {
            ((const char **)borrowing)[made->borrowing_count++] = operation->name;
        }
        if (operation->cancelled != NULL &&
            !make_cancel(state, operation, (weivel_standard_described_cancel *)cancels + made->cancel_count++)) {
            return 0;
        }
    }
    return 1;
}

/** How many members the struct's first shape holds, all of a definition's whose first shape ends at an operation. */
static size_t members_in_first_shape(const describe_type *read) {
    size_t at;
    if (!read->sized) {
        return 0;
    }
    for (at = 0; at < read->member_count; at++) {
        if (strcmp(read->members[at].name, read->first_shape) == 0) {
            return at + 1;
        }
    }
    return read->member_count;
}

static size_t operations_in_first_shape(const describe_type *read) {
    size_t at;
    for (at = 0; at < read->operation_count; at++) {
        if (strcmp(read->operations[at].name, read->first_shape) == 0) {
            return at + 1;
        }
    }
    return 0;
}

static int make_type(making *state, const describe_type *read, weivel_standard_described_type *made) {
    void *items = NULL;
    size_t at;
    if (!take_items(state, read->member_count, sizeof(weivel_standard_described_member), &items)) {
        return 0;
    }
    made->name = read->name;
    made->first_shape = members_in_first_shape(read);
    made->members = items;
    made->member_count = read->member_count;
    for (at = 0; at < read->member_count; at++) {
        const describe_item *item = &read->members[at];
        const weivel_standard_described_member member = {item->name, 0,           0,          item->kind, item->element,
                                                         item->type, item->count, item->release};
        ((weivel_standard_described_member *)items)[at] = member;
    }
    return 1;
}

static int make_enum(making *state, const describe_enum *read, weivel_standard_described_enum *made) {
    void *items = NULL;
    size_t at;
    if (!take_items(state, read->entry_count, sizeof(weivel_standard_described_enum_entry), &items)) {
        return 0;
    }
    made->name = read->name;
    made->entries = items;
    made->entry_count = read->entry_count;
    for (at = 0; at < read->entry_count; at++) {
        const weivel_standard_described_enum_entry entry = {read->entries[at].name, read->entries[at].number};
        ((weivel_standard_described_enum_entry *)items)[at] = entry;
    }
    return 1;
}

static int make_types(making *state, const describe_reach *reach, description_t *made) {
    void *types = NULL;
    void *enums = NULL;
    size_t at;
    if (!take_items(state, reach->type_count, sizeof(weivel_standard_described_type), &types) ||
        !take_items(state, reach->enum_count, sizeof(weivel_standard_described_enum), &enums)) {
        return 0;
    }
    made->types = types;
    made->type_count = reach->type_count;
    made->enums = enums;
    made->enum_count = reach->enum_count;
    for (at = 0; at < reach->type_count; at++) {
        if (!make_type(state, reach->types[at], (weivel_standard_described_type *)types + at)) {
            return 0;
        }
    }
    for (at = 0; at < reach->enum_count; at++) {
        if (!make_enum(state, reach->enums[at], (weivel_standard_described_enum *)enums + at)) {
            return 0;
        }
    }
    return 1;
}

/* Definitions. */

static const weivel_standard_contract *contract_elsewhere(const describe_contract_request *request,
                                                          const char *definition) {
    size_t text;
    size_t at;
    for (text = 0; text < request->elsewhere_count; text++) {
        size_t count = 0;
        const weivel_standard_contract *all = weivel_standard_contracts_all(request->elsewhere[text], &count);
        for (at = 0; at < count; at++) {
            if (strcmp(all[at].description->definition, definition) == 0) {
                return &all[at];
            }
        }
    }
    return NULL;
}

int describe_is_elsewhere(const describe_contract_request *request, const char *definition) {
    return strcmp(definition, request->definition) != 0 && contract_elsewhere(request, definition) != NULL;
}

/** The id a nested description has, whether it stands in another text as a contract or as one nested there. */
static const char *origin_of(void *context, const description_t *nested) {
    const describe_contract_request *request = context;
    size_t text;
    size_t at;
    for (text = 0; text < request->elsewhere_count; text++) {
        const char *id = weivel_standard_contract_origin(request->elsewhere[text], nested);
        size_t count = 0;
        const weivel_standard_contract *all = weivel_standard_contracts_all(request->elsewhere[text], &count);
        for (at = 0; id == NULL && at < count; at++) {
            id = all[at].description == nested ? all[at].id : NULL;
        }
        if (id != NULL) {
            return id;
        }
    }
    return NULL;
}

static describe_outcome make_definition(making *state, const char *name, int is_nested, const description_t **made);

static describe_outcome make_nested(making *state, const describe_reach *reach, description_t *made) {
    void *items = NULL;
    size_t at;
    if (!take_items(state, reach->definition_count, sizeof(const description_t *), &items)) {
        return DESCRIBE_OUT_OF_MEMORY;
    }
    made->definitions = items;
    made->definition_count = reach->definition_count;
    for (at = 0; at < reach->definition_count; at++) {
        describe_outcome outcome =
            make_definition(state, reach->definitions[at], 1, (const description_t **)items + at);
        if (outcome != DESCRIBE_DONE) {
            return outcome;
        }
    }
    return DESCRIBE_DONE;
}

static describe_outcome lay_out(making *state, const describe_type *read, description_t *made) {
    const contract_definition definition = {made, 0, 0, operations_in_first_shape(read), NULL};
    const char *why = NULL;
    switch (contract_lay_out(&definition, &why)) {
    case WEIVEL_STATUS_OK:
        return DESCRIBE_DONE;
    case WEIVEL_STATUS_REFUSED:
        return describe_refuse(state->refusal, read->where.file, read->where.line, "`%s` cannot be laid out: %s",
                               read->name, why);
    default:
        return DESCRIBE_OUT_OF_MEMORY;
    }
}

static describe_outcome make_description(making *state, const char *name, description_t *made) {
    describe_reach reach;
    describe_outcome outcome = describe_reach_of(state->model, name, &reach, state->refusal);
    if (outcome != DESCRIBE_DONE) {
        return outcome;
    }
    made->size = (uint32_t)sizeof *made;
    made->definition = reach.definition->name;
    made->revision = reach.definition->revision;
    if (!make_operations(state, reach.definition, made) || !make_types(state, &reach, made)) {
        outcome = DESCRIBE_OUT_OF_MEMORY;
    } else {
        outcome = make_nested(state, &reach, made);
    }
    if (outcome == DESCRIBE_DONE) {
        outcome = lay_out(state, reach.definition, made);
    }
    describe_reach_release(&reach);
    return outcome;
}

static made_definition *find_made(making *state, const char *name) {
    size_t at;
    for (at = 0; at < state->definition_count; at++) {
        if (strcmp(state->definitions[at].name, name) == 0) {
            return &state->definitions[at];
        }
    }
    return NULL;
}

/** A contract nested in another is only named by its id, which its header does not say and the text describing it does. */
static describe_outcome check_nested(making *state, const char *name) {
    const describe_type *type = describe_model_type(state->model, name);
    const made_definition *made = find_made(state, name);
    if (made != NULL && !made->is_finished) {
        return describe_refuse(state->refusal, type->where.file, type->where.line,
                               "the definition `%s` reaches itself through a definition it holds or answers, which no "
                               "description can describe",
                               name);
    }
    if (type != NULL && type->revision != 0) {
        return describe_refuse(state->refusal, type->where.file, type->where.line,
                               "`%s` is a contract of its own, nested in `%s`, and no text given says which; describe "
                               "it first and give its text",
                               name, state->request->definition);
    }
    return DESCRIBE_DONE;
}

static describe_outcome make_definition(making *state, const char *name, int is_nested, const description_t **made) {
    const weivel_standard_contract *elsewhere = is_nested ? contract_elsewhere(state->request, name) : NULL;
    describe_outcome outcome = is_nested && elsewhere == NULL ? check_nested(state, name) : DESCRIBE_DONE;
    made_definition *slot = find_made(state, name);
    size_t at;
    if (outcome != DESCRIBE_DONE) {
        return outcome;
    }
    if (elsewhere != NULL || slot != NULL) {
        *made = elsewhere != NULL ? elsewhere->description : slot->description;
        return DESCRIBE_DONE;
    }
    at = state->definition_count;
    DESCRIBE_APPEND(state->definitions, state->definition_count, slot);
    if (slot == NULL || (slot->description = take(state, 1, sizeof *slot->description)) == NULL) {
        return DESCRIBE_OUT_OF_MEMORY;
    }
    slot->name = name;
    *made = slot->description;
    outcome = make_description(state, name, slot->description);
    state->definitions[at].is_finished = 1;
    return outcome;
}

static void release_making(making *state) {
    while (state->blocks != NULL) {
        made_block *next = state->blocks->next;
        weivel_standard_memory_release(state->blocks);
        state->blocks = next;
    }
    weivel_standard_memory_release(state->definitions);
}

/* The text. */

/** Whoever reads the text applies every rule of it, so what the reader refuses is never written. */
static describe_outcome check_written(const written_text *text, describe_refusal *refusal) {
    weivel_standard_contracts *read = NULL;
    weivel_standard_refusal why = WEIVEL_INIT(weivel_standard_refusal);
    weivel_status status =
        text->failed ? WEIVEL_STATUS_OUT_OF_MEMORY
                     : weivel_standard_read_contracts(text->bytes, text->length, &read, &why);
    describe_outcome outcome = status == WEIVEL_STATUS_OK ? DESCRIBE_DONE : DESCRIBE_OUT_OF_MEMORY;
    weivel_standard_contracts_release(read);
    if (status == WEIVEL_STATUS_REFUSED) {
        outcome = describe_refuse(refusal, NULL, 0, "the text made of it is refused: %s; %s", why.detail, why.fix);
    }
    weivel_standard_refusal_release(&why);
    return outcome;
}

static describe_outcome finish(written_text *text, describe_refusal *refusal) {
    describe_outcome outcome;
    written_end(text);
    outcome = check_written(text, refusal);
    if (outcome != DESCRIBE_DONE) {
        written_release(text);
    }
    return outcome;
}

static describe_outcome write_contract(const describe_contract_request *request, const description_t *description,
                                       written_text *text, describe_refusal *refusal) {
    const weivel_standard_contract contract = {request->id, description->revision, request->table,
                                               request->answered_by, description};
    written_begin(text);
    written_contract(text, &contract, origin_of, (void *)request);
    return finish(text, refusal);
}

static describe_outcome check_revision(const describe_model *model, const char *definition,
                                       describe_refusal *refusal) {
    const describe_type *type = describe_model_type(model, definition);
    return type == NULL || !type->definition || type->revision != 0
               ? DESCRIBE_DONE
               : describe_refuse(refusal, type->where.file, type->where.line,
                                 "`%s` states no `@revision`, and a contract's text says which one it is; begin with "
                                 "`@revision 1` in its doc",
                                 definition);
}

describe_outcome describe_contract(const describe_model *model, const describe_contract_request *request,
                                   written_text *text, describe_refusal *refusal) {
    making state;
    const description_t *made = NULL;
    describe_outcome outcome;
    memset(refusal, 0, sizeof *refusal);
    memset(&state, 0, sizeof state);
    state.model = model;
    state.request = request;
    state.refusal = refusal;
    outcome = check_revision(model, request->definition, refusal);
    if (outcome == DESCRIBE_DONE) {
        outcome = make_definition(&state, request->definition, 0, &made);
    }
    if (outcome == DESCRIBE_DONE) {
        outcome = write_contract(request, made, text, refusal);
    }
    release_making(&state);
    return outcome;
}

static const char *origin_in(void *context, const description_t *nested) {
    return weivel_standard_contract_origin(context, nested);
}

describe_outcome describe_join(const weivel_standard_contracts *const *parts, size_t count, written_text *text,
                               describe_refusal *refusal) {
    size_t part;
    size_t at;
    memset(refusal, 0, sizeof *refusal);
    written_begin(text);
    for (part = 0; part < count; part++) {
        size_t held = 0;
        const weivel_standard_contract *all = weivel_standard_contracts_all(parts[part], &held);
        for (at = 0; at < held; at++) {
            written_contract(text, &all[at], origin_in, (void *)parts[part]);
        }
    }
    return finish(text, refusal);
}
