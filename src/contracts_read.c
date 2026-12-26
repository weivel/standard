#include "weivel/contracts.h"

#include "allocation.h"
#include "contract_layout.h"
#include "contract_places.h"
#include "contract_origins.h"
#include "contract_reading.h"
#include "description_faults.h"
#include "report.h"

#include <string.h>

/** Aligned for all a description holds. */
typedef union aligned_unit {
    void *pointer;
    double number;
    uint64_t whole;
} aligned_unit;

/** Zeroed memory a set hands out piece by piece and frees with itself, since a text makes thousands of small pieces. */
typedef struct taken_block {
    struct taken_block *next;
    /** The units not yet handed out, of those that follow the block, which begin on a unit of their own. */
    size_t left;
    aligned_unit aligned;
} taken_block;

/** How much a block holds at least, in units: 32 KiB. */
#define BLOCK_UNITS 4096u

/** A nested description copied from the contract `id`. */
typedef struct nested_origin {
    struct nested_origin *next;
    const weivel_standard_description *nested;
    const char *id;
} nested_origin;

struct weivel_standard_contracts {
    /** The text's copy, which every name points into. */
    char *bytes;
    taken_block *taken;
    nested_origin *origins;
    weivel_standard_contract *contracts;
    size_t contract_count;
};

static void *take(void *context, size_t count, size_t size) {
    weivel_standard_contracts *set = context;
    size_t units = (count * size + sizeof(aligned_unit) - 1) / sizeof(aligned_unit);
    taken_block *block = set->taken;
    if (block == NULL || block->left < units) {
        size_t held = units > BLOCK_UNITS ? units : BLOCK_UNITS;
        block = weivel_standard_memory_allocate_zeroed(1, sizeof *block + held * sizeof(aligned_unit));
        if (block == NULL) {
            return NULL;
        }
        block->left = held;
        block->next = set->taken;
        set->taken = block;
    }
    block->left -= units;
    return (aligned_unit *)(void *)(block + 1) + block->left;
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

static int lay_out_definition(contract_reading *state, const contract_definition *definition) {
    const char *why = NULL;
    switch (contract_lay_out(definition, &why)) {
    case WEIVEL_STATUS_OK:
        return 1;
    case WEIVEL_STATUS_REFUSED:
        return contract_text_refuse(&state->text, WEIVEL_STANDARD_REFUSAL_INVALID_VALUE, definition->line,
                                    "holds a definition that cannot be laid out: %s", why,
                                    "correct the structs below the definition");
    default:
        return contract_text_out_of_memory(&state->text);
    }
}

/* One contract. */

/**
 * Tells a fault in the words of the text, at the number of its line, since the check names a place by position; takes
 * the path. A fault no text should hold is told in the words of the struct.
 */
static int refuse_description(contract_reading *state, size_t begins, const weivel_standard_contract *contract,
                              const description_finding *found) {
    const contract_line *line = contract_line_at(&state->text, begins, contract->description, found->path);
    const described_fault *fault = description_fault_told(found->fault);
    int is_in_a_text = fault->in_a_text.detail != NULL;
    const fault_words *words = is_in_a_text ? &fault->in_a_text : &fault->in_the_struct;
    char *place =
        is_in_a_text ? contract_place_told(line, found->path) : weivel_standard_format_text("%s", found->path);
    char *detail = place == NULL ? NULL : weivel_standard_format_text(words->detail, place);
    weivel_standard_refusal_texts texts = {NULL, NULL, NULL};
    int is_filled;
    texts.path = found->path;
    if (detail != NULL) {
        texts.detail = weivel_standard_format_text("line %lu, in the contract `%s`: %s", (unsigned long)line->number,
                                                   contract->id, detail);
        texts.fix = weivel_standard_format_text(words->fix, place);
    }
    weivel_standard_memory_release(place);
    weivel_standard_memory_release(detail);
    is_filled = weivel_standard_fill_refusal(state->text.refusal, fault->code, texts);
    state->text.status = WEIVEL_STATUS_REFUSED;
    return is_filled ? 0 : contract_text_out_of_memory(&state->text);
}

static int check_description(contract_reading *state, size_t begins, const weivel_standard_contract *contract) {
    description_finding found = {FAULT_NAME_MISSING, NULL};
    weivel_status status =
        description_find_fault(contract->description, state->text.refusal == NULL ? NULL : &found);
    if (status == WEIVEL_STATUS_OK) {
        return 1;
    }
    if (status == WEIVEL_STATUS_OUT_OF_MEMORY) {
        return contract_text_out_of_memory(&state->text);
    }
    if (found.path != NULL) {
        return refuse_description(state, begins, contract, &found);
    }
    state->text.status = WEIVEL_STATUS_REFUSED;
    return 0;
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
    size_t begins = state->at;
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
    return check_description(state, begins - 1, contract);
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
    status = fill_set(set, text, length, refusal);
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

void weivel_standard_contracts_release(weivel_standard_contracts *contracts) {
    if (contracts != NULL) {
        free_set(contracts);
    }
}
