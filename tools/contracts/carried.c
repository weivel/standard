#include "carried.h"

#include "allocation.h"
#include "files.h"
#include "loaded.h"

#include <string.h>

typedef const char *(*text_function)(void);

int say_refusal(weivel_status status, weivel_standard_refusal *refusal, written_text *why) {
    if (status == WEIVEL_STATUS_OUT_OF_MEMORY) {
        why->failed = 1;
    } else if (status != WEIVEL_STATUS_OK) {
        written_put(why, "%s. Fix: %s", refusal->detail, refusal->fix);
    }
    weivel_standard_refusal_release(refusal);
    return status == WEIVEL_STATUS_OK;
}

/** As say_refusal, `path` being the file at fault. */
static int say_status(weivel_status status, const char *path, weivel_standard_refusal *refusal, written_text *why) {
    if (status != WEIVEL_STATUS_OK && status != WEIVEL_STATUS_OUT_OF_MEMORY) {
        written_put(why, "%s: ", path);
    }
    return say_refusal(status, refusal, why);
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

int carried_agrees(const carried_library *carried, written_text *why) {
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    return say_refusal(weivel_standard_library_check(&carried->declaration, carried->contracts, &refusal), &refusal, why);
}

void carried_close(carried_library *carried) {
    weivel_standard_contracts_release(carried->contracts);
    if (carried->module != NULL) {
        loaded_close(carried->module);
    }
    weivel_standard_library_release(&carried->declaration);
    memset(carried, 0, sizeof *carried);
}
