#include "weivel/contracts.h"

#include "report.h"
#include "sized.h"

#include <string.h>

typedef weivel_standard_field_path field_path;

/** `status` is OK until a rule is broken, which ends the check. */
typedef struct checking {
    weivel_standard_library library;
    const weivel_standard_contracts *contracts;
    weivel_standard_refusal *refusal;
    weivel_status status;
} checking;

/** A contract as the declaration lists it: in which list and where, and what the text must then say of its table. */
typedef struct declared_contract {
    const char *id;
    uint32_t revision;
    uint32_t table;
    size_t index;
} declared_contract;

typedef struct declared_list {
    const char *key;
    const char *id_key;
} declared_list;

/** Indexed by weivel_standard_contract_table. */
static const declared_list LISTS[] = {
    {"none", "id"}, {"services", "id"}, {"contracts", "capability"}, {"madeAtRunTime", "id"}};

#define LIBRARY_FIRST_SHAPE (offsetof(weivel_standard_library, storage) + sizeof(void *))
#define NOWHERE SIZE_MAX

/** Takes the texts; 0 always, for a check to answer. */
static int refuse(checking *state, uint32_t code, const field_path *path, char *detail, char *fix) {
    weivel_standard_refusal_texts texts = {detail, fix, NULL};
    if (state->refusal == NULL) {
        weivel_standard_release_texts(&texts);
        state->status = WEIVEL_STATUS_REFUSED;
        return 0;
    }
    texts.path = weivel_standard_path_text(path);
    state->status = weivel_standard_fill_refusal(state->refusal, code, texts) ? WEIVEL_STATUS_REFUSED
                                                                              : WEIVEL_STATUS_OUT_OF_MEMORY;
    return 0;
}

/** The path of `key` in the entry at `index` of a list, or of the entry itself for a NULL key. */
static int refuse_entry(checking *state, uint32_t code, const char *list, size_t index, const char *key, char *detail,
                        char *fix) {
    const field_path named = {NULL, list, 0};
    const field_path entry = {&named, NULL, index};
    const field_path field = {&entry, key, 0};
    return refuse(state, code, key == NULL ? &entry : &field, detail, fix);
}

/** The contract at `at` of the three lists taken one after the other, its id NULL for bytes; 0 past the last. */
static int declared_at(const weivel_standard_library *library, size_t at, declared_contract *declared) {
    memset(declared, 0, sizeof *declared);
    declared->index = at;
    if (at < library->service_count) {
        if (library->services[at].function_count == 0) {
            declared->id = library->services[at].id;
            declared->revision = library->services[at].revision;
            declared->table = WEIVEL_STANDARD_CONTRACT_ANSWERED;
        }
        return 1;
    }
    declared->index = at -= library->service_count;
    if (at < library->contract_count) {
        declared->id = library->contracts[at].capability;
        declared->revision = library->contracts[at].revision;
        declared->table = WEIVEL_STANDARD_CONTRACT_PROVIDED_BY_PLUGINS;
        return 1;
    }
    declared->index = at -= library->contract_count;
    if (at < library->made_at_run_time_count) {
        declared->id = library->made_at_run_time[at].id;
        declared->revision = library->made_at_run_time[at].revision;
        declared->table = WEIVEL_STANDARD_CONTRACT_MADE_AT_RUN_TIME;
        return 1;
    }
    return 0;
}

static int stands_in_the_text(checking *state, const declared_contract *declared) {
    const weivel_standard_contract *carrying = weivel_standard_contract_named(state->contracts, declared->id);
    const declared_list *list = &LISTS[declared->table];
    if (carrying == NULL) {
        return refuse_entry(
            state, WEIVEL_STANDARD_REFUSAL_NOT_FOUND, list->key, declared->index, list->id_key,
            weivel_standard_format_text("the declaration lists `%s` and the library's text does not hold it",
                                        declared->id),
            weivel_standard_format_text("describe it in the text, or take it out of `%s`", list->key));
    }
    if (carrying->table != declared->table) {
        return refuse_entry(
            state, WEIVEL_STANDARD_REFUSAL_CONFLICTING_FIELD, list->key, declared->index, list->id_key,
            weivel_standard_format_text("the declaration lists `%s` under `%s`, and its line of fact in the text belongs "
                                        "under `%s`",
                                        declared->id, list->key, LISTS[carrying->table].key),
            weivel_standard_format_text("move it there, or correct the text"));
    }
    if (carrying->revision != declared->revision) {
        return refuse_entry(
            state, WEIVEL_STANDARD_REFUSAL_CONFLICTING_FIELD, list->key, declared->index, "revision",
            weivel_standard_format_text("the declaration states `%s` at revision %u and the text at %u", declared->id,
                                        (unsigned)declared->revision, (unsigned)carrying->revision),
            weivel_standard_format_text("make both say the same"));
    }
    return 1;
}

static int stands_in_the_declaration(checking *state, const weivel_standard_contract *carrying) {
    const field_path path = {NULL, "describedBy", 0};
    declared_contract declared;
    size_t at;
    for (at = 0; declared_at(&state->library, at, &declared); at++) {
        if (declared.id != NULL && strcmp(declared.id, carrying->id) == 0) {
            return 1;
        }
    }
    return refuse(state, WEIVEL_STANDARD_REFUSAL_MISSING_FIELD, &path,
                  weivel_standard_format_text("the library's text holds `%s` and the declaration does not list it",
                                              carrying->id),
                  weivel_standard_format_text("list it under `%s`", LISTS[carrying->table].key));
}

/** Reads the declaration by its own `size`; MALFORMED, or OUT_OF_MEMORY, when a call cannot be carried out. */
static weivel_status begin(checking *state, const weivel_standard_library *library,
                           const weivel_standard_contracts *contracts, weivel_standard_refusal *refusal) {
    const weivel_standard_library empty = WEIVEL_INIT(weivel_standard_library);
    if (weivel_standard_refusal_is_unusable(refusal)) {
        return WEIVEL_STATUS_MALFORMED;
    }
    if (library == NULL || library->size < LIBRARY_FIRST_SHAPE) {
        return weivel_standard_refuse_call(refusal, "a check of a library was given no declaration, or one too small",
                                           "pass the declaration weivel_standard_read_library filled");
    }
    state->library = empty;
    memcpy(&state->library, library, library->size < sizeof empty ? library->size : sizeof empty);
    if (contracts == NULL && state->library.described_by != NULL) {
        return weivel_standard_refuse_call(refusal, "a check of a library that names a text was given no contracts",
                                           "pass the set weivel_standard_read_contracts answered for its text");
    }
    state->contracts = contracts;
    state->refusal = refusal;
    state->status = WEIVEL_STATUS_OK;
    return WEIVEL_STATUS_OK;
}

weivel_status weivel_standard_library_check(const weivel_standard_library *library,
                                            const weivel_standard_contracts *contracts,
                                            weivel_standard_refusal *refusal) {
    checking state;
    declared_contract declared;
    const weivel_standard_contract *all;
    size_t count = 0;
    size_t at;
    weivel_status begun = begin(&state, library, contracts, refusal);
    if (begun != WEIVEL_STATUS_OK) {
        return begun;
    }
    for (at = 0; declared_at(&state.library, at, &declared); at++) {
        if (declared.id != NULL && !stands_in_the_text(&state, &declared)) {
            return state.status;
        }
    }
    all = weivel_standard_contracts_all(contracts, &count);
    for (at = 0; at < count; at++) {
        if (!stands_in_the_declaration(&state, &all[at])) {
            return state.status;
        }
    }
    return WEIVEL_STATUS_OK;
}

/* Tables. */

static size_t size_in_text(const weivel_standard_description *description) {
    size_t at = 0;
    while (strcmp(description->types[at].name, description->definition) != 0) {
        at++;
    }
    return description->types[at].size;
}

static int is_at_its_size(checking *state, size_t service, const weivel_standard_contract *contract,
                          const void *table) {
    size_t expected = size_in_text(contract->description);
    uint32_t size;
    if (table == NULL) {
        return refuse_entry(state, WEIVEL_STANDARD_REFUSAL_INVALID_VALUE, "services", service, NULL,
                            weivel_standard_format_text("`%s` answers no table for `%s`", contract->answered_by,
                                                        contract->id),
                            weivel_standard_format_text("answer the address of the table"));
    }
    memcpy(&size, table, sizeof size);
    return size == expected ||
           refuse_entry(state, WEIVEL_STANDARD_REFUSAL_INVALID_VALUE, "services", service, NULL,
                        weivel_standard_format_text("the table of `%s` is %u bytes, and the text describes one of %lu",
                                                    contract->id, (unsigned)size, (unsigned long)expected),
                        weivel_standard_format_text("make the table's struct and the text hold the same members and "
                                                    "functions, and set `size` to the struct's size"));
}

/** The service before `service` whose table is `tables[service]` too, or NOWHERE. */
static size_t shares_its_table(const checking *state, const void *const *tables, size_t service) {
    size_t before;
    for (before = 0; before < service; before++) {
        if (state->library.services[before].function_count == 0 && tables[before] == tables[service]) {
            return before;
        }
    }
    return NOWHERE;
}

static int check_table(checking *state, const void *const *tables, size_t service) {
    const weivel_standard_library_service *declared = &state->library.services[service];
    const declared_contract listed = {declared->id, declared->revision, WEIVEL_STANDARD_CONTRACT_ANSWERED, service};
    size_t before;
    if (!stands_in_the_text(state, &listed) ||
        !is_at_its_size(state, service, weivel_standard_contract_named(state->contracts, declared->id),
                        tables[service])) {
        return 0;
    }
    before = shares_its_table(state, tables, service);
    return before == NOWHERE ||
           refuse_entry(state, WEIVEL_STANDARD_REFUSAL_DUPLICATE, "services", service, NULL,
                        weivel_standard_format_text("`%s` and `%s` are answered by one table",
                                                    state->library.services[before].id, declared->id),
                        weivel_standard_format_text("answer each contract its own table"));
}

weivel_status weivel_standard_library_check_tables(const weivel_standard_library *library,
                                                   const weivel_standard_contracts *contracts,
                                                   const void *const *tables, size_t table_count,
                                                   weivel_standard_refusal *refusal) {
    checking state;
    size_t service;
    weivel_status begun = begin(&state, library, contracts, refusal);
    if (begun != WEIVEL_STATUS_OK) {
        return begun;
    }
    if (table_count != state.library.service_count || (tables == NULL && table_count > 0)) {
        return weivel_standard_refuse_call(refusal, "weivel_standard_library_check_tables was not given a table for each "
                                                    "service",
                                           "pass one entry for each service, the table its function answered, and how "
                                           "many there are");
    }
    for (service = 0; service < state.library.service_count; service++) {
        if (state.library.services[service].function_count == 0 && !check_table(&state, tables, service)) {
            return state.status;
        }
    }
    return WEIVEL_STATUS_OK;
}
