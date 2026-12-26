#include "prepared.h"

#include <string.h>

typedef weivel_standard_contract contract_t;

typedef struct preparing {
    const prepared_source *source;
    prepared_file *file;
    arena *from;
    written_text *why;
    caller_age age;
    unsigned form;
} preparing;

static int refuse_line(preparing *state, const call_line *line, const char *what, const char *fix) {
    if (!state->from->failed) {
        written_put(state->why, "line %lu: %s %s %s. Fix: %s", (unsigned long)line->number, line->target,
                    line->operation, what, fix);
    }
    return 0;
}

/* Which operation a line calls. */

static int is_answered(const contract_t *contract) {
    return contract->table == WEIVEL_STANDARD_CONTRACT_ANSWERED;
}

/** Every table the library answers is there from the start, so one no line calls is told at the end. */
static int add_contracts(preparing *state) {
    size_t count = 0;
    const contract_t *contracts = weivel_standard_contracts_all(state->source->contracts, &count);
    size_t at;
    for (at = 0; at < count; at++) {
        if (is_answered(&contracts[at]) &&
            covered_add(state->from, &state->file->tables, contracts[at].description, contracts[at].id,
                        state->source->table(state->source->context, &contracts[at])) == NULL) {
            return 0;
        }
    }
    return 1;
}

static int find_contract(preparing *state, const call_line *line, covered_table **table) {
    const contract_t *contract = weivel_standard_contract_named(state->source->contracts, line->target);
    if (contract == NULL) {
        return refuse_line(state, line, "names no contract of the library", "write the id its text gives");
    }
    if (!is_answered(contract)) {
        return refuse_line(state, line, "is no operation of the library's own: plugins provide the contract, or its "
                                        "table is made while a host runs",
                           "leave the line out");
    }
    *table = covered_named(state->file->tables, line->target);
    return 1;
}

static int find_table(preparing *state, giving *giving, prepared_call *call) {
    kept_name *name;
    if (call->line->target[0] != '$') {
        return find_contract(state, call->line, &call->table);
    }
    name = give_use(giving, "", call->line->target);
    if (name == NULL) {
        return 0;
    }
    if (name->definition == NULL) {
        return refuse_line(state, call->line, "is called on a handle, which has no operations",
                           "call the contract's operation and hand the handle in as its input");
    }
    call->through = name;
    call->table = covered_add(state->from, &state->file->tables, name->definition, name->definition->definition, NULL);
    return call->table != NULL;
}

static int find_operation(preparing *state, const call_line *line, const covered_table *table, size_t *operation) {
    *operation = operation_named(table->description, line->operation);
    return *operation < table->description->operation_count ||
           refuse_line(state, line, "names no operation of its table", "write a name the library's text gives");
}

/* What a line expects. */

/** A release of a struct is called by itself after each answer, and has nothing a line could hand it. */
static int fits_the_return(preparing *state, const prepared_call *call) {
    const weivel_standard_described_operation *operation = &call->table->description->operations[call->operation];
    int returns_nothing = operation->returns == WEIVEL_STANDARD_DESCRIBED_NOTHING;
    if (returns_nothing && operation->parameters[1].kind != WEIVEL_STANDARD_DESCRIBED_HANDLE) {
        return refuse_line(state, call->line, "is called by itself after each answer it frees", "leave the line out");
    }
    return returns_nothing == call->line->is_nothing ||
           refuse_line(state, call->line, returns_nothing ? "returns nothing" : "returns a status",
                       returns_nothing ? "write nothing after its inputs"
                                       : "write ok, none, malformed, refused, out-of-memory or outcome-unknown "
                                         "after its inputs");
}

/** The role a status fills, or 0 for one that fills nothing. */
static uint32_t filled_after(const call_line *line) {
    if (line->is_nothing) {
        return 0;
    }
    return line->status == WEIVEL_STATUS_OK        ? WEIVEL_STANDARD_DESCRIBED_ANSWER
           : line->status == WEIVEL_STATUS_REFUSED ? WEIVEL_STANDARD_DESCRIBED_REFUSAL
                                                   : 0;
}

/** A contract leaves an answer undefined on every status but ok, and a refusal on every one but refused. */
static int stands_after_its_status(preparing *state, const prepared_call *call) {
    const call_line *line = call->line;
    size_t at;
    for (at = 0; at < weivel_json_object_size(line->answers); at++) {
        const field *named = field_named(&call->given.fields, weivel_json_object_key_at(line->answers, at));
        if (named != NULL && named->role != filled_after(line)) {
            return refuse_line(state, line, "expects what its status leaves unfilled",
                               "write answers after ok alone, and a refusal after refused alone");
        }
    }
    return 1;
}

/** A name handed to an operation that returns nothing is released there. */
static void end_names(const prepared_call *call) {
    const name_use *use;
    for (use = call->uses; call->line->is_nothing && use != NULL; use = use->next) {
        use->name->is_dead = 1;
    }
}

/* Lines. */

static int prepare_call(preparing *state, prepared_call *call) {
    const call_line *line = call->line;
    giving giving = {state->from, state->why, &state->file->names, line->number, state->age, 0, 0, NULL, NULL,
                     state->form};
    int is_prepared;
    if (!find_table(state, &giving, call) || !find_operation(state, line, call->table, &call->operation) ||
        !fits_the_return(state, call)) {
        return 0;
    }
    giving.is_skipped |= !covered_is_known(call->table, call->operation, state->age);
    is_prepared = call_frame_make(state->from, call->table->description, call->operation, state->age, &call->given) &&
                  give_fields(&giving, &call->given.fields, line->inputs, "") &&
                  give_checks_inputs(&giving, &call->given.fields, line->inputs) &&
                  stands_after_its_status(state, call) &&
                  call_frame_make(state->from, call->table->description, call->operation, state->age, &call->expected);
    giving.is_expected = 1;
    is_prepared = is_prepared && give_fields(&giving, &call->expected.fields, line->answers, "");
    call->uses = giving.uses;
    call->tables = giving.tables;
    call->is_skipped = giving.is_skipped;
    call->table->operations[call->operation].is_skipped |= giving.is_skipped;
    call->table->operations[call->operation].is_called |= !giving.is_skipped;
    end_names(call);
    return is_prepared;
}

static int excuse(preparing *state, const call_line *line) {
    covered_table *table = covered_named(state->file->tables, line->target);
    size_t operation;
    if (table == NULL) {
        return refuse_line(state, line, "names no contract of the library and no table a line calls",
                           "write a contract's id, or the definition's name of a table an answer gave");
    }
    if (!find_operation(state, line, table, &operation)) {
        return 0;
    }
    if (table->operations[operation].is_called || table->operations[operation].is_skipped) {
        return refuse_line(state, line, "is said not to be called, and another line calls it", "leave one of them out");
    }
    table->operations[operation].is_excused = 1;
    return 1;
}

/** @implNote The call joins the file right or wrong, so what it made is freed with the rest. */
static int prepare_line(preparing *state, const call_line *line, prepared_call ***last) {
    prepared_call *call = arena_take(state->from, 1, sizeof *call);
    if (call == NULL) {
        return 0;
    }
    call->line = line;
    **last = call;
    *last = &call->next;
    return prepare_call(state, call);
}

int prepare_calls(const prepared_source *source, const call_lines *lines, caller_age age, arena *from,
                  prepared_file *file, written_text *why) {
    preparing state = {source, file, from, why, age, lines->form};
    prepared_call **last = &file->calls;
    const call_line *line;
    if (!add_contracts(&state)) {
        return 0;
    }
    for (line = lines->first; line != NULL; line = line->next) {
        if (line->kind == CALL_LINE_CALL && !prepare_line(&state, line, &last)) {
            return 0;
        }
    }
    for (line = lines->first; line != NULL; line = line->next) {
        if (line->kind == CALL_LINE_UNCALLED && !excuse(&state, line)) {
            return 0;
        }
    }
    return !from->failed;
}
