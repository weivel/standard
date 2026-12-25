#include "library.h"

#include <string.h>

#include "contract_origins.h"
#include "loaded.h"
#include "record.h"

#include "weivel/descriptions.h"

typedef const void *(*table_function)(void);

/** One contract the standard itself describes, whose copies in other libraries must say what it does. */
typedef struct standards_contract {
    const char *id;
    const weivel_standard_description *(*describe)(void);
} standards_contract;

static int exports(const carried_library *carried, const char *symbol, written_text *why) {
    if (loaded_symbol(carried->module, symbol) != NULL) {
        return 1;
    }
    written_put(why, "the library exports no `%s`. Fix: export it, or name the function meant", symbol);
    return 0;
}

static int check_functions(const carried_library *carried, written_text *why) {
    const weivel_standard_library *declaration = &carried->declaration;
    size_t service;
    size_t at;
    if (declaration->release != NULL && !exports(carried, declaration->release, why)) {
        return 0;
    }
    for (service = 0; service < declaration->service_count; service++) {
        for (at = 0; at < declaration->services[service].function_count; at++) {
            if (!exports(carried, declaration->services[service].functions[at].symbol, why)) {
                return 0;
            }
        }
    }
    return 1;
}

/* Tables. */

static const void *table_of(const carried_library *carried, const weivel_standard_contract *contract) {
    return ((table_function)loaded_symbol(carried->module, contract->answered_by))();
}

static size_t size_in_text(const weivel_standard_description *description) {
    size_t at;
    for (at = 0; at < description->type_count; at++) {
        if (strcmp(description->types[at].name, description->definition) == 0) {
            return description->types[at].size;
        }
    }
    return 0;
}

static int check_table(const carried_library *carried, const weivel_standard_contract *contract, written_text *why) {
    size_t expected = size_in_text(contract->description);
    const void *table;
    uint32_t size;
    if (!exports(carried, contract->answered_by, why)) {
        return 0;
    }
    table = table_of(carried, contract);
    if (table == NULL) {
        written_put(why, "`%s` answers no table for `%s`. Fix: answer the address of the table", contract->answered_by,
                    contract->id);
        return 0;
    }
    memcpy(&size, table, sizeof size);
    if (size != expected) {
        written_put(why, "the table of `%s` is %u bytes, and the text describes one of %lu. Fix: make the table's "
                    "struct and the text hold the same members and functions, and set `size` to the struct's size",
                    contract->id, (unsigned)size, (unsigned long)expected);
        return 0;
    }
    return 1;
}

static int check_tables(const carried_library *carried, written_text *why) {
    size_t count = 0;
    const weivel_standard_contract *all = weivel_standard_contracts_all(carried->contracts, &count);
    size_t at;
    size_t before;
    for (at = 0; at < count; at++) {
        if (all[at].table != WEIVEL_STANDARD_CONTRACT_ANSWERED) {
            continue;
        }
        if (!check_table(carried, &all[at], why)) {
            return 0;
        }
        for (before = 0; before < at; before++) {
            if (all[before].table == WEIVEL_STANDARD_CONTRACT_ANSWERED &&
                table_of(carried, &all[before]) == table_of(carried, &all[at])) {
                written_put(why, "`%s` and `%s` are answered by one table. Fix: answer each contract its own table",
                            all[before].id, all[at].id);
                return 0;
            }
        }
    }
    return 1;
}

/* Copies of the standard's contracts. */

static const standards_contract OWN[] = {{"weivel.config", weivel_standard_config_description},
                                         {"weivel.secrets", weivel_standard_secrets_description},
                                         {"weivel.paths", weivel_standard_paths_description},
                                         {"weivel.log", weivel_standard_log_description},
                                         {"weivel.events", weivel_standard_events_description}};

static const weivel_standard_description *standards_description(const char *id) {
    size_t at;
    for (at = 0; at < sizeof OWN / sizeof OWN[0]; at++) {
        if (strcmp(OWN[at].id, id) == 0) {
            return OWN[at].describe();
        }
    }
    return NULL;
}

/** The contract alone as a record, said alike whoever answers its table, so only what it holds is compared. */
static written_text record_of(const char *id, const weivel_standard_description *description) {
    const weivel_standard_contract contract = {id, description->revision, WEIVEL_STANDARD_CONTRACT_MADE_AT_RUN_TIME,
                                               NULL, description};
    written_text text = {NULL, 0, 0, 0};
    written_begin(&text);
    written_contract(&text, &contract, NULL, NULL);
    written_end(&text);
    return text;
}

static record_verdict compare_copy(const char *id, const weivel_standard_description *copy,
                                   const weivel_standard_description *own, written_text *differs) {
    static const weivel_standard_library NO_LIBRARY = WEIVEL_INIT(weivel_standard_library);
    const weivel_standard_contract contract = {id, own->revision, WEIVEL_STANDARD_CONTRACT_MADE_AT_RUN_TIME, NULL,
                                               own};
    const record_source source = {&NO_LIBRARY, &contract, 1, NULL};
    written_text copied = record_of(id, copy);
    written_text standards = record_of(id, own);
    record_verdict verdict = copied.failed || standards.failed
                                 ? RECORD_OUT_OF_MEMORY
                                 : record_compare(&source, copied.bytes, standards.bytes, differs);
    written_release(&copied);
    written_release(&standards);
    return verdict;
}

/** An earlier revision of the standard's contract may lack what a later one added, and nothing may be otherwise. */
static int check_copy(const char *id, const weivel_standard_description *copy, written_text *why) {
    const weivel_standard_description *own = standards_description(id);
    written_text differs = {NULL, 0, 0, 0};
    record_verdict verdict;
    if (own == NULL) {
        return 1;
    }
    if (copy->revision > own->revision) {
        written_put(why, "the text holds revision %u of `%s`, and this program knows revision %u. Fix: check it with the "
                    "weivel-library of the standard it was copied from",
                    (unsigned)copy->revision, id, (unsigned)own->revision);
        return 0;
    }
    verdict = compare_copy(id, copy, own, &differs);
    if (verdict == RECORD_OUT_OF_MEMORY) {
        why->failed = 1;
    } else if (verdict != RECORD_SAME && verdict != RECORD_GROWN) {
        written_put(why, "the text's copy of `%s` is not what the standard describes (%s). Fix: copy it again from the "
                    "standard's text",
                    id, differs.bytes == NULL ? "" : differs.bytes);
    }
    written_release(&differs);
    return verdict == RECORD_SAME || verdict == RECORD_GROWN;
}

/** A standard contract's definition, or one of another contract in the same text. */
static int is_a_contracts(const carried_library *carried, const char *definition) {
    size_t count = 0;
    const weivel_standard_contract *all = weivel_standard_contracts_all(carried->contracts, &count);
    size_t at;
    for (at = 0; at < count; at++) {
        if (strcmp(all[at].description->definition, definition) == 0) {
            return 1;
        }
    }
    for (at = 0; at < sizeof OWN / sizeof OWN[0]; at++) {
        if (strcmp(OWN[at].describe()->definition, definition) == 0) {
            return 1;
        }
    }
    return 0;
}

/** Without its line a copy counts as no contract, at revision 0, and no plugin would be held to it. */
static int says_its_origin(const carried_library *carried, const weivel_standard_description *nested,
                           const char *within, written_text *why) {
    if (!is_a_contracts(carried, nested->definition)) {
        return 1;
    }
    written_put(why, "`%s` below `%s` says no contract it was copied from. Fix: write `of <id> <revision>` below its "
                "`definition` line",
                nested->definition, within);
    return 0;
}

static int check_nested_copies(const carried_library *carried, const char *within,
                               const weivel_standard_description *description, written_text *why) {
    size_t at;
    for (at = 0; at < description->definition_count; at++) {
        const weivel_standard_description *nested = description->definitions[at];
        const char *id = weivel_standard_contract_origin(carried->contracts, nested);
        if (!(id != NULL ? check_copy(id, nested, why) : says_its_origin(carried, nested, within, why)) ||
            !check_nested_copies(carried, within, nested, why)) {
            return 0;
        }
    }
    return 1;
}

static int check_copies(const carried_library *carried, written_text *why) {
    size_t count = 0;
    const weivel_standard_contract *all = weivel_standard_contracts_all(carried->contracts, &count);
    size_t at;
    for (at = 0; at < count; at++) {
        if (!check_copy(all[at].id, all[at].description, why) ||
            !check_nested_copies(carried, all[at].id, all[at].description, why)) {
            return 0;
        }
    }
    return 1;
}

int library_check(const carried_library *carried, written_text *why) {
    if (carried->contracts == NULL) {
        return check_functions(carried, why);
    }
    if (weivel_standard_config_description() == NULL) {
        why->failed = 1;
        return 0;
    }
    return carried_agrees(carried, why) && check_functions(carried, why) && check_tables(carried, why) &&
           check_copies(carried, why);
}
