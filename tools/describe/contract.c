#include "contract.h"

#include <string.h>

#include "allocation.h"
#include "compared.h"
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

static const description_t *nested_contract(const weivel_standard_contracts *text, const description_t *description,
                                            const char *definition) {
    const description_t *found = NULL;
    size_t at;
    for (at = 0; found == NULL && at < description->definition_count; at++) {
        const description_t *nested = description->definitions[at];
        int is_wanted = strcmp(nested->definition, definition) == 0 &&
                        weivel_standard_contract_origin(text, nested) != NULL;
        found = is_wanted ? nested : nested_contract(text, nested, definition);
    }
    return found;
}

/** The copy of a contract that no text describes as its own and one nests, whose `of` line says what it is. */
static const description_t *copied_elsewhere(const describe_contract_request *request, const char *definition) {
    const description_t *found = NULL;
    size_t text;
    size_t at;
    for (text = 0; found == NULL && text < request->elsewhere_count; text++) {
        size_t count = 0;
        const weivel_standard_contract *all = weivel_standard_contracts_all(request->elsewhere[text], &count);
        for (at = 0; found == NULL && at < count; at++) {
            found = nested_contract(request->elsewhere[text], all[at].description, definition);
        }
    }
    return found;
}

static const description_t *contract_elsewhere(const describe_contract_request *request, const char *definition) {
    size_t text;
    size_t at;
    for (text = 0; text < request->elsewhere_count; text++) {
        size_t count = 0;
        const weivel_standard_contract *all = weivel_standard_contracts_all(request->elsewhere[text], &count);
        for (at = 0; at < count; at++) {
            if (strcmp(all[at].description->definition, definition) == 0) {
                return all[at].description;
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

static compared_side side_of(const describe_contract_request *request, const description_t *description) {
    const compared_side side = {description, origin_of, (void *)request};
    return side;
}

/** The texts given may repeat a contract, and may not say two things of it. */
static describe_outcome check_texts_agree(making *state, const description_t *first) {
    const compared_side chosen = side_of(state->request, first);
    const char *id = origin_of((void *)state->request, first);
    size_t text;
    size_t at;
    for (text = 0; text < state->request->elsewhere_count; text++) {
        size_t count = 0;
        const weivel_standard_contract *all = weivel_standard_contracts_all(state->request->elsewhere[text], &count);
        for (at = 0; at < count; at++) {
            const compared_side other = side_of(state->request, all[at].description);
            const char *differs;
            if (strcmp(all[at].description->definition, first->definition) != 0) {
                continue;
            }
            differs = compared_difference(&chosen, &other);
            differs = strcmp(all[at].id, id) != 0            ? "the id"
                      : all[at].revision != first->revision ? "the revision"
                                                             : differs;
            if (differs != NULL) {
                return describe_refuse(state->refusal, NULL, 0,
                                       "the texts given hold `%s` twice and differ in %s; give the one this header was "
                                       "written with",
                                       first->definition, differs);
            }
        }
    }
    return DESCRIBE_DONE;
}

/** The library is compiled with the header, so a text saying otherwise promises a table the library does not fill. */
static describe_outcome check_against_header(making *state, const describe_type *type,
                                             const description_t *elsewhere, const description_t *declared) {
    const compared_side header = side_of(state->request, declared);
    const compared_side text = side_of(state->request, elsewhere);
    const char *id = origin_of((void *)state->request, elsewhere);
    const char *differs;
    if (declared->revision != elsewhere->revision) {
        return describe_refuse(state->refusal, type->where.file, type->where.line,
                               "`%s` is declared here at revision %u, and the text given holds `%s` at %u; give the text "
                               "and the header of one revision",
                               type->name, (unsigned)declared->revision, id, (unsigned)elsewhere->revision);
    }
    differs = compared_difference(&header, &text);
    return differs == NULL ? DESCRIBE_DONE
                           : describe_refuse(state->refusal, type->where.file, type->where.line,
                                             "`%s` is declared here otherwise than the text given says of `%s` %u: `%s` "
                                             "differs; give the text and the header of one version",
                                             type->name, id, (unsigned)elsewhere->revision, differs);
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
                               "`%s` is a contract of its own, which `%s` reaches, and no text given says which; describe "
                               "it first and give its text",
                               name, state->request->definition);
    }
    return DESCRIBE_DONE;
}

/** Makes the description of a definition the headers declare, met for the first time. */
static describe_outcome make_declared(making *state, const char *name, const description_t **made) {
    describe_outcome outcome;
    made_definition *slot;
    size_t at = state->definition_count;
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

/** Copies a contract from the texts, once they agree on it and, when the headers declare it, with the headers. */
static describe_outcome copy_definition(making *state, const description_t *elsewhere, const description_t **made) {
    const describe_type *type = describe_model_type(state->model, elsewhere->definition);
    const description_t *declared = NULL;
    describe_outcome outcome = check_texts_agree(state, elsewhere);
    *made = elsewhere;
    if (outcome != DESCRIBE_DONE || type == NULL || !type->definition || find_made(state, type->name) != NULL) {
        return outcome;
    }
    outcome = make_declared(state, type->name, &declared);
    return outcome == DESCRIBE_DONE ? check_against_header(state, type, elsewhere, declared) : outcome;
}

static describe_outcome make_definition(making *state, const char *name, int is_nested, const description_t **made) {
    const description_t *elsewhere = is_nested ? contract_elsewhere(state->request, name) : NULL;
    const made_definition *slot = find_made(state, name);
    describe_outcome outcome;
    if (is_nested && elsewhere == NULL) {
        elsewhere = copied_elsewhere(state->request, name);
    }
    if (elsewhere != NULL) {
        return copy_definition(state, elsewhere, made);
    }
    outcome = is_nested ? check_nested(state, name) : DESCRIBE_DONE;
    if (outcome != DESCRIBE_DONE) {
        return outcome;
    }
    if (slot != NULL) {
        *made = slot->description;
        return DESCRIBE_DONE;
    }
    return make_declared(state, name, made);
}

/* Definitions met twice. */

/** Every description nested in one, each once, in the order they are met. */
typedef struct met_definitions {
    const description_t **items;
    size_t count;
} met_definitions;

static describe_outcome meet(met_definitions *met, const description_t *description) {
    size_t nested;
    for (nested = 0; nested < description->definition_count; nested++) {
        const description_t *item = description->definitions[nested];
        const description_t **slot;
        size_t at = 0;
        while (at < met->count && met->items[at] != item) {
            at++;
        }
        if (at < met->count) {
            continue;
        }
        DESCRIBE_APPEND(met->items, met->count, slot);
        if (slot == NULL) {
            return DESCRIBE_OUT_OF_MEMORY;
        }
        *slot = item;
        if (meet(met, item) != DESCRIBE_DONE) {
            return DESCRIBE_OUT_OF_MEMORY;
        }
    }
    return DESCRIBE_DONE;
}

/** A text holds a definition once, so two that differ would leave one nested where the other belongs. */
static describe_outcome check_meeting(making *state, const description_t *first, const description_t *second) {
    const compared_side one = side_of(state->request, first);
    const compared_side other = side_of(state->request, second);
    const char *first_id = origin_of((void *)state->request, first);
    const char *second_id = origin_of((void *)state->request, second);
    const char *differs = compared_difference(&one, &other);
    int is_one_contract = first_id == NULL || second_id == NULL ? first_id == second_id
                                                               : strcmp(first_id, second_id) == 0;
    if (!is_one_contract || first->revision != second->revision) {
        return describe_refuse(state->refusal, NULL, 0,
                               "`%s` is nested twice, at `%s` %u and `%s` %u, and one text holds it once; give texts "
                               "written with the same revision of it",
                               first->definition, first_id == NULL ? "no contract" : first_id,
                               (unsigned)first->revision, second_id == NULL ? "no contract" : second_id,
                               (unsigned)second->revision);
    }
    return differs == NULL ? DESCRIBE_DONE
                           : describe_refuse(state->refusal, NULL, 0,
                                             "`%s` is nested twice and differs in `%s`, and one text holds it once; "
                                             "give texts written with the same version of it",
                                             first->definition, differs);
}

static describe_outcome check_meetings(making *state, const description_t *description) {
    met_definitions met = {NULL, 0};
    describe_outcome outcome = meet(&met, description);
    size_t at;
    size_t before;
    for (at = 0; outcome == DESCRIBE_DONE && at < met.count; at++) {
        for (before = 0; outcome == DESCRIBE_DONE && before < at; before++) {
            if (strcmp(met.items[before]->definition, met.items[at]->definition) == 0) {
                outcome = check_meeting(state, met.items[before], met.items[at]);
            }
        }
    }
    weivel_standard_memory_release((void *)met.items);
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

static const char *origin_in(void *context, const description_t *nested) {
    return weivel_standard_contract_origin(context, nested);
}

/** What a text is to say: its contracts, and who names the ones nested in each. */
typedef struct meant_contract {
    const weivel_standard_contract *contract;
    written_origin origin;
    void *context;
} meant_contract;

/** The name of what the reader made otherwise of a contract than was meant, or NULL. */
static const char *misread(const weivel_standard_contracts *read, const meant_contract *meant) {
    const weivel_standard_contract *found = weivel_standard_contract_named(read, meant->contract->id);
    const compared_side written = {meant->contract->description, meant->origin, meant->context};
    compared_side answered = {NULL, origin_in, (void *)read};
    if (found == NULL || found->revision != meant->contract->revision || found->table != meant->contract->table) {
        return meant->contract->id;
    }
    answered.description = found->description;
    return compared_difference(&written, &answered);
}

/**
 * Whoever reads the text applies every rule of it, so what the reader refuses is never written, nor what it reads
 * otherwise than it was meant.
 */
static describe_outcome check_written(const written_text *text, const meant_contract *meant, size_t count,
                                      describe_refusal *refusal) {
    weivel_standard_contracts *read = NULL;
    weivel_standard_refusal why = WEIVEL_INIT(weivel_standard_refusal);
    weivel_status status = weivel_standard_read_contracts(text->bytes, text->length, &read, &why);
    describe_outcome outcome = status == WEIVEL_STATUS_OK ? DESCRIBE_DONE : DESCRIBE_OUT_OF_MEMORY;
    size_t at;
    if (status == WEIVEL_STATUS_REFUSED) {
        outcome = describe_refuse(refusal, NULL, 0, "the text made of it is refused: %s; %s", why.detail, why.fix);
    }
    for (at = 0; outcome == DESCRIBE_DONE && at < count; at++) {
        const char *differs = misread(read, &meant[at]);
        if (differs != NULL) {
            outcome = describe_refuse(refusal, NULL, 0,
                                      "the text made of `%s` reads back otherwise than it was meant, at `%s`, which is a "
                                      "fault of weivel-describe; report it with the header",
                                      meant[at].contract->id, differs);
        }
    }
    weivel_standard_contracts_release(read);
    weivel_standard_refusal_release(&why);
    return outcome;
}

static describe_outcome write_contracts(const meant_contract *meant, size_t count, written_text *text,
                                        describe_refusal *refusal) {
    describe_outcome outcome;
    size_t at;
    written_begin(text);
    for (at = 0; at < count; at++) {
        written_contract(text, meant[at].contract, meant[at].origin, meant[at].context);
    }
    written_end(text);
    outcome = text->failed ? DESCRIBE_OUT_OF_MEMORY : check_written(text, meant, count, refusal);
    if (outcome != DESCRIBE_DONE) {
        written_release(text);
    }
    return outcome;
}

static describe_outcome write_contract(const describe_contract_request *request, const description_t *description,
                                       written_text *text, describe_refusal *refusal) {
    const weivel_standard_contract contract = {request->id, description->revision, request->table,
                                               request->answered_by, description};
    const meant_contract meant = {&contract, origin_of, (void *)request};
    return write_contracts(&meant, 1, text, refusal);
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
        outcome = check_meetings(&state, made);
    }
    if (outcome == DESCRIBE_DONE) {
        outcome = write_contract(request, made, text, refusal);
    }
    release_making(&state);
    return outcome;
}

describe_outcome describe_join(const weivel_standard_contracts *const *parts, size_t count, written_text *text,
                               describe_refusal *refusal) {
    meant_contract *meant = NULL;
    size_t meant_count = 0;
    describe_outcome outcome = DESCRIBE_DONE;
    size_t part;
    size_t at;
    memset(refusal, 0, sizeof *refusal);
    for (part = 0; outcome == DESCRIBE_DONE && part < count; part++) {
        size_t held = 0;
        const weivel_standard_contract *all = weivel_standard_contracts_all(parts[part], &held);
        for (at = 0; outcome == DESCRIBE_DONE && at < held; at++) {
            meant_contract *slot;
            DESCRIBE_APPEND(meant, meant_count, slot);
            if (slot == NULL) {
                outcome = DESCRIBE_OUT_OF_MEMORY;
            } else {
                slot->contract = &all[at];
                slot->origin = origin_in;
                slot->context = (void *)parts[part];
            }
        }
    }
    if (outcome == DESCRIBE_DONE) {
        outcome = write_contracts(meant, meant_count, text, refusal);
    }
    weivel_standard_memory_release(meant);
    return outcome;
}
