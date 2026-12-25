#include "program.h"

#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "carried.h"
#include "contract.h"
#include "files.h"
#include "output.h"
#include "platform.h"
#include "reader.h"
#include "source.h"

#define TEXT "--text"
#define JOIN "--join"
#define EMBED "--embed"
#define OFFSETS "--offsets"
#define TEXT_OF "--text-of"

static const char USAGE[] =
    "       weivel-describe --text <file> --contract <id> --definition <struct>\n"
    "                       --answered-by <function> | --provided-by-plugins | --made-at-run-time\n"
    "                       [--text-of <a text holding contracts it nests>]...\n"
    "                       [--status <type>] [--refusal <type>] [--value <type>] [--tree <type>] <header>...\n"
    "       weivel-describe --join <file> <text>...\n"
    "       weivel-describe --embed <file.c> <text> <function> [<export macro> <header defining it>]\n"
    "       weivel-describe --offsets <file.c> <text> <header>...\n";

typedef struct text_options {
    describe_contract_request request;
    describe_names names;
    const char *output;
    /** How often it was said where the table comes from. */
    size_t tables;
    /** The arguments that are no option: the headers of a contract, or the texts to join. */
    const char **files;
    size_t file_count;
    const char **texts;
    size_t text_count;
} text_options;

typedef struct value_slot {
    const char *flag;
    const char **slot;
} value_slot;

static int usage(const char *problem) {
    fprintf(stderr, "weivel-describe: %s\nusage:\n%s", problem, USAGE);
    return DESCRIBE_EXIT_USAGE;
}

static int is_option(const char *argument) {
    return strncmp(argument, "--", 2) == 0;
}

static int take_value(text_options *chosen, const char *flag, const char *value) {
    const value_slot slots[] = {{TEXT, &chosen->output},
                                {"--contract", &chosen->request.id},
                                {"--definition", &chosen->request.definition},
                                {"--answered-by", &chosen->request.answered_by},
                                {"--status", &chosen->names.status},
                                {"--refusal", &chosen->names.refusal},
                                {"--value", &chosen->names.value},
                                {"--tree", &chosen->names.tree}};
    size_t at;
    if (strcmp(flag, TEXT_OF) == 0) {
        chosen->texts[chosen->text_count++] = value;
        return 1;
    }
    for (at = 0; at < sizeof slots / sizeof slots[0]; at++) {
        if (strcmp(flag, slots[at].flag) == 0) {
            *slots[at].slot = value;
            if (slots[at].slot == &chosen->request.answered_by) {
                chosen->request.table = WEIVEL_STANDARD_CONTRACT_ANSWERED;
                chosen->tables++;
            }
            return 1;
        }
    }
    return 0;
}

static int take_table(text_options *chosen, const char *flag) {
    if (strcmp(flag, "--provided-by-plugins") == 0) {
        chosen->request.table = WEIVEL_STANDARD_CONTRACT_PROVIDED_BY_PLUGINS;
    } else if (strcmp(flag, "--made-at-run-time") == 0) {
        chosen->request.table = WEIVEL_STANDARD_CONTRACT_MADE_AT_RUN_TIME;
    } else {
        return 0;
    }
    chosen->tables++;
    return 1;
}

static int check_options(const text_options *chosen) {
    if (chosen->request.id == NULL || chosen->request.definition == NULL) {
        return usage("--contract and --definition are required");
    }
    if (chosen->tables != 1) {
        return usage("exactly one of --answered-by, --provided-by-plugins and --made-at-run-time is required");
    }
    return chosen->file_count > 0 ? DESCRIBE_EXIT_DESCRIBED : usage("no header was named");
}

static int read_options(text_options *chosen, char **arguments, size_t count) {
    size_t at;
    for (at = 1; at < count; at++) {
        if (!is_option(arguments[at])) {
            chosen->files[chosen->file_count++] = arguments[at];
        } else if (!take_table(chosen, arguments[at])) {
            if (at + 1 == count) {
                return usage("an option is missing its value");
            }
            if (!take_value(chosen, arguments[at], arguments[at + 1])) {
                return usage("an option is not one weivel-describe takes for a text");
            }
            at++;
        }
    }
    return check_options(chosen);
}

/* The texts read. */

static void release_texts(weivel_standard_contracts **texts, size_t count) {
    size_t at;
    for (at = 0; texts != NULL && at < count; at++) {
        weivel_standard_contracts_release(texts[at]);
    }
    weivel_standard_memory_release(texts);
}

/** Reads every text, or says which cannot be and answers NULL with the outcome in `*outcome`. */
static weivel_standard_contracts **read_texts(const char *const *paths, size_t count, describe_outcome *outcome,
                                              describe_refusal *refusal) {
    weivel_standard_contracts **texts = weivel_standard_memory_allocate_zeroed(count + 1, sizeof *texts);
    size_t at;
    *outcome = texts == NULL ? DESCRIBE_OUT_OF_MEMORY : DESCRIBE_DONE;
    for (at = 0; *outcome == DESCRIBE_DONE && at < count; at++) {
        written_text why = {NULL, 0, 0, 0};
        if (!carried_read_file(paths[at], &texts[at], &why)) {
            *outcome = why.failed ? DESCRIBE_OUT_OF_MEMORY : DESCRIBE_REFUSED;
            refusal->message = why.bytes;
            why.bytes = NULL;
        }
        written_release(&why);
    }
    if (*outcome != DESCRIBE_DONE) {
        release_texts(texts, count);
        return NULL;
    }
    return texts;
}

/** The definitions the texts hold as contracts, which the headers may name and must not describe again. */
static const char **name_elsewhere(text_options *chosen) {
    size_t room = 1;
    size_t text;
    size_t at;
    const char **named;
    for (text = 0; text < chosen->request.elsewhere_count; text++) {
        size_t count = 0;
        weivel_standard_contracts_all(chosen->request.elsewhere[text], &count);
        room += count;
    }
    named = weivel_standard_memory_allocate_zeroed(room, sizeof *named);
    for (text = 0; named != NULL && text < chosen->request.elsewhere_count; text++) {
        size_t count = 0;
        const weivel_standard_contract *all =
            weivel_standard_contracts_all(chosen->request.elsewhere[text], &count);
        for (at = 0; at < count; at++) {
            if (describe_is_elsewhere(&chosen->request, all[at].description->definition)) {
                named[chosen->names.elsewhere_count++] = all[at].description->definition;
            }
        }
    }
    chosen->names.elsewhere = named;
    return named;
}

/* The runs. */

static int end_run(describe_outcome outcome, describe_refusal *refusal, written_text *text, const char *output) {
    int code = outcome == DESCRIBE_DONE ? describe_put_output(output, text->bytes, text->length)
                                        : describe_finish(outcome, refusal, output);
    written_release(text);
    return code;
}

static int write_text(text_options *chosen) {
    describe_refusal refusal = {NULL, 0, NULL};
    written_text text = {NULL, 0, 0, 0};
    describe_outcome outcome;
    weivel_standard_contracts **texts = read_texts(chosen->texts, chosen->text_count, &outcome, &refusal);
    const char **named = NULL;
    describe_model model;
    if (texts != NULL) {
        chosen->request.elsewhere = (const weivel_standard_contracts *const *)texts;
        chosen->request.elsewhere_count = chosen->text_count;
        named = name_elsewhere(chosen);
        outcome = named == NULL ? DESCRIBE_OUT_OF_MEMORY
                                : describe_read(&model, chosen->files, chosen->file_count, &chosen->names, &refusal);
        if (outcome == DESCRIBE_DONE) {
            outcome = describe_contract(&model, &chosen->request, &text, &refusal);
            describe_model_release(&model);
        }
        weivel_standard_memory_release((void *)named);
        release_texts(texts, chosen->text_count);
    }
    return end_run(outcome, &refusal, &text, chosen->output);
}

static int join_texts(const char *output, const char *const *paths, size_t count) {
    describe_refusal refusal = {NULL, 0, NULL};
    written_text text = {NULL, 0, 0, 0};
    describe_outcome outcome;
    weivel_standard_contracts **texts = read_texts(paths, count, &outcome, &refusal);
    if (texts != NULL) {
        outcome = describe_join((const weivel_standard_contracts *const *)texts, count, &text, &refusal);
        release_texts(texts, count);
    }
    return end_run(outcome, &refusal, &text, output);
}

static int run_text(char **arguments, size_t count) {
    text_options chosen;
    int code;
    memset(&chosen, 0, sizeof chosen);
    chosen.names = describe_names_of_the_standard();
    chosen.files = weivel_standard_memory_allocate_zeroed(count, sizeof *chosen.files);
    chosen.texts = weivel_standard_memory_allocate_zeroed(count, sizeof *chosen.texts);
    if (chosen.files == NULL || chosen.texts == NULL) {
        code = describe_finish(DESCRIBE_OUT_OF_MEMORY, NULL, arguments[2]);
    } else {
        code = read_options(&chosen, arguments, count);
        code = code == DESCRIBE_EXIT_DESCRIBED ? write_text(&chosen) : code;
    }
    weivel_standard_memory_release((void *)chosen.files);
    weivel_standard_memory_release((void *)chosen.texts);
    return code;
}

/* A C library's sources. */

/** What a source is made of: one text and, after it, what the kind of source asks for. */
typedef struct source_request {
    const char *output;
    const char *text;
    const char *const *rest;
    size_t rest_count;
} source_request;

static int write_source(const char *output, written_text *source) {
    int code = source->failed ? describe_finish(DESCRIBE_OUT_OF_MEMORY, NULL, output)
                              : describe_put_output(output, source->bytes, source->length);
    written_release(source);
    return code;
}

/** @implNote The text is read as contracts first, so a source never carries one a host would refuse. */
static int embed(const source_request *request, const weivel_standard_contracts *contracts) {
    source_function function = {request->rest[0], NULL, NULL};
    written_text source = {NULL, 0, 0, 0};
    char *text = NULL;
    size_t length = 0;
    (void)contracts;
    if (weivel_standard_files_read(request->text, &text, &length) != WEIVEL_STANDARD_FILES_DONE) {
        return describe_finish(DESCRIBE_OUT_OF_MEMORY, NULL, request->output);
    }
    if (request->rest_count == 3) {
        function.export_macro = request->rest[1];
        function.include = request->rest[2];
    }
    source_embed(text, &function, &source);
    weivel_standard_memory_release(text);
    return write_source(request->output, &source);
}

static int offsets(const source_request *request, const weivel_standard_contracts *contracts) {
    written_text source = {NULL, 0, 0, 0};
    source_offsets(contracts, request->rest, request->rest_count, &source);
    return write_source(request->output, &source);
}

static int run_source(const source_request *request,
                      int (*write)(const source_request *request, const weivel_standard_contracts *contracts)) {
    describe_refusal refusal = {NULL, 0, NULL};
    describe_outcome outcome;
    weivel_standard_contracts **texts = read_texts(&request->text, 1, &outcome, &refusal);
    int code;
    if (texts == NULL) {
        return describe_finish(outcome, &refusal, request->output);
    }
    code = write(request, texts[0]);
    release_texts(texts, 1);
    return code;
}

static int run_embed(char **arguments, size_t count) {
    source_request request = {arguments[2], count > 3 ? arguments[3] : NULL, (const char *const *)arguments + 4,
                              count > 4 ? count - 4 : 0};
    if (request.rest_count != 1 && request.rest_count != 3) {
        return usage("a text and a function are required, and an export macro with the header defining it may follow");
    }
    return run_source(&request, embed);
}

static int run_offsets(char **arguments, size_t count) {
    source_request request = {arguments[2], count > 3 ? arguments[3] : NULL, (const char *const *)arguments + 4,
                              count > 4 ? count - 4 : 0};
    return request.rest_count == 0 ? usage("a text and a header are required") : run_source(&request, offsets);
}

int describe_program(char **arguments, size_t count) {
    if (count < 3 || is_option(arguments[2])) {
        return usage("no file to write was named");
    }
    if (strcmp(arguments[1], TEXT) == 0) {
        return run_text(arguments, count);
    }
    if (strcmp(arguments[1], EMBED) == 0) {
        return run_embed(arguments, count);
    }
    if (strcmp(arguments[1], OFFSETS) == 0) {
        return run_offsets(arguments, count);
    }
    if (strcmp(arguments[1], JOIN) != 0) {
        return usage("the first option says what to write");
    }
    return count > 3 ? join_texts(arguments[2], (const char *const *)arguments + 3, count - 3)
                     : usage("no text was named");
}
