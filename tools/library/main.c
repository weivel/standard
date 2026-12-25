#include <stdio.h>
#include <string.h>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

#include "allocation.h"
#include "beside.h"
#include "library.h"
#include "platform.h"
#include "run.h"

/**
 * @file
 * The weivel-library program, for whoever writes a library in any language: `check` says whether a built library and
 * what it says of itself agree, `layout` prints every size and offset on this machine, `header` a C header of its
 * contracts, `text` the text it carries, and `call` calls it as a file of calls says and compares its answers.
 */

enum { LIBRARY_EXIT_DONE = 0, LIBRARY_EXIT_REFUSED = 1, LIBRARY_EXIT_USAGE = 2, LIBRARY_EXIT_FAILED = 3 };

#define FIRST_LINE "weivel-contracts "

/** What a command works on: a library as it was built, or a text of contracts in a file. */
typedef struct subject {
    carried_library carried;
    weivel_standard_contracts *read;
    const weivel_standard_contracts *contracts;
} subject;

static int usage(void) {
    fprintf(stderr, "usage: weivel-library check <library.json> [<library>]\n"
                    "       weivel-library layout [<library.json> [<library>] | <text>]\n"
                    "       weivel-library header <library.json> [<library>] | <text>\n"
                    "       weivel-library text <library.json> [<library>]\n"
                    "       weivel-library call [--caller older|newer] <library.json> [<library>] <calls>\n"
                    "The library is the one beside its declaration when none is named, and `layout` alone prints the "
                    "standard's own structs.\n");
    return LIBRARY_EXIT_USAGE;
}

static int fail(const written_text *why) {
    fprintf(stderr, "weivel-library: %s\n", why->failed || why->bytes == NULL ? "out of memory" : why->bytes);
    return why->failed || why->bytes == NULL ? LIBRARY_EXIT_FAILED : LIBRARY_EXIT_REFUSED;
}

static int print(const char *bytes, size_t length) {
#if defined(_WIN32)
    _setmode(_fileno(stdout), _O_BINARY);
#endif
    if (fwrite(bytes, 1, length, stdout) == length && fflush(stdout) == 0) {
        return LIBRARY_EXIT_DONE;
    }
    fprintf(stderr, "weivel-library: the output cannot be written\n");
    return LIBRARY_EXIT_FAILED;
}

/* What is asked about. */

static int open_library(const char *declaration, const char *library, subject *asked, written_text *why) {
    char *beside = library == NULL ? library_beside(declaration, why) : NULL;
    int opened = (library != NULL || beside != NULL) &&
                 carried_open(declaration, library != NULL ? library : beside, &asked->carried, why);
    weivel_standard_memory_release(beside);
    asked->contracts = asked->carried.contracts;
    return opened;
}

static int open_subject(char **arguments, size_t count, subject *asked, written_text *why) {
    const char *library = count > 1 ? arguments[1] : NULL;
    int is_text = 0;
    if (library == NULL && !library_file_begins(arguments[0], FIRST_LINE, &is_text, why)) {
        return 0;
    }
    if (is_text) {
        int read = carried_read_file(arguments[0], &asked->read, why);
        asked->contracts = asked->read;
        return read;
    }
    return open_library(arguments[0], library, asked, why);
}

static int has_text(const char *declaration, const subject *asked, written_text *why) {
    if (asked->contracts == NULL) {
        written_put(why, "%s names no `describedBy`, so the library carries no text. Fix: name a library that serves "
                    "tables, or a text",
                    declaration);
    }
    return asked->contracts != NULL;
}

static void close_subject(subject *asked) {
    weivel_standard_contracts_release(asked->read);
    carried_close(&asked->carried);
}

/* The commands. */

static int run_check(const subject *asked, written_text *why) {
    size_t count = 0;
    if (!library_check(&asked->carried, why)) {
        return fail(why);
    }
    if (asked->contracts == NULL) {
        printf("every function the declaration names is exported, and it carries no text to check\n");
        return LIBRARY_EXIT_DONE;
    }
    weivel_standard_contracts_all(asked->contracts, &count);
    printf("the library and what it says of itself agree: %lu contracts\n", (unsigned long)count);
    return LIBRARY_EXIT_DONE;
}

static int run_print(const char *command, const subject *asked, written_text *why) {
    written_text text = {NULL, 0, 0, 0};
    int code;
    if (strcmp(command, "text") == 0) {
        return print(asked->carried.text, strlen(asked->carried.text));
    }
    if (strcmp(command, "layout") == 0 ? library_layout(asked->contracts, &text)
                                       : library_header(asked->contracts, &text, why)) {
        code = print(text.bytes, text.length);
    } else {
        code = fail(why);
    }
    written_release(&text);
    return code;
}

static int run_standards(void) {
    written_text text = {NULL, 0, 0, 0};
    int code = library_layout_of_the_standard(&text) ? print(text.bytes, text.length) : fail(&text);
    written_release(&text);
    return code;
}

/** Runs a command over `arguments`, those after its name; a text in a file has no library to check or to carry it. */
static int run(const char *command, char **arguments, size_t count) {
    int needs_library = strcmp(command, "check") == 0 || strcmp(command, "text") == 0;
    written_text why = {NULL, 0, 0, 0};
    subject asked;
    int code;
    memset(&asked, 0, sizeof asked);
    if (needs_library ? !open_library(arguments[0], count > 1 ? arguments[1] : NULL, &asked, &why)
                      : !open_subject(arguments, count, &asked, &why)) {
        code = fail(&why);
    } else if (strcmp(command, "check") == 0) {
        code = run_check(&asked, &why);
    } else {
        code = has_text(arguments[0], &asked, &why) ? run_print(command, &asked, &why) : fail(&why);
    }
    close_subject(&asked);
    written_release(&why);
    return code;
}

static int read_age(const char *word, caller_age *age) {
    *age = strcmp(word, "older") == 0 ? CALLER_OLDER : CALLER_NEWER;
    return *age == CALLER_OLDER || strcmp(word, "newer") == 0;
}

static int call_library(const subject *asked, const char *declaration, const char *calls, caller_age age,
                        written_text *why) {
    written_text told = {NULL, 0, 0, 0};
    calls_outcome outcome;
    int code;
    if (!has_text(declaration, asked, why) || !library_check(&asked->carried, why)) {
        return fail(why);
    }
    outcome = library_call(&asked->carried, calls, age, stdout, &told);
    code = outcome == CALLS_AGREE ? LIBRARY_EXIT_DONE : LIBRARY_EXIT_REFUSED;
    if (outcome == CALLS_UNREADABLE) {
        written_put(why, "%s: %s", calls, told.bytes == NULL ? "" : told.bytes);
        why->failed |= told.failed;
        code = fail(why) == LIBRARY_EXIT_FAILED ? LIBRARY_EXIT_FAILED : LIBRARY_EXIT_USAGE;
    }
    written_release(&told);
    return code;
}

/** `arguments` are those after `call`: the caller's age, the declaration, the library when it is named, the calls. */
static int run_call(char **arguments, size_t count) {
    caller_age age = CALLER_TODAY;
    written_text why = {NULL, 0, 0, 0};
    subject asked;
    int code;
    if (count > 1 && strcmp(arguments[0], "--caller") == 0) {
        if (!read_age(arguments[1], &age)) {
            return usage();
        }
        arguments += 2;
        count -= 2;
    }
    if (count < 2 || count > 3) {
        return usage();
    }
    memset(&asked, 0, sizeof asked);
    code = open_library(arguments[0], count == 3 ? arguments[1] : NULL, &asked, &why)
               ? call_library(&asked, arguments[0], arguments[count - 1], age, &why)
               : fail(&why);
    close_subject(&asked);
    written_release(&why);
    return code;
}

static int is_command(const char *text) {
    return strcmp(text, "check") == 0 || strcmp(text, "layout") == 0 || strcmp(text, "header") == 0 ||
           strcmp(text, "text") == 0;
}

int main(int argc, char **argv) {
    char **arguments;
    size_t count;
    int code;
    if (!describe_arguments(argc, argv, &arguments, &count)) {
        fprintf(stderr, "weivel-library: the arguments cannot be read\n");
        return LIBRARY_EXIT_FAILED;
    }
    if (count == 2 && strcmp(arguments[1], "layout") == 0) {
        code = run_standards();
    } else if (count > 1 && strcmp(arguments[1], "call") == 0) {
        code = run_call(arguments + 2, count - 2);
    } else if (count < 3 || count > 4 || !is_command(arguments[1])) {
        code = usage();
    } else {
        code = run(arguments[1], arguments + 2, count - 2);
    }
    describe_arguments_release(arguments, count);
    return code;
}
