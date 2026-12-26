#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <fcntl.h>
#include <io.h>
#endif

#include "allocation.h"
#include "apart.h"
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

/** How long a library may be silent before it counts as hanging, when `--wait` says nothing else. */
#define WAIT_SECONDS 10u
#define MOST_WAIT_SECONDS 3600u

/** What a command works on: a library as it was built, or a text of contracts in a file. */
typedef struct subject {
    carried_library carried;
    weivel_standard_contracts *read;
    const weivel_standard_contracts *contracts;
} subject;

static int usage(void) {
    fprintf(stderr, "usage: weivel-library check <library.json> [<library>]\n"
                    "       weivel-library layout [<library.json> [<library>] | <text>]\n"
                    "       weivel-library header [--from <header> <type>]... [--status <header> <type>] <library.json> "
                    "[<library>] | <text>\n"
                    "       weivel-library text <library.json> [<library>]\n"
                    "       weivel-library call [--caller older|newer] [--wait <seconds>] <library.json> [<library>] <calls>\n"
                    "The library is the one beside its declaration when none is named, and `layout` alone prints the "
                    "standard's own structs. `header` includes the <header> declaring a <type> instead of declaring it, and "
                    "`--status` names the type operations answer.\n");
    return LIBRARY_EXIT_USAGE;
}

static int fail_on(FILE *errors, const written_text *why) {
    fprintf(errors, "weivel-library: %s\n", why->failed || why->bytes == NULL ? "out of memory" : why->bytes);
    return why->failed || why->bytes == NULL ? LIBRARY_EXIT_FAILED : LIBRARY_EXIT_REFUSED;
}

static int fail(const written_text *why) {
    return fail_on(stderr, why);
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

static int run_print(const char *command, const subject *asked, const header_request *request, written_text *why) {
    written_text text = {NULL, 0, 0, 0};
    int code;
    if (strcmp(command, "text") == 0) {
        return print(asked->carried.text, strlen(asked->carried.text));
    }
    if (strcmp(command, "layout") == 0 ? library_layout(asked->contracts, &text)
                                       : library_header(asked->contracts, request, &text, why)) {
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

/**
 * Runs a command over `arguments`, those after its name and its options; a text in a file has no library to check or to
 * carry it. `request` is read by `header` alone.
 */
static int run(const char *command, char **arguments, size_t count, const header_request *request) {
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
        code = has_text(arguments[0], &asked, &why) ? run_print(command, &asked, request, &why) : fail(&why);
    }
    close_subject(&asked);
    written_release(&why);
    return code;
}

/** Takes the option at the front of `arguments` into the request, whose types have room; 0 for none it knows. */
static int read_header_option(char **arguments, declared_elsewhere *types, header_request *request) {
    const declared_elsewhere named = {arguments[1], arguments[2]};
    if (strcmp(arguments[0], "--from") == 0) {
        types[request->type_count++] = named;
        return 1;
    }
    if (strcmp(arguments[0], "--status") != 0 || request->status.type != NULL) {
        return 0;
    }
    request->status = named;
    return 1;
}

/** `arguments` are those after `header`: options, then the declaration and its library, or a text. */
static int run_header(char **arguments, size_t count) {
    declared_elsewhere *types = weivel_standard_memory_allocate_zeroed(count + 1, sizeof *types);
    header_request request = {types, 0, {NULL, NULL}};
    size_t at = 0;
    int code;
    if (types == NULL) {
        fprintf(stderr, "weivel-library: out of memory\n");
        return LIBRARY_EXIT_FAILED;
    }
    while (at + 3 < count && read_header_option(arguments + at, types, &request)) {
        at += 3;
    }
    code = at == count || count - at > 2 || strncmp(arguments[at], "--", 2) == 0
               ? usage()
               : run("header", arguments + at, count - at, &request);
    weivel_standard_memory_release(types);
    return code;
}

static int read_age(const char *word, caller_age *age) {
    *age = strcmp(word, "older") == 0 ? CALLER_OLDER : CALLER_NEWER;
    return *age == CALLER_OLDER || strcmp(word, "newer") == 0;
}

static int call_library(const subject *asked, const char *declaration, const char *calls, caller_age age,
                        const apart_streams *streams, written_text *why) {
    written_text told = {NULL, 0, 0, 0};
    calls_outcome outcome;
    int code;
    if (!has_text(declaration, asked, why) || !library_check(&asked->carried, why)) {
        return fail_on(streams->faults, why);
    }
    outcome = library_call(&asked->carried, calls, age, streams, &told);
    code = outcome == CALLS_AGREE ? LIBRARY_EXIT_DONE : LIBRARY_EXIT_REFUSED;
    if (outcome == CALLS_UNREADABLE) {
        written_put(why, "%s: %s", calls, told.bytes == NULL ? "" : told.bytes);
        why->failed |= told.failed;
        code = fail_on(streams->faults, why) == LIBRARY_EXIT_FAILED ? LIBRARY_EXIT_FAILED : LIBRARY_EXIT_USAGE;
    }
    written_release(&told);
    return code;
}

typedef struct call_request {
    char **arguments;
    size_t count;
    caller_age age;
    unsigned wait_seconds;
} call_request;

static int read_seconds(const char *word, unsigned *seconds) {
    char *end;
    unsigned long read = strtoul(word, &end, 10);
    *seconds = (unsigned)read;
    return word[0] >= '0' && word[0] <= '9' && *end == '\0' && read > 0 && read <= MOST_WAIT_SECONDS;
}

/** Takes the options before the declaration off the request. */
static int read_options(call_request *request) {
    while (request->count > 1 && strncmp(request->arguments[0], "--", 2) == 0) {
        const char *option = request->arguments[0];
        const char *value = request->arguments[1];
        if (strcmp(option, "--caller") == 0 ? !read_age(value, &request->age)
                                            : strcmp(option, "--wait") != 0 ||
                                                  !read_seconds(value, &request->wait_seconds)) {
            return 0;
        }
        request->arguments += 2;
        request->count -= 2;
    }
    return request->count == 2 || request->count == 3;
}

static int call_here(void *context, const apart_streams *streams) {
    const call_request *request = context;
    written_text why = {NULL, 0, 0, 0};
    subject asked;
    int code;
    memset(&asked, 0, sizeof asked);
    code = open_library(request->arguments[0], request->count == 3 ? request->arguments[1] : NULL, &asked, &why)
               ? call_library(&asked, request->arguments[0], request->arguments[request->count - 1], request->age,
                              streams, &why)
               : fail_on(streams->faults, &why);
    close_subject(&asked);
    written_release(&why);
    return code;
}

/** `arguments` are those after `call`: options, the declaration, the library when it is named, the file of calls. */
static int run_call(char **arguments, size_t count) {
    call_request request = {arguments, count, CALLER_TODAY, WAIT_SECONDS};
    if (!read_options(&request)) {
        return usage();
    }
    return run_apart(call_here, &request, request.wait_seconds, LIBRARY_EXIT_REFUSED);
}

static int is_command(const char *text) {
    return strcmp(text, "check") == 0 || strcmp(text, "layout") == 0 || strcmp(text, "text") == 0;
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
    } else if (count > 1 && strcmp(arguments[1], "header") == 0) {
        code = run_header(arguments + 2, count - 2);
    } else if (count < 3 || count > 4 || !is_command(arguments[1])) {
        code = usage();
    } else {
        code = run(arguments[1], arguments + 2, count - 2, NULL);
    }
    describe_arguments_release(arguments, count);
    return code;
}
