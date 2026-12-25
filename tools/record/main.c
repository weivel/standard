#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "carried.h"
#include "files.h"
#include "loaded.h"
#include "platform.h"
#include "record.h"

/**
 * @file
 * The weivel-record program: `weivel-record check <library> <declaration> <record>` answers whether the record says what
 * the library holds, and `weivel-record write` brings it up to date when nothing breaks. `weivel-record replace` writes
 * it whatever breaks, for a contract nobody outside its own projects was built with yet; the commit names why.
 */

enum { RECORD_EXIT_DONE = 0, RECORD_EXIT_REFUSED = 1, RECORD_EXIT_USAGE = 2, RECORD_EXIT_FAILED = 3 };

typedef struct request {
    const char *mode;
    const char *library;
    const char *declaration;
    const char *record;
} request;

typedef const weivel_standard_description *(*description_function)(void);

static int fail(const char *what, const char *path) {
    fprintf(stderr, "weivel-record: %s %s\n", what, path);
    return RECORD_EXIT_FAILED;
}

static const weivel_standard_description *describe(void *context, const char *symbol) {
    description_function function = (description_function)loaded_symbol(context, symbol);
    return function == NULL ? NULL : function();
}

static int tell(const request *asked, record_verdict verdict, const written_text *why) {
    switch (verdict) {
    case RECORD_SAME:
        return RECORD_EXIT_DONE;
    case RECORD_GROWN:
        fprintf(stderr, "%s: the library holds more than was recorded, and breaks nothing: record it with "
                        "`weivel-record write %s %s %s`\n",
                asked->record, asked->library, asked->declaration, asked->record);
        return RECORD_EXIT_REFUSED;
    case RECORD_OUT_OF_MEMORY:
        return fail("out of memory comparing", asked->record);
    default:
        fprintf(stderr, "%s: %s\n", asked->declaration, why->bytes == NULL ? "" : why->bytes);
        return RECORD_EXIT_REFUSED;
    }
}

/** What stands in the record compared with what the library holds; a record that is not there yet is grown from none. */
static record_verdict compare_with_file(const request *asked, const record_source *source, const written_text *current,
                                        written_text *why) {
    char *recorded = NULL;
    size_t length = 0;
    weivel_standard_file_kind kind = WEIVEL_STANDARD_FILE_UNKNOWN;
    record_verdict verdict;
    if (weivel_standard_files_kind(asked->record, &kind) == WEIVEL_STANDARD_FILES_DONE &&
        kind == WEIVEL_STANDARD_FILE_NOTHING) {
        return RECORD_GROWN;
    }
    switch (weivel_standard_files_read(asked->record, &recorded, &length)) {
    case WEIVEL_STANDARD_FILES_DONE:
        break;
    case WEIVEL_STANDARD_FILES_OUT_OF_MEMORY:
        return RECORD_OUT_OF_MEMORY;
    default:
        written_put(why, "%s cannot be read", asked->record);
        return RECORD_UNREADABLE;
    }
    verdict = record_compare(source, recorded, current->bytes == NULL ? "" : current->bytes, why);
    weivel_standard_memory_release(recorded);
    return verdict;
}

static int carry_out(const request *asked, const record_source *source) {
    written_text current = {NULL, 0, 0, 0};
    written_text why = {NULL, 0, 0, 0};
    record_verdict verdict = record_render(source, &current) ? RECORD_SAME : RECORD_OUT_OF_MEMORY;
    int code;
    if (verdict == RECORD_SAME && strcmp(asked->mode, "replace") != 0) {
        verdict = compare_with_file(asked, source, &current, &why);
    } else if (verdict == RECORD_SAME) {
        verdict = RECORD_GROWN;
    }
    if (verdict == RECORD_GROWN && strcmp(asked->mode, "check") != 0) {
        code = describe_write_file(asked->record, current.bytes, current.length)
                   ? RECORD_EXIT_DONE
                   : fail("cannot write", asked->record);
    } else {
        code = tell(asked, verdict, &why);
    }
    written_release(&current);
    written_release(&why);
    return code;
}

/** A library that answers compiled descriptions, each read by the symbol its declaration names. */
static int carry_out_declared(const request *asked, carried_library *carried) {
    size_t room = carried->declaration.service_count + carried->declaration.contract_count;
    weivel_standard_contract *contracts = weivel_standard_memory_allocate_zeroed(room + 1, sizeof *contracts);
    record_source source = {&carried->declaration, contracts, 0, NULL};
    written_text why = {NULL, 0, 0, 0};
    record_verdict verdict;
    int code;
    if (contracts == NULL) {
        return fail("out of memory reading", asked->declaration);
    }
    verdict = record_read_declared(&carried->declaration, describe, carried->module, contracts, &source.contract_count,
                                   &why);
    code = verdict == RECORD_SAME ? carry_out(asked, &source) : tell(asked, verdict, &why);
    written_release(&why);
    weivel_standard_memory_release(contracts);
    return code;
}

static int carry_out_text(const request *asked, const carried_library *carried) {
    record_source source = {&carried->declaration, NULL, 0, carried->text};
    source.contracts = weivel_standard_contracts_all(carried->contracts, &source.contract_count);
    return carry_out(asked, &source);
}

static int run(const request *asked) {
    carried_library carried;
    written_text why = {NULL, 0, 0, 0};
    int code;
    if (!carried_open(asked->declaration, asked->library, &carried, &why) ||
        (carried.text != NULL && !carried_agrees(&carried, &why))) {
        fprintf(stderr, "weivel-record: %s\n", why.bytes == NULL ? "out of memory" : why.bytes);
        code = why.failed ? RECORD_EXIT_FAILED : RECORD_EXIT_REFUSED;
    } else {
        code = carried.text != NULL ? carry_out_text(asked, &carried) : carry_out_declared(asked, &carried);
    }
    carried_close(&carried);
    written_release(&why);
    return code;
}

static int is_mode(const char *text) {
    return strcmp(text, "check") == 0 || strcmp(text, "write") == 0 || strcmp(text, "replace") == 0;
}

int main(int argc, char **argv) {
    char **arguments;
    size_t count;
    int code;
    if (!describe_arguments(argc, argv, &arguments, &count)) {
        fprintf(stderr, "weivel-record: the arguments cannot be read\n");
        return RECORD_EXIT_FAILED;
    }
    if (count != 5 || !is_mode(arguments[1])) {
        fprintf(stderr, "usage: weivel-record check|write|replace <library> <library.json> <record>\n");
        code = RECORD_EXIT_USAGE;
    } else {
        request asked = {arguments[1], arguments[2], arguments[3], arguments[4]};
        code = run(&asked);
    }
    describe_arguments_release(arguments, count);
    return code;
}
