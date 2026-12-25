#include "weivel/contracts.h"

#include "allocation.h"
#include "contract_origins.h"
#include "contract_reading.h"
#include "described_paths.h"
#include "lock.h"
#include "natural_layout.h"
#include "report.h"

#include <string.h>

/** A block a set handed out, freed with it: the link, then what was taken, aligned for all a description holds. */
typedef union taken_block {
    union taken_block *next;
    double number;
    uint64_t whole;
} taken_block;

/** A nested description copied from the contract `id`. */
typedef struct nested_origin {
    struct nested_origin *next;
    const weivel_standard_description *nested;
    const char *id;
} nested_origin;

struct weivel_standard_contracts {
    weivel_standard_lock *lock;
    size_t holds;
    /** The text's copy, which every name points into. */
    char *bytes;
    taken_block *taken;
    nested_origin *origins;
    weivel_standard_contract *contracts;
    size_t contract_count;
};

/** The structs of one definition being laid out, a mark for each. */
typedef struct laying_out {
    contract_reading *state;
    const contract_definition *definition;
    natural_layout layout;
    unsigned char *marks;
    /** How many structs deep each holds others by value, itself the first, once it is laid out. */
    size_t *heights;
    /** How many structs are being laid out, each held by the one before. */
    size_t open;
} laying_out;

enum { NOT_LAID_OUT = 0, LAYING_OUT = 1, LAID_OUT = 2 };

static void *take(void *context, size_t count, size_t size) {
    weivel_standard_contracts *set = context;
    taken_block *block = weivel_standard_memory_allocate_zeroed(1, sizeof *block + count * size);
    if (block == NULL) {
        return NULL;
    }
    block->next = set->taken;
    set->taken = block;
    return block + 1;
}

static int note_origin(contract_reading *state, weivel_standard_contracts *set, const contract_definition *nested) {
    void *taken = NULL;
    nested_origin *origin;
    if (nested->origin == NULL) {
        return 1;
    }
    if (!contract_take_items(state, 1, sizeof *origin, &taken)) {
        return 0;
    }
    origin = taken;
    origin->nested = nested->description;
    origin->id = nested->origin;
    origin->next = set->origins;
    set->origins = origin;
    return 1;
}

/* Layout. */

static int refuse_layout(laying_out *state, const char *why) {
    return contract_text_refuse(&state->state->text, WEIVEL_STANDARD_REFUSAL_INVALID_VALUE, state->definition->line,
                                "holds a definition that cannot be laid out: %s", why,
                                "correct the structs below the definition");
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
    return refuse_layout(state, "its structs hold each other by value deeper than a contract may");
}

static int lay_out_struct(void *context, size_t at) {
    laying_out *state = context;
    weivel_standard_described_type *type =
        (weivel_standard_described_type *)(void *)state->definition->description->types + at;
    if (state->marks[at] == LAID_OUT) {
        return 1;
    }
    if (state->marks[at] == LAYING_OUT) {
        return refuse_layout(state, "a struct holds itself by value");
    }
    if (state->open == WEIVEL_STANDARD_CONTRACT_HELD_LIMIT) {
        return refuse_depth(state);
    }
    state->marks[at] = LAYING_OUT;
    state->open++;
    if (!weivel_standard_lay_out_naturally(&state->layout, at)) {
        return state->layout.refused != NULL && state->state->text.status == WEIVEL_STATUS_OK &&
               refuse_layout(state, state->layout.refused);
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

static int lay_out_definition(contract_reading *state, const contract_definition *definition) {
    size_t count = definition->description->type_count + 1;
    laying_out laying = {state, definition, {definition->description, NULL, lay_out_struct, NULL, NULL}, NULL, NULL, 0};
    int laid_out;
    laying.layout.context = &laying;
    laying.layout.alignments = weivel_standard_memory_allocate_zeroed(count, sizeof *laying.layout.alignments);
    laying.marks = weivel_standard_memory_allocate_zeroed(count, 1);
    laying.heights = weivel_standard_memory_allocate_zeroed(count, sizeof *laying.heights);
    laid_out = laying.layout.alignments == NULL || laying.marks == NULL || laying.heights == NULL
                   ? contract_text_out_of_memory(&state->text)
                   : lay_out_structs(&laying);
    weivel_standard_memory_release(laying.layout.alignments);
    weivel_standard_memory_release(laying.marks);
    weivel_standard_memory_release(laying.heights);
    return laid_out;
}

/* One contract. */

/** The check knows no lines, so its refusal is told with the contract's id in front. */
static int refuse_description(contract_reading *state, const char *id, const weivel_standard_refusal *found) {
    weivel_standard_refusal_texts texts = {NULL, NULL, NULL};
    state->text.status = WEIVEL_STATUS_REFUSED;
    if (state->text.refusal == NULL) {
        return 0;
    }
    texts.path = weivel_standard_format_text("%s", found->path);
    texts.detail = weivel_standard_format_text("%s: %s", id, found->detail);
    texts.fix = weivel_standard_format_text("%s", found->fix);
    return weivel_standard_fill_refusal(state->text.refusal, found->code, texts)
               ? 0
               : contract_text_out_of_memory(&state->text);
}

static int check_description(contract_reading *state, const weivel_standard_contract *contract) {
    weivel_standard_refusal found = WEIVEL_INIT(weivel_standard_refusal);
    weivel_status status = weivel_standard_description_check(contract->description, &found);
    int passed = status == WEIVEL_STATUS_OK;
    if (status == WEIVEL_STATUS_OUT_OF_MEMORY) {
        contract_text_out_of_memory(&state->text);
    } else if (!passed) {
        refuse_description(state, contract->id, &found);
    }
    weivel_standard_refusal_release(&found);
    return passed;
}

static int answers_another(const weivel_standard_contracts *set, const char *function) {
    size_t at;
    for (at = 0; at < set->contract_count; at++) {
        if (set->contracts[at].answered_by != NULL && strcmp(set->contracts[at].answered_by, function) == 0) {
            return 1;
        }
    }
    return 0;
}

/** A function answers one table, so two contracts naming it would call one through the other's shape. */
static int read_answering(contract_reading *state, const weivel_standard_contracts *set, const contract_line *line,
                          weivel_standard_contract *contract) {
    contract->table = WEIVEL_STANDARD_CONTRACT_ANSWERED;
    return contract_read_name(state, line, 1, &contract->answered_by) &&
           (!answers_another(set, contract->answered_by) ||
            contract_refuse_twice(state, line, contract->answered_by));
}

/** The one line that says where the contract's table comes from. */
static int read_table(contract_reading *state, const weivel_standard_contracts *set, const contract_line *begins,
                      weivel_standard_contract *contract) {
    const contract_line *line = contract_take_line(state, CONTRACT_WORD_ANSWERED_BY);
    if (line != NULL) {
        return read_answering(state, set, line, contract);
    }
    if (contract_take_line(state, CONTRACT_WORD_PROVIDED_BY_PLUGINS) != NULL) {
        contract->table = WEIVEL_STANDARD_CONTRACT_PROVIDED_BY_PLUGINS;
        return 1;
    }
    if (contract_take_line(state, CONTRACT_WORD_MADE_AT_RUN_TIME) != NULL) {
        contract->table = WEIVEL_STANDARD_CONTRACT_MADE_AT_RUN_TIME;
        return 1;
    }
    return contract_refuse_line(state, begins, "begins a contract that does not say where its table is from",
                                NULL,
                                "write `answered-by <function>`, `provided-by-plugins` or `made-at-run-time` below it");
}

/** How many lines are left of the contract being read, and into `*definitions` how many begin a definition. */
static size_t count_lines(const contract_reading *state, size_t *definitions) {
    size_t at;
    *definitions = 0;
    for (at = state->at; at < state->text.line_count && state->text.lines[at].word != CONTRACT_WORD_CONTRACT; at++) {
        *definitions += state->text.lines[at].word == CONTRACT_WORD_DEFINITION;
    }
    return at - state->at;
}

static int is_defined_before(const contract_definition *definitions, size_t at) {
    size_t before;
    for (before = 0; before < at; before++) {
        if (strcmp(definitions[before].description->definition, definitions[at].description->definition) == 0) {
            return 1;
        }
    }
    return 0;
}

static int read_definitions(contract_reading *state, contract_definition *definitions, size_t count) {
    size_t at;
    for (at = 0; at < count; at++) {
        const contract_line *line = contract_next_line(state);
        if (!contract_read_definition(state, &definitions[at], at > 0)) {
            return 0;
        }
        if (is_defined_before(definitions, at)) {
            return contract_refuse_twice(state, line, definitions[at].description->definition);
        }
    }
    return 1;
}

static int make_descriptions(contract_reading *state, contract_definition *definitions, size_t count,
                             weivel_standard_contract *contract) {
    size_t at;
    if (!read_definitions(state, definitions, count) ||
        !contract_nest(&state->text, definitions, count, state->take, state->context)) {
        return 0;
    }
    for (at = 0; at < count; at++) {
        if (!lay_out_definition(state, &definitions[at]) || !note_origin(state, state->context, &definitions[at])) {
            return 0;
        }
    }
    definitions[0].description->revision = contract->revision;
    contract->description = definitions[0].description;
    return check_description(state, contract);
}

/** The lines are counted before any is compared with those before it, which costs the square of their number. */
static int read_description(contract_reading *state, weivel_standard_contract *contract) {
    size_t count = 0;
    size_t lines = count_lines(state, &count);
    contract_definition *definitions;
    int made;
    if (lines > WEIVEL_STANDARD_CONTRACT_LINE_LIMIT) {
        return contract_refuse_line(state, contract_next_line(state), "begins a contract of too many lines", NULL,
                                    "split the contract into several");
    }
    if (count == 0) {
        return contract_refuse_misplaced(state);
    }
    definitions = weivel_standard_memory_allocate_zeroed(count, sizeof *definitions);
    if (definitions == NULL) {
        return contract_text_out_of_memory(&state->text);
    }
    made = make_descriptions(state, definitions, count, contract);
    weivel_standard_memory_release(definitions);
    return made;
}

/* The whole. */

static const weivel_standard_contract *contract_named(const weivel_standard_contracts *set, const char *id) {
    size_t at;
    for (at = 0; at < set->contract_count; at++) {
        if (strcmp(set->contracts[at].id, id) == 0) {
            return &set->contracts[at];
        }
    }
    return NULL;
}

static int read_contract(contract_reading *state, weivel_standard_contracts *set) {
    weivel_standard_contract *contract = &set->contracts[set->contract_count];
    const contract_line *line = contract_take_line(state, CONTRACT_WORD_CONTRACT);
    if (line == NULL) {
        return contract_refuse_misplaced(state);
    }
    if (!contract_read_id(state, line, &contract->id) || !contract_read_revision(state, line, &contract->revision)) {
        return 0;
    }
    if (contract_named(set, contract->id) != NULL) {
        return contract_refuse_twice(state, line, contract->id);
    }
    if (!read_table(state, set, line, contract) || !read_description(state, contract)) {
        return 0;
    }
    set->contract_count++;
    return 1;
}

static size_t count_contracts(const contract_text *text) {
    size_t count = 0;
    size_t at;
    for (at = 0; at < text->line_count; at++) {
        count += text->lines[at].word == CONTRACT_WORD_CONTRACT;
    }
    return count;
}

static int read_every_contract(contract_reading *state, weivel_standard_contracts *set) {
    size_t count = count_contracts(&state->text);
    void *contracts = NULL;
    if (state->text.line_count == 0) {
        return contract_text_refuse(&state->text, WEIVEL_STANDARD_REFUSAL_INVALID_VALUE, 1,
                                    "begins a text that holds no contract", NULL, "write at least one contract");
    }
    if (count > WEIVEL_STANDARD_CONTRACT_LIMIT) {
        return contract_text_refuse(&state->text, WEIVEL_STANDARD_REFUSAL_INVALID_VALUE, 1,
                                    "begins a text of more contracts than one may hold", NULL,
                                    "split the library into several");
    }
    if (!contract_take_items(state, count, sizeof *set->contracts, &contracts)) {
        return 0;
    }
    set->contracts = contracts;
    while (contract_next_line(state) != NULL) {
        if (!read_contract(state, set)) {
            return 0;
        }
    }
    return 1;
}

static void free_set(weivel_standard_contracts *set) {
    taken_block *block = set->taken;
    while (block != NULL) {
        taken_block *next = block->next;
        weivel_standard_memory_release(block);
        block = next;
    }
    if (set->lock != NULL) {
        weivel_standard_lock_destroy(set->lock);
    }
    weivel_standard_memory_release(set->bytes);
    weivel_standard_memory_release(set);
}

static weivel_status fill_set(weivel_standard_contracts *set, const char *text, size_t length,
                              weivel_standard_refusal *refusal) {
    contract_reading state;
    memset(&state, 0, sizeof state);
    state.text.refusal = refusal;
    state.text.status = WEIVEL_STATUS_OK;
    state.take = take;
    state.context = set;
    if (contract_text_split(&state.text, text, length)) {
        read_every_contract(&state, set);
    }
    set->bytes = state.text.bytes;
    state.text.bytes = NULL;
    contract_text_release(&state.text);
    return state.text.status;
}

static weivel_status refuse_malformed_call(const char *text, weivel_standard_refusal *refusal) {
    if (text == NULL) {
        return weivel_standard_refuse_call(refusal, "weivel_standard_read_contracts was given no text",
                                           "pass the text the library's `describedBy` function answers");
    }
    return weivel_standard_refuse_call(refusal, "weivel_standard_read_contracts was given nowhere to answer the set",
                                       "pass the address of a weivel_standard_contracts pointer");
}

weivel_status weivel_standard_read_contracts(const char *text, size_t length, weivel_standard_contracts **contracts,
                                             weivel_standard_refusal *refusal) {
    weivel_standard_contracts *set;
    weivel_status status;
    if (contracts != NULL) {
        *contracts = NULL;
    }
    if (weivel_standard_refusal_is_unusable(refusal)) {
        return WEIVEL_STATUS_MALFORMED;
    }
    if (text == NULL || contracts == NULL) {
        return refuse_malformed_call(text, refusal);
    }
    set = weivel_standard_memory_allocate_zeroed(1, sizeof *set);
    if (set == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    set->holds = 1;
    set->lock = weivel_standard_lock_create();
    status = set->lock == NULL ? WEIVEL_STATUS_OUT_OF_MEMORY : fill_set(set, text, length, refusal);
    if (status != WEIVEL_STATUS_OK) {
        free_set(set);
        return status;
    }
    *contracts = set;
    return WEIVEL_STATUS_OK;
}

const weivel_standard_contract *weivel_standard_contract_named(const weivel_standard_contracts *contracts,
                                                               const char *id) {
    return contracts == NULL || id == NULL ? NULL : contract_named(contracts, id);
}

const weivel_standard_contract *weivel_standard_contracts_all(const weivel_standard_contracts *contracts,
                                                              size_t *count) {
    *count = contracts == NULL ? 0 : contracts->contract_count;
    return contracts == NULL ? NULL : contracts->contracts;
}

const char *weivel_standard_contract_origin(const weivel_standard_contracts *contracts,
                                            const weivel_standard_description *nested) {
    const nested_origin *origin = contracts->origins;
    while (origin != NULL && origin->nested != nested) {
        origin = origin->next;
    }
    return origin == NULL ? NULL : origin->id;
}

void weivel_standard_contracts_keep(weivel_standard_contracts *contracts) {
    if (contracts != NULL) {
        weivel_standard_lock_acquire(contracts->lock);
        contracts->holds++;
        weivel_standard_lock_release(contracts->lock);
    }
}

void weivel_standard_contracts_release(weivel_standard_contracts *contracts) {
    size_t left;
    if (contracts == NULL) {
        return;
    }
    weivel_standard_lock_acquire(contracts->lock);
    left = --contracts->holds;
    weivel_standard_lock_release(contracts->lock);
    if (left == 0) {
        free_set(contracts);
    }
}
