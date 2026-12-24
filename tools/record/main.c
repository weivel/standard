#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "files.h"
#include "platform.h"
#include "record.h"
#include "symbols.h"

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

static int fail(const char *what, const char *path) {
    fprintf(stderr, "weivel-record: %s %s\n", what, path);
    return RECORD_EXIT_FAILED;
}

static const weivel_standard_description *describe(void *context, const char *symbol) {
    record_description_symbol function = record_symbol(context, symbol);
    return function == NULL ? NULL : function();
}

static int read_declaration(const char *path, weivel_standard_library *library) {
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    char *bytes = NULL;
    size_t length = 0;
    weivel_status status;
    if (weivel_standard_files_read(path, &bytes, &length) != WEIVEL_STANDARD_FILES_DONE) {
        return fail("cannot read", path);
    }
    status = weivel_standard_read_library(bytes, length, library, &refusal);
    weivel_standard_memory_release(bytes);
    if (status != WEIVEL_STATUS_OK) {
        fprintf(stderr, "%s: %s\n", path, refusal.detail == NULL ? "it cannot be read" : refusal.detail);
        weivel_standard_refusal_release(&refusal);
        return RECORD_EXIT_REFUSED;
    }
    return RECORD_EXIT_DONE;
}

static int tell(const request *asked, record_verdict verdict, const record_text *why) {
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
static record_verdict compare_with_file(const request *asked, const record_source *source, const record_text *current,
                                        record_text *why) {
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
        record_put(why, "%s cannot be read", asked->record);
        return RECORD_UNREADABLE;
    }
    verdict = record_compare(source, recorded, current->bytes == NULL ? "" : current->bytes, why);
    weivel_standard_memory_release(recorded);
    return verdict;
}

static int carry_out(const request *asked, const record_source *source) {
    record_text current = {NULL, 0, 0, 0};
    record_text why = {NULL, 0, 0, 0};
    record_verdict verdict = record_render(source, &current, &why);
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
    record_text_release(&current);
    record_text_release(&why);
    return code;
}

static int run(const request *asked) {
    weivel_standard_library library = WEIVEL_INIT(weivel_standard_library);
    record_source source;
    void *module;
    int code = read_declaration(asked->declaration, &library);
    if (code != RECORD_EXIT_DONE) {
        return code;
    }
    module = record_open(asked->library);
    if (module == NULL) {
        code = fail("cannot load", asked->library);
    } else {
        source.library = &library;
        source.describe = describe;
        source.context = module;
        code = carry_out(asked, &source);
        record_close(module);
    }
    weivel_standard_library_release(&library);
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
