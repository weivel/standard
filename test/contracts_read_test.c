#include <stdlib.h>

#include "check.h"
#include "contracts_support.h"

#define KEPT_TEXT "form-1.contracts"

/** The kept text with its line ends as LF, whatever the checkout made of them. */
static char *kept_text(void) {
    char *text = contracts_fixture(KEPT_TEXT);
    char *from;
    char *to = text;
    for (from = text; *from != '\0'; from++) {
        if (*from != '\r') {
            *to++ = *from;
        }
    }
    *to = '\0';
    return text;
}

static weivel_standard_contracts *read_or_say(const char *what, const char *text, size_t length) {
    weivel_standard_contracts *contracts = NULL;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    if (weivel_standard_read_contracts(text, length, &contracts, &refusal) != WEIVEL_STATUS_OK) {
        fprintf(stderr, "%s: %s\n", what, refusal.detail == NULL ? "no detail" : refusal.detail);
        check_failures++;
    }
    weivel_standard_refusal_release(&refusal);
    return contracts;
}

static void same_contracts(const char *what, const weivel_standard_contracts *one,
                           const weivel_standard_contracts *other) {
    size_t one_count = 0;
    size_t other_count = 0;
    const weivel_standard_contract *first = weivel_standard_contracts_all(one, &one_count);
    const weivel_standard_contract *second = weivel_standard_contracts_all(other, &other_count);
    size_t at;
    CHECK(one_count == other_count);
    for (at = 0; at < one_count && at < other_count; at++) {
        check_text(first[at].id, second[at].id, what);
        CHECK(first[at].table == second[at].table && first[at].revision == second[at].revision);
        CHECK(contracts_same_description(what, first[at].description, second[at].description));
    }
}

/* What a text says. */

static void reads_who_makes_each_table(const weivel_standard_contracts *kept) {
    size_t count = 0;
    const weivel_standard_contract *all = weivel_standard_contracts_all(kept, &count);
    CHECK(count == 3);
    if (count != 3) {
        return;
    }
    check_text(all[0].id, "example.words", "the first contract");
    CHECK(all[0].revision == 1 && all[0].table == WEIVEL_STANDARD_CONTRACT_ANSWERED);
    check_text(all[0].answered_by, "words_table", "its function");
    check_text(all[1].id, "example.published", "the second contract");
    CHECK(all[1].revision == 2 && all[1].table == WEIVEL_STANDARD_CONTRACT_PROVIDED_BY_PLUGINS);
    CHECK(all[1].answered_by == NULL);
    CHECK(all[2].table == WEIVEL_STANDARD_CONTRACT_MADE_AT_RUN_TIME && all[2].answered_by == NULL);
    CHECK(weivel_standard_contract_named(kept, "example.made") == &all[2]);
    CHECK(weivel_standard_contract_named(kept, "example.other") == NULL);
}

static void reads_a_nested_revision_from_its_origin(const weivel_standard_contracts *kept) {
    const weivel_standard_contract *words = weivel_standard_contract_named(kept, "example.words");
    const weivel_standard_description *description = words == NULL ? NULL : words->description;
    CHECK(description != NULL && description->revision == 1);
    CHECK(description != NULL && description->definition_count == 2);
    if (description == NULL || description->definition_count != 2) {
        return;
    }
    check_text(description->definitions[0]->definition, "words_watcher", "the definition reached first");
    CHECK(description->definitions[0]->revision == 0);
    check_text(description->definitions[1]->definition, "example_settings", "the definition reached second");
    CHECK(description->definitions[1]->revision == 3);
}

typedef struct words_word {
    const char *text;
    double weight;
} words_word;

typedef struct words_count {
    uint32_t size;
    uint64_t words;
    words_word longest;
    const words_word *every;
    size_t every_count;
    void *storage;
} words_count;

typedef struct words_definition {
    uint32_t size;
    void *context;
    void (*operations[7])(void);
} words_definition;

static const weivel_standard_described_type *type_named(const weivel_standard_description *description,
                                                        const char *name) {
    size_t at;
    for (at = 0; at < description->type_count; at++) {
        if (strcmp(description->types[at].name, name) == 0) {
            return &description->types[at];
        }
    }
    return NULL;
}

static void lays_out_first_shapes(const weivel_standard_contracts *kept) {
    const weivel_standard_description *words = weivel_standard_contract_named(kept, "example.words")->description;
    const weivel_standard_description *published =
        weivel_standard_contract_named(kept, "example.published")->description;
    const weivel_standard_described_type *count = type_named(words, "words_count");
    const weivel_standard_described_type *definition = type_named(words, "words_definition");
    const weivel_standard_described_type *word = type_named(words, "words_word");
    CHECK(count->size == sizeof(words_count) && count->first_shape == offsetof(words_count, storage));
    CHECK(count->members[1].offset == offsetof(words_count, words));
    CHECK(count->members[2].offset == offsetof(words_count, longest) && count->members[2].size == sizeof(words_word));
    CHECK(definition->size == sizeof(words_definition));
    CHECK(definition->first_shape == offsetof(words_definition, operations) + 6 * sizeof(void (*)(void)));
    CHECK(words->operations[6].offset == offsetof(words_definition, operations) + 6 * sizeof(void (*)(void)));
    CHECK(word->size == sizeof(words_word) && word->first_shape == word->size);
    CHECK(published->operation_count == 0 && published->types[0].size == offsetof(words_definition, operations));
    CHECK(published->types[0].first_shape == published->types[0].size);
}

/* Lines. */

static size_t line_ends_in(const char *text) {
    size_t count = 0;
    for (; *text != '\0'; text++) {
        count += *text == '\n';
    }
    return count;
}

/** The text with CRLF at every line end. */
static char *with_crlf(const char *text) {
    char *made = calloc(strlen(text) + line_ends_in(text) + 1, 1);
    char *to = made;
    for (; made != NULL && *text != '\0'; text++) {
        if (*text == '\n') {
            *to++ = '\r';
        }
        *to++ = *text;
    }
    return made;
}

static void reads_either_line_end(const char *text, const weivel_standard_contracts *kept) {
    char *crlf = with_crlf(text);
    weivel_standard_contracts *read = read_or_say("CRLF", crlf, strlen(crlf));
    same_contracts("CRLF", kept, read);
    weivel_standard_contracts_release(read);
    read = read_or_say("no last line end", text, strlen(text) - 1);
    same_contracts("no last line end", kept, read);
    weivel_standard_contracts_release(read);
    free(crlf);
}

static int is_refused(const char *text, size_t length) {
    weivel_standard_contracts *contracts = NULL;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    weivel_status status = weivel_standard_read_contracts(text, length, &contracts, &refusal);
    int refused = status == WEIVEL_STATUS_REFUSED && contracts == NULL && refusal.detail != NULL &&
                  strncmp(refusal.path, "line ", 5) == 0;
    weivel_standard_contracts_release(contracts);
    weivel_standard_refusal_release(&refusal);
    return refused;
}

static void refuses_with(const char *text, const char *said) {
    weivel_standard_contracts *contracts = NULL;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    CHECK(weivel_standard_read_contracts(text, strlen(text), &contracts, &refusal) == WEIVEL_STATUS_REFUSED);
    if (refusal.detail == NULL || strstr(refusal.detail, said) == NULL) {
        fprintf(stderr, "said \"%s\", and not \"%s\"\n", refusal.detail == NULL ? "" : refusal.detail, said);
        check_failures++;
    }
    weivel_standard_contracts_release(contracts);
    weivel_standard_refusal_release(&refusal);
}

/** A text is whole or refused: cut at each of its line ends, with that line end and without it. */
static void refuses_a_text_cut_at_any_line_end(const char *text) {
    size_t length = strlen(text);
    size_t at;
    for (at = 0; at + 1 < length; at++) {
        if (text[at] == '\n') {
            CHECK(is_refused(text, at));
            CHECK(is_refused(text, at + 1));
        }
    }
    CHECK(is_refused(text, 0));
}

/* Marked lines. */

/** The text with `added`, of `lines` lines, before the line at `at`, and the count in its last line raised. */
static char *with_lines_added(const char *text, size_t at, const char *added, size_t lines) {
    const char *last = strstr(text, "\nend ") + 1;
    size_t room = strlen(text) + strlen(added) + 16;
    char *made = calloc(room, 1);
    if (made != NULL) {
        snprintf(made, room, "%.*s%s%.*send %lu\n", (int)at, text, added, (int)((size_t)(last - text) - at), text + at,
                 (unsigned long)(line_ends_in(text) - 1 + lines));
    }
    return made;
}

static size_t depth_of(const char *line) {
    return strspn(line, " ") / 2;
}

/**
 * Puts a marked line with lines below it before every line of the text, at each depth it may stand at there: no deeper
 * than below the line before, and no shallower than what follows, which would then be passed over with it.
 */
static void passes_over_a_marked_line_anywhere(const char *text, const weivel_standard_contracts *kept) {
    static const char *const MARKED[] = {"? new\n  below it\n     anywhere below\n", "  ?\n    below it\n   and here\n",
                                         "    ? new  with  spaces \n      below it\n        ? and deeper\n"};
    size_t deepest = 0;
    size_t at = strcspn(text, "\n") + 1;
    size_t tried = 0;
    while (text[at] != '\0') {
        size_t depth;
        for (depth = depth_of(text + at); depth <= deepest && depth < 3; depth++) {
            char *marked = with_lines_added(text, at, MARKED[depth], 3);
            weivel_standard_contracts *read = read_or_say("a marked line", marked, strlen(marked));
            same_contracts("a marked line", kept, read);
            weivel_standard_contracts_release(read);
            free(marked);
            tried++;
        }
        deepest = depth_of(text + at) + 1;
        at += strcspn(text + at, "\n") + 1;
    }
    CHECK(tried > line_ends_in(text));
}

/* Refusals. */

/**
 * One edit of the kept text without its marked lines: `from`, which stands there, becomes `to`. `line` is the text of
 * the line the refusal must name after the edit: in its path, or in its detail when the check of the description
 * refuses, whose path is then `path`.
 */
typedef struct edit {
    const char *name;
    const char *from;
    const char *to;
    const char *line;
    const char *path;
    uint32_t code;
} edit;

#define INVALID WEIVEL_STANDARD_REFUSAL_INVALID_VALUE
#define TWICE WEIVEL_STANDARD_REFUSAL_DUPLICATE

static const edit EDITS[] = {
    {"a marked line at a depth of its own", "\n  blocks\n", "\n  blocks\n      ? new\n", "      ? new", NULL, INVALID},
    {"a marked line indented by three", "\n  blocks\n", "\n  blocks\n   ? new\n", "   ? new", NULL, INVALID},
    {"a mark that touches its word", "\n  blocks\n", "\n  blocks\n  ?new\n", "  ?new", NULL, INVALID},
    {"a marked word of the form after two blanks", "\n  blocks\n", "\n  blocks\n  ?  blocks\n", "  ?  blocks", NULL, INVALID},
    {"a marked line with a control character", "\n  blocks\n", "\n  blocks\n  ? a\tb\n", "  ? a\tb", NULL, INVALID},
    {"a control character below a marked line", "\n  blocks\n", "\n  blocks\n  ? new\n    a\tb\n", "    a\tb", NULL,
     INVALID},
    {"bytes that are no UTF-8 below a marked line", "\n  blocks\n", "\n  blocks\n  ? new\n    a\xFF\n", "    a\xFF",
     NULL, INVALID},
    {"an empty line below a marked line", "\n  blocks\n", "\n  blocks\n  ? new\n\n", "", NULL, INVALID},
    {"two contracts answered by one function", "\n  provided-by-plugins\n", "\n  answered-by words_table\n",
     "  answered-by words_table", NULL, TWICE},
    {"another first word", "weivel-contracts 1", "contracts 1", "contracts 1", NULL, INVALID},
    {"a newer form", "weivel-contracts 1", "weivel-contracts 2", "weivel-contracts 2", NULL, INVALID},
    {"form 0", "weivel-contracts 1", "weivel-contracts 0", "weivel-contracts 0", NULL, INVALID},
    {"a column more in the first line", "weivel-contracts 1", "weivel-contracts 1 x", "weivel-contracts 1 x", NULL,
     INVALID},
    {"a byte order mark", "weivel-contracts 1", "\xEF\xBB\xBFweivel-contracts 1", "\xEF\xBB\xBFweivel-contracts 1",
     NULL, INVALID},
    {"an unknown word", "\n  blocks\n", "\n  waits\n", "  waits", NULL, INVALID},
    {"an unknown word at the margin", "\nenum words_definition words_mode\n", "\nunion words_definition words_mode\n",
     "union words_definition words_mode", NULL, INVALID},
    {"an unknown kind", "member words u64", "member words u128", "  member words u128 none - - -", NULL, INVALID},
    {"no role", "parameter mode u32 input", "parameter mode u32 none", "  parameter mode u32 none none words_mode - -",
     NULL, INVALID},
    {"no return", "watch status", "watch none", "operation words_definition watch none", NULL, INVALID},
    {"no kind", "member words u64", "member words none", "  member words none none - - -", NULL, INVALID},
    {"an unknown role", "parameter mode u32 input", "parameter mode u32 output",
     "  parameter mode u32 output none words_mode - -", NULL, INVALID},
    {"an unknown element", "member every array struct", "member every array union",
     "  member every array union words_word every_count -", NULL, INVALID},
    {"an unknown return", "watch status", "watch number", "operation words_definition watch number", NULL, INVALID},
    {"a column too many", "member words u64 none - - -", "member words u64 none - - - -",
     "  member words u64 none - - - -", NULL, INVALID},
    {"a parameter with a column too many", "parameter watcher definition input none words_watcher - -",
     "parameter watcher definition input none words_watcher - - x",
     "  parameter watcher definition input none words_watcher - - x", NULL, INVALID},
    {"a column too few", "member words u64 none - - -", "member words u64 none - -", "  member words u64 none - -",
     NULL, INVALID},
    {"a column on a word that has none", "\n  blocks\n", "\n  blocks long\n", "  blocks long", NULL, INVALID},
    {"two spaces between columns", "member words u64", "member  words u64", "  member  words u64 none - - -", NULL,
     INVALID},
    {"a space at a line's end", "\n  blocks\n", "\n  blocks \n", "  blocks ", NULL, INVALID},
    {"a tab", "member words u64", "member\twords u64", "  member\twords u64 none - - -", NULL, INVALID},
    {"bytes that are no UTF-8", "copy text text", "copy text te\xFFt", "    copy text te\xFFt", NULL, INVALID},
    {"an empty line", "\ncontract example.made 1\n", "\n\ncontract example.made 1\n", "", NULL, INVALID},
    {"a line of spaces", "\ncontract example.made 1\n", "\n  \ncontract example.made 1\n", "  ", NULL, INVALID},
    {"an indentation of three", "\n  blocks\n", "\n   blocks\n", "   blocks", NULL, INVALID},
    {"a line below one it is too deep for", "\n  blocks\n", "\n  blocks\n      copy text text\n",
     "      copy text text", NULL, INVALID},
    {"a word at another depth", "\n  blocks\n", "\nblocks\n", "blocks", NULL, INVALID},
    {"a last line inside", "\n  blocks\n", "\n  blocks\nend 11\n", "operation words_definition stop status", NULL,
     INVALID},
    {"a contract before the last given twice", "\ncontract example.made 1\n", "\ncontract example.words 1\n",
     "contract example.words 1", NULL, TWICE},
    {"an id with a capital", "contract example.words 1", "contract Example.words 1", "contract Example.words 1", NULL,
     INVALID},
    {"revision 0", "contract example.words 1", "contract example.words 0", "contract example.words 0", NULL, INVALID},
    {"a revision with a leading zero", "contract example.words 1", "contract example.words 01",
     "contract example.words 01", NULL, INVALID},
    {"a revision past the greatest", "contract example.words 1", "contract example.words 4294967296",
     "contract example.words 4294967296", NULL, INVALID},
    {"no line of fact", "\n  answered-by words_table\n", "\n", "contract example.words 1", NULL, INVALID},
    {"two lines of fact", "\n  answered-by words_table\n", "\n  answered-by words_table\n  made-at-run-time\n",
     "  made-at-run-time", NULL, INVALID},
    {"one line of fact twice", "\n  provided-by-plugins\n", "\n  provided-by-plugins\n  provided-by-plugins\n",
     "  provided-by-plugins", NULL, INVALID},
    {"a function that is no name", "answered-by words_table", "answered-by words-table", "  answered-by words-table",
     NULL, INVALID},
    {"no function", "answered-by words_table", "answered-by -", "  answered-by -", NULL, INVALID},
    {"a contract without a definition",
     "definition example_published 0\nstruct example_published example_published sized 2\n"
     "  member size u32 none - - -\n  member context context none - - -\n",
     "", "contract example.made 1", NULL, INVALID},
    {"an origin of the contract's own definition", "definition example_published 0\n",
     "definition example_published 0\n  of example.words 1\n", "  of example.words 1", NULL, INVALID},
    {"an origin twice", "  of example.settings 3\n", "  of example.settings 3\n  of example.settings 3\n",
     "  of example.settings 3", NULL, INVALID},
    {"an origin of revision 0", "of example.settings 3", "of example.settings 0", "  of example.settings 0", NULL,
     INVALID},
    {"an operation twice", "operation words_definition stop status", "operation words_definition count status",
     "operation words_definition count status", NULL, TWICE},
    {"a parameter twice", "parameter mode u32", "parameter text u32", "  parameter text u32 input none words_mode - -",
     NULL, TWICE},
    {"a struct twice", "struct words_definition words_word unsized 0",
     "struct words_definition words_definition unsized 0",
     "struct words_definition words_definition unsized 0", NULL, TWICE},
    {"a member twice", "member fix text", "member detail text", "  member detail text none - - -", NULL, TWICE},
    {"an entry twice", "entry WORDS_PARTS 4294967295", "entry WORDS_WHOLE 1", "  entry WORDS_WHOLE 1", NULL, TWICE},
    {"an enum twice", "\nenum words_definition words_mode\n",
     "\nenum words_definition words_mode\n  entry A 1\nenum words_definition words_mode\n",
     "enum words_definition words_mode", NULL, TWICE},
    {"a definition twice", "definition example_settings 1\n  of example.settings 3\n",
     "definition words_watcher 0\ndefinition example_settings 1\n  of example.settings 3\n",
     "definition words_watcher 0", NULL, TWICE},
    {"a borrowing fact twice", "\n  borrows\n", "\n  borrows\n  borrows\n", "  borrows", NULL, INVALID},
    {"a blocking fact before a borrowing one", "\n  borrows\n", "\n  blocks\n  borrows\n", "  borrows", NULL, INVALID},
    {"a fact before a parameter", "\n  parameter watcher definition input none words_watcher - -\n  borrows\n",
     "\n  borrows\n  parameter watcher definition input none words_watcher - -\n",
     "  parameter watcher definition input none words_watcher - -", NULL, INVALID},
    {"a struct before an operation", "\noperation words_watcher see status\n",
     "\nstruct words_watcher other unsized 0\n  member a u32 none - - -\noperation words_watcher see status\n",
     "operation words_watcher see status", NULL, INVALID},
    {"an enum before a struct", "\nstruct words_watcher words_watcher sized 2\n",
     "\nenum words_watcher other\nstruct words_watcher words_watcher sized 2\n",
     "struct words_watcher words_watcher sized 2", NULL, INVALID},
    {"a part of another definition", "operation words_watcher see", "operation words_definition see",
     "operation words_definition see status", NULL, INVALID},
    {"an entry below a struct", "\n  member fix text none - - -\n", "\n  entry A 1\n", "  entry A 1", NULL, INVALID},
    {"a signed number", "entry WORDS_WHOLE 0", "entry WORDS_WHOLE -1", "  entry WORDS_WHOLE -1", NULL, INVALID},
    {"a name with a hyphen", "member words u64", "member every-word u64", "  member every-word u64 none - - -", NULL,
     INVALID},
    {"no name", "member words u64", "member - u64", "  member - u64 none - - -", NULL, INVALID},
    {"a path with an empty step", "copy text text", "copy text. text", "    copy text. text", NULL, INVALID},
    {"a sized struct called unsized", "struct words_definition words_count sized 5",
     "struct words_definition words_count unsized 0", "struct words_definition words_count unsized 0", NULL, INVALID},
    {"an unsized struct called sized", "struct words_definition words_word unsized 0",
     "struct words_definition words_word sized 1", "struct words_definition words_word sized 1", NULL, INVALID},
    {"a struct that is neither", "words_word unsized 0", "words_word packed 0",
     "struct words_definition words_word packed 0", NULL, INVALID},
    {"a first shape of an unsized struct", "words_word unsized 0", "words_word unsized 1",
     "struct words_definition words_word unsized 1", NULL, INVALID},
    {"a first shape past the members", "words_count sized 5", "words_count sized 7",
     "struct words_definition words_count sized 7", NULL, INVALID},
    {"a first shape of no member", "words_count sized 5", "words_count sized 0",
     "struct words_definition words_count sized 0", NULL, INVALID},
    {"a first shape past the operations", "definition words_definition 6", "definition words_definition 8",
     "definition words_definition 8", NULL, INVALID},
    {"operations in a first shape that ends before them", "struct words_definition words_definition sized 2",
     "struct words_definition words_definition sized 1", "definition words_definition 6", NULL, INVALID},
    {"a definition nothing reaches", "\ncontract example.published 2\n",
     "\ndefinition example_other 0\nstruct example_other example_other sized 2\n  member size u32 none - - -\n"
     "  member context context none - - -\ncontract example.published 2\n",
     "definition example_other 0", NULL, INVALID},
    {"nested definitions in another order", "\n  parameter watcher definition input none words_watcher - -\n",
     "\n  parameter config definition input none example_settings - -\n"
     "  parameter watcher definition input none words_watcher - -\n",
     "definition words_watcher 1", NULL, INVALID},
    {"a definition that nests itself", "\n  parameter word text input none - - -\n",
     "\n  parameter word definition input none words_watcher - -\n", "definition words_watcher 1", NULL, INVALID},
    {"a circle of two definitions", "\n  parameter word text input none - - -\n",
     "\n  parameter word definition input none words_definition - -\n", "definition words_definition 6", NULL, INVALID},
    {"a struct that holds itself", "member longest struct none words_word",
     "member longest struct none words_count", "definition words_definition 6", NULL, INVALID},
    {"a struct of no member", "\nenum words_definition words_mode\n",
     "\nstruct words_definition words_none unsized 0\nenum words_definition words_mode\n",
     "definition words_definition 6", NULL, INVALID},
    {"a definition no part describes", "input none words_watcher - -", "input none words_listener - -",
     "definition words_watcher 1", NULL, INVALID},
    {"a struct the description does not hold", "member every array struct words_word",
     "member every array struct words_other", "  member every array struct words_other every_count -", "types[2].members[3].type", INVALID},
    {"a count that is no size", "words_word every_count -", "words_word words -", "  member every array struct words_word words -", "types[2].members[3].count",
     INVALID},
    {"a release that is none", "struct words_settings - release_settings", "struct words_settings - count",
     "  parameter settings pointer answer struct words_settings - count",
     "operations[3].parameters[1].release", INVALID},
    {"an array of texts in a nested definition", "\n  parameter word text input none - - -\n",
     "\n  parameter word array input text - - -\n", "  parameter word array input text - - -",
     "definitions[0].operations[0].parameters[1].element", INVALID},
    {"a cancel that copies from nothing", "copy text text", "copy text nothing", "    copy text nothing",
     "cancels[0].copies[0].from", INVALID},
};

/** The text without its marked lines and what stands below them, its count made right. */
static char *without_marked_lines(const char *text) {
    char *made = calloc(strlen(text) + 16, 1);
    size_t passed_over = SIZE_MAX;
    size_t kept = 0;
    while (made != NULL && strncmp(text, "end ", 4) != 0) {
        size_t length = strcspn(text, "\n") + 1;
        size_t spaces = strspn(text, " ");
        if (passed_over == SIZE_MAX || spaces <= passed_over) {
            passed_over = text[spaces] == '?' ? spaces : SIZE_MAX;
            if (passed_over == SIZE_MAX) {
                memcpy(made + kept, text, length);
                kept += length;
            }
        }
        text += length;
    }
    if (made != NULL) {
        snprintf(made + kept, 16, "end %lu\n", (unsigned long)line_ends_in(made));
    }
    return made;
}

static size_t copy_text(char *to, const char *from, size_t length) {
    memcpy(to, from, length);
    return length;
}

/** The text edited, its last line counting the lines the edit left. */
static char *edited(const char *text, const edit *change) {
    const char *found = strstr(text, change->from);
    const char *last = strstr(text, "\nend ") + 1;
    char *made = calloc(strlen(text) + strlen(change->to) + 16, 1);
    size_t length = 0;
    if (found == NULL || made == NULL) {
        fprintf(stderr, "%s: the text holds no `%s`\n", change->name, change->from);
        check_failures++;
        return made;
    }
    length += copy_text(made, text, (size_t)(found - text));
    length += copy_text(made + length, change->to, strlen(change->to));
    found += strlen(change->from);
    length += copy_text(made + length, found, (size_t)(last - found));
    snprintf(made + length, 16, "end %lu\n", (unsigned long)line_ends_in(made));
    return made;
}

/** Whether the text's line numbered as in `path`, "line 12", is `expected`. */
static int names_the_line(const char *text, const char *path, const char *expected) {
    unsigned long number = strncmp(path, "line ", 5) == 0 ? strtoul(path + 5, NULL, 10) : 0;
    size_t length;
    if (number == 0) {
        return 0;
    }
    while (--number > 0) {
        text += strcspn(text, "\n");
        text += *text == '\n';
    }
    length = strcspn(text, "\n");
    return length == strlen(expected) && strncmp(text, expected, length) == 0;
}

static void refuses_an_edit(const char *text, const edit *change) {
    char *made = edited(text, change);
    weivel_standard_contracts *contracts = NULL;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    weivel_status status = weivel_standard_read_contracts(made, strlen(made), &contracts, &refusal);
    int is_right = status == WEIVEL_STATUS_REFUSED && contracts == NULL && refusal.code == change->code &&
                   refusal.path != NULL &&
                   names_the_line(made, change->path == NULL ? refusal.path : refusal.detail, change->line) &&
                   (change->path == NULL || strcmp(refusal.path, change->path) == 0);
    if (!is_right) {
        fprintf(stderr, "%s: status %d, code %u, path \"%s\": %s\n", change->name, (int)status, (unsigned)refusal.code,
                refusal.path == NULL ? "" : refusal.path, refusal.detail == NULL ? "" : refusal.detail);
        check_failures++;
    }
    weivel_standard_contracts_release(contracts);
    weivel_standard_refusal_release(&refusal);
    CHECK(weivel_standard_read_contracts(made, strlen(made), &contracts, NULL) == status && contracts == NULL);
    free(made);
}

static void refuses_every_edit(const char *text) {
    char *plain = without_marked_lines(text);
    size_t at;
    weivel_standard_contracts_release(read_or_say("the text without its marked lines", plain, strlen(plain)));
    for (at = 0; at < sizeof EDITS / sizeof EDITS[0]; at++) {
        refuses_an_edit(plain, &EDITS[at]);
    }
    free(plain);
}

/** The answer to a word a column does not know has to hold every word it does, but `none`. */
static void answers_an_unknown_word_with(const char *text, const char *from, const char *to, const char *words) {
    const edit change = {from, from, to, NULL, NULL, INVALID};
    char *plain = without_marked_lines(text);
    char *made = edited(plain, &change);
    weivel_standard_contracts *contracts = NULL;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    CHECK(weivel_standard_read_contracts(made, strlen(made), &contracts, &refusal) == WEIVEL_STATUS_REFUSED);
    if (refusal.fix == NULL || strstr(refusal.fix, words) == NULL) {
        fprintf(stderr, "answered \"%s\", and not with \"%s\"\n", refusal.fix == NULL ? "" : refusal.fix, words);
        check_failures++;
    }
    weivel_standard_refusal_release(&refusal);
    free(made);
    free(plain);
}

static void answers_every_unknown_word_with_the_words_of_its_column(const char *text) {
    answers_an_unknown_word_with(text, "member words u64", "member words u128",
                                 "write one of u32, u64, i64, f64, size, text, texts, bytes, struct, pointer, array, "
                                 "value, handle, context, storage, definition, description, described-definition in");
    answers_an_unknown_word_with(text, "parameter mode u32 input", "parameter mode u32 output",
                                 "write one of input, answer, refusal in");
    answers_an_unknown_word_with(text, "watch status", "watch number", "write one of status, nothing in");
    answers_an_unknown_word_with(text, "member every array struct", "member every array union",
                                 "write one of none, struct, value, u32, u64, i64, f64, size in");
}

/** A marked line may be passed over, so one that would say a thing of the form is a mistake an older reader hides. */
static void refuses_a_marked_word_of_the_form(const char *text) {
    static const char *const WORDS[] = {"contract",  "answered-by", "provided-by-plugins", "made-at-run-time",
                                        "definition", "of",          "operation",           "parameter",
                                        "borrows",   "blocks",      "cancels",             "copy",
                                        "struct",    "member",      "enum",                "entry",
                                        "end"};
    char *plain = without_marked_lines(text);
    size_t at;
    for (at = 0; at < sizeof WORDS / sizeof WORDS[0]; at++) {
        char lines[64];
        edit marked = {WORDS[at], "\n  blocks\n", lines, NULL, NULL, INVALID};
        char line[48];
        snprintf(line, sizeof line, "  ? %s extra", WORDS[at]);
        snprintf(lines, sizeof lines, "\n  blocks\n%s\n", line);
        marked.line = line;
        refuses_an_edit(plain, &marked);
        snprintf(line, sizeof line, "  ? %s", WORDS[at]);
        snprintf(lines, sizeof lines, "\n  blocks\n%s\n", line);
        refuses_an_edit(plain, &marked);
    }
    free(plain);
}

/** What stands after the last line, and a last line counting wrongly, which an edit's right count cannot show. */
static void refuses_a_wrong_end(const char *text) {
    static const char *const AFTER[] = {"\n", " \n", "x", "? new\n", "end 101\n"};
    size_t length = strlen(text);
    char *made = calloc(length + 16, 1);
    size_t at;
    for (at = 0; at < sizeof AFTER / sizeof AFTER[0]; at++) {
        snprintf(made, length + 16, "%s%s", text, AFTER[at]);
        CHECK(is_refused(made, strlen(made)));
    }
    snprintf(made, length + 16, "%s", text);
    made[length - 2] = made[length - 2] == '9' ? '8' : (char)(made[length - 2] + 1);
    CHECK(is_refused(made, length));
    CHECK(is_refused(text, length + 1));
    free(made);
}

/* Limits. */

/** A contract of `depth` definitions, each nesting the next, and the last none. */
static char *a_chain_of(unsigned depth) {
    size_t room = 256 + (size_t)depth * 320;
    char *text = calloc(room, 1);
    size_t length = (size_t)snprintf(text, room, "weivel-contracts 1\ncontract a.b 1\n  provided-by-plugins\n");
    unsigned at;
    for (at = 0; at < depth; at++) {
        length += (size_t)snprintf(text + length, room - length,
                                   "definition d%u 1\noperation d%u go status\n"
                                   "  parameter context context input none - - -\n",
                                   at, at);
        if (at + 1 < depth) {
            length += (size_t)snprintf(text + length, room - length, "  parameter next definition input none d%u - -\n",
                                       at + 1);
        }
        length += (size_t)snprintf(text + length, room - length,
                                   "struct d%u d%u sized 2\n  member size u32 none - - -\n"
                                   "  member context context none - - -\n",
                                   at, at);
    }
    snprintf(text + length, room - length, "end %lu\n", (unsigned long)line_ends_in(text));
    return text;
}

static void nests_as_deep_as_a_description_may(void) {
    char *deepest = a_chain_of(WEIVEL_STANDARD_DESCRIPTION_DEPTH_LIMIT + 1);
    char *too_deep = a_chain_of(WEIVEL_STANDARD_DESCRIPTION_DEPTH_LIMIT + 2);
    weivel_standard_contracts_release(read_or_say("the deepest nesting", deepest, strlen(deepest)));
    refuses_with(too_deep, "too deep");
    free(deepest);
    free(too_deep);
}

/** A contract whose definition has `count` structs beside its own. */
static char *structs_of(unsigned count) {
    size_t room = 512 + (size_t)count * 80;
    char *text = calloc(room, 1);
    size_t length = (size_t)snprintf(text, room,
                                     "weivel-contracts 1\ncontract a.b 1\n  provided-by-plugins\ndefinition a 0\n"
                                     "struct a a sized 2\n  member size u32 none - - -\n"
                                     "  member context context none - - -\n");
    unsigned at;
    for (at = 0; at < count; at++) {
        length += (size_t)snprintf(text + length, room - length,
                                   "struct a s%u unsized 0\n  member next u32 none - - -\n", at);
    }
    snprintf(text + length, room - length, "end %lu\n", (unsigned long)line_ends_in(text));
    return text;
}

static void holds_as_many_structs_as_it_may(void) {
    char *most = structs_of(WEIVEL_STANDARD_CONTRACT_STRUCT_LIMIT - 1);
    char *too_many = structs_of(WEIVEL_STANDARD_CONTRACT_STRUCT_LIMIT);
    weivel_standard_contracts_release(read_or_say("the most structs", most, strlen(most)));
    refuses_with(too_many, "more structs");
    free(most);
    free(too_many);
}

#define LEVELS 7u
#define WIDTH 4u

/** Appends the definition numbered `at` of `level`, which takes every definition of the next level. */
static size_t append_level(char *text, size_t room, size_t length, unsigned level, unsigned at) {
    unsigned next;
    length += (size_t)snprintf(text + length, room - length,
                               "definition l%u_%u 1\noperation l%u_%u go status\n"
                               "  parameter context context input none - - -\n",
                               level, at, level, at);
    for (next = 0; level + 1 < LEVELS && next < WIDTH; next++) {
        length += (size_t)snprintf(text + length, room - length, "  parameter n%u definition input none l%u_%u - -\n",
                                   next, level + 1, next);
    }
    return length + (size_t)snprintf(text + length, room - length,
                                     "struct l%u_%u l%u_%u sized 2\n  member size u32 none - - -\n"
                                     "  member context context none - - -\n",
                                     level, at, level, at);
}

/**
 * Few lines that come to very many once each definition is followed into every one it nests, which a check without a
 * bound would do. In the order a walk reaches them: the first of each level down, then the others from the deepest up.
 */
static void bounds_what_nested_definitions_come_to(void) {
    size_t room = 64 * 1024;
    char *text = calloc(room, 1);
    size_t length = (size_t)snprintf(text, room, "weivel-contracts 1\ncontract a.b 1\n  provided-by-plugins\n");
    unsigned level;
    unsigned at;
    for (level = 0; level < LEVELS; level++) {
        length = append_level(text, room, length, level, 0);
    }
    for (level = LEVELS; level-- > 1;) {
        for (at = 1; at < WIDTH; at++) {
            length = append_level(text, room, length, level, at);
        }
    }
    snprintf(text + length, room - length, "end %lu\n", (unsigned long)line_ends_in(text));
    refuses_with(text, "too many lines");
    free(text);
}

static char *contracts_of(unsigned count) {
    size_t room = 64 + (size_t)count * 200;
    char *text = calloc(room, 1);
    size_t length = (size_t)snprintf(text, room, "weivel-contracts 1\n");
    unsigned at;
    for (at = 0; at < count; at++) {
        length += (size_t)snprintf(text + length, room - length,
                                   "contract a.b%u 1\n  provided-by-plugins\ndefinition a 0\nstruct a a sized 2\n"
                                   "  member size u32 none - - -\n  member context context none - - -\n",
                                   at);
    }
    snprintf(text + length, room - length, "end %lu\n", (unsigned long)line_ends_in(text));
    return text;
}

static void holds_as_many_contracts_as_it_may(void) {
    char *most = contracts_of(WEIVEL_STANDARD_CONTRACT_LIMIT);
    char *too_many = contracts_of(WEIVEL_STANDARD_CONTRACT_LIMIT + 1);
    weivel_standard_contracts_release(read_or_say("the most contracts", most, strlen(most)));
    refuses_with(too_many, "more contracts");
    free(most);
    free(too_many);
}

static void refuses_a_text_of_no_contract(void) {
    refuses_with("weivel-contracts 1\nend 1\n", "holds no contract");
    refuses_with("weivel-contracts 1\ndefinition a 0\nend 2\n", "`definition` where the form has no place");
    refuses_with("weivel-contracts 1\ncontract a.b 1\n  provided-by-plugins\nend 3\n", "without its definition");
}

/* The call and the count. */

static void refuses_a_call_without_a_text(void) {
    weivel_standard_contracts *contracts = NULL;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    size_t count = 1;
    CHECK(weivel_standard_read_contracts(NULL, 0, &contracts, &refusal) == WEIVEL_STATUS_MALFORMED);
    CHECK(refusal.code == WEIVEL_STANDARD_REFUSAL_MALFORMED_CALL);
    CHECK(weivel_standard_read_contracts("", 0, &contracts, &refusal) == WEIVEL_STATUS_MALFORMED);
    weivel_standard_refusal_release(&refusal);
    CHECK(weivel_standard_read_contracts("", 0, NULL, &refusal) == WEIVEL_STATUS_MALFORMED);
    weivel_standard_refusal_release(&refusal);
    weivel_standard_contracts_release(NULL);
    CHECK(weivel_standard_contract_named(NULL, "a") == NULL);
    CHECK(weivel_standard_contracts_all(NULL, &count) == NULL && count == 0);
}

static void outlives_its_text(void) {
    char *text = kept_text();
    size_t length = strlen(text);
    weivel_standard_contracts *contracts = read_or_say("the kept text", text, length);
    const weivel_standard_contract *words;
    memset(text, 'x', length);
    free(text);
    words = weivel_standard_contract_named(contracts, "example.words");
    CHECK(words != NULL && weivel_standard_description_check(words->description, NULL) == WEIVEL_STATUS_OK);
    weivel_standard_contracts_release(contracts);
}

int main(void) {
    char *text = kept_text();
    weivel_standard_contracts *kept = read_or_say("the kept text", text, strlen(text));
    if (kept != NULL) {
        reads_who_makes_each_table(kept);
        reads_a_nested_revision_from_its_origin(kept);
        lays_out_first_shapes(kept);
        reads_either_line_end(text, kept);
        passes_over_a_marked_line_anywhere(text, kept);
    }
    refuses_a_text_cut_at_any_line_end(text);
    refuses_every_edit(text);
    answers_every_unknown_word_with_the_words_of_its_column(text);
    refuses_a_marked_word_of_the_form(text);
    refuses_a_wrong_end(text);
    nests_as_deep_as_a_description_may();
    holds_as_many_structs_as_it_may();
    bounds_what_nested_definitions_come_to();
    holds_as_many_contracts_as_it_may();
    refuses_a_text_of_no_contract();
    refuses_a_call_without_a_text();
    outlives_its_text();
    weivel_standard_contracts_release(kept);
    free(text);
    return check_summary("contracts_read_test");
}
