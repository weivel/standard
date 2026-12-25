#include "carried.h"

#include "allocation.h"
#include "files.h"
#include "loaded.h"

#include <string.h>

typedef const char *(*text_function)(void);

/** A contract as the declaration lists it: under which key, and what the text must then say of its table. */
typedef struct declared_contract {
    const char *id;
    uint32_t revision;
    uint32_t table;
} declared_contract;

/** Indexed by weivel_standard_contract_table. */
static const char *const LISTS[] = {"none", "services", "contracts", "madeAtRunTime"};

/** 1 for OK; 0 for any other, `why` failed when memory ran out and saying the refusal otherwise. */
static int say_status(weivel_status status, const char *path, weivel_standard_refusal *refusal, written_text *why) {
    if (status == WEIVEL_STATUS_OUT_OF_MEMORY) {
        why->failed = 1;
    } else if (status != WEIVEL_STATUS_OK) {
        written_put(why, "%s: %s. Fix: %s", path, refusal->detail, refusal->fix);
    }
    weivel_standard_refusal_release(refusal);
    return status == WEIVEL_STATUS_OK;
}

static int read_file(const char *path, char **bytes, size_t *length, written_text *why) {
    switch (weivel_standard_files_read(path, bytes, length)) {
    case WEIVEL_STANDARD_FILES_DONE:
        return 1;
    case WEIVEL_STANDARD_FILES_OUT_OF_MEMORY:
        why->failed = 1;
        return 0;
    case WEIVEL_STANDARD_FILES_TOO_LARGE:
        written_put(why, "%s: it is larger than 1 MiB. Fix: name the file meant, which is far smaller", path);
        return 0;
    default:
        written_put(why, "%s: it cannot be read. Fix: name a file that is there and can be read", path);
        return 0;
    }
}

int carried_read_declaration(const char *path, weivel_standard_library *declaration, written_text *why) {
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    char *bytes = NULL;
    size_t length = 0;
    weivel_status status;
    if (!read_file(path, &bytes, &length, why)) {
        return 0;
    }
    status = weivel_standard_read_library(bytes, length, declaration, &refusal);
    weivel_standard_memory_release(bytes);
    return say_status(status, path, &refusal, why);
}

static int read_contracts(const char *path, const char *text, size_t length, weivel_standard_contracts **contracts,
                          written_text *why) {
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    return say_status(weivel_standard_read_contracts(text, length, contracts, &refusal), path, &refusal, why);
}

int carried_read_file(const char *path, weivel_standard_contracts **contracts, written_text *why) {
    char *bytes = NULL;
    size_t length = 0;
    int read;
    if (!read_file(path, &bytes, &length, why)) {
        return 0;
    }
    read = read_contracts(path, bytes, length, contracts, why);
    weivel_standard_memory_release(bytes);
    return read;
}

static int read_carried(const char *library, carried_library *carried, written_text *why) {
    const char *symbol = carried->declaration.described_by;
    text_function answer = (text_function)loaded_symbol(carried->module, symbol);
    if (answer == NULL) {
        written_put(why, "%s: it exports no `%s`, which `describedBy` names. Fix: export the function, or name the one "
                    "that answers the text",
                    library, symbol);
        return 0;
    }
    carried->text = answer();
    if (carried->text == NULL) {
        written_put(why, "%s: `%s` answers no text. Fix: answer the text the library carries, ended by a NUL", library,
                    symbol);
        return 0;
    }
    return read_contracts(library, carried->text, strlen(carried->text), &carried->contracts, why);
}

int carried_open(const char *declaration, const char *library, carried_library *carried, written_text *why) {
    memset(carried, 0, sizeof *carried);
    carried->declaration.size = (uint32_t)sizeof carried->declaration;
    if (!carried_read_declaration(declaration, &carried->declaration, why)) {
        return 0;
    }
    carried->module = loaded_open(library);
    if (carried->module == NULL) {
        written_put(why, "%s: it cannot be loaded. Fix: name a library built for this platform, with every library it "
                    "needs beside it",
                    library);
        return 0;
    }
    return carried->declaration.described_by == NULL || read_carried(library, carried, why);
}

/** The contract at `at` of the three lists taken one after the other, bytes services left out; 0 past the last. */
static int declared_at(const weivel_standard_library *library, size_t at, declared_contract *declared) {
    memset(declared, 0, sizeof *declared);
    if (at < library->service_count) {
        if (library->services[at].function_count == 0) {
            declared->id = library->services[at].id;
            declared->revision = library->services[at].revision;
            declared->table = WEIVEL_STANDARD_CONTRACT_ANSWERED;
        }
        return 1;
    }
    at -= library->service_count;
    if (at < library->contract_count) {
        declared->id = library->contracts[at].capability;
        declared->revision = library->contracts[at].revision;
        declared->table = WEIVEL_STANDARD_CONTRACT_PROVIDED_BY_PLUGINS;
        return 1;
    }
    at -= library->contract_count;
    if (at < library->made_at_run_time_count) {
        declared->id = library->made_at_run_time[at].id;
        declared->revision = library->made_at_run_time[at].revision;
        declared->table = WEIVEL_STANDARD_CONTRACT_MADE_AT_RUN_TIME;
        return 1;
    }
    return 0;
}

static int stands_in_the_text(const carried_library *carried, const declared_contract *declared, written_text *why) {
    const weivel_standard_contract *carrying = weivel_standard_contract_named(carried->contracts, declared->id);
    if (carrying == NULL) {
        written_put(why, "the declaration lists `%s` and the library's text does not hold it. Fix: describe it in the "
                    "text, or take it out of `%s`",
                    declared->id, LISTS[declared->table]);
        return 0;
    }
    if (carrying->table != declared->table) {
        written_put(why, "the declaration lists `%s` under `%s`, and its line of fact in the text belongs under `%s`. "
                    "Fix: move it there, or correct the text",
                    declared->id, LISTS[declared->table], LISTS[carrying->table]);
        return 0;
    }
    if (carrying->revision != declared->revision) {
        written_put(why, "the declaration states `%s` at revision %u and the text at %u. Fix: make both say the same",
                    declared->id, (unsigned)declared->revision, (unsigned)carrying->revision);
        return 0;
    }
    return 1;
}

static int stands_in_the_declaration(const carried_library *carried, const weivel_standard_contract *carrying,
                                     written_text *why) {
    declared_contract declared;
    size_t at;
    for (at = 0; declared_at(&carried->declaration, at, &declared); at++) {
        if (declared.id != NULL && strcmp(declared.id, carrying->id) == 0) {
            return 1;
        }
    }
    written_put(why, "the library's text holds `%s` and the declaration does not list it. Fix: list it under `%s`",
                carrying->id, LISTS[carrying->table]);
    return 0;
}

int carried_agrees(const carried_library *carried, written_text *why) {
    size_t count = 0;
    const weivel_standard_contract *all = weivel_standard_contracts_all(carried->contracts, &count);
    declared_contract declared;
    size_t at;
    for (at = 0; declared_at(&carried->declaration, at, &declared); at++) {
        if (declared.id != NULL && !stands_in_the_text(carried, &declared, why)) {
            return 0;
        }
    }
    for (at = 0; at < count; at++) {
        if (!stands_in_the_declaration(carried, &all[at], why)) {
            return 0;
        }
    }
    return 1;
}

void carried_close(carried_library *carried) {
    weivel_standard_contracts_release(carried->contracts);
    if (carried->module != NULL) {
        loaded_close(carried->module);
    }
    weivel_standard_library_release(&carried->declaration);
    memset(carried, 0, sizeof *carried);
}
