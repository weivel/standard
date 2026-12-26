/**
 * Who hears of a fault in a description hears it in the words of what was written: a text in the words of its form,
 * a struct filled in C in the struct's.
 */
#include <ctype.h>
#include <stdlib.h>

#include "check.h"
#include "contract_words.h"
#include "contracts_support.h"
#include "description_faults.h"

/** A text that holds every part a fault can be in, its last line left out. */
static const char TEXT[] = "weivel-contracts 1\n"
                           "contract a.b 1\n"
                           "  provided-by-plugins\n"
                           "definition a 0\n"
                           "operation a start status\n"
                           "  parameter context context input none - - -\n"
                           "  parameter words array input struct word count -\n"
                           "  parameter count size input none - - -\n"
                           "  parameter mode u32 input none mode - -\n"
                           "  parameter name text input none - - -\n"
                           "  parameter place pointer input struct spot - -\n"
                           "  parameter made handle answer none thing - free_thing\n"
                           "  parameter refusal pointer refusal struct failed - free_failed\n"
                           "  blocks\n"
                           "operation a stop status\n"
                           "  parameter context context input none - - -\n"
                           "  parameter called text input none - - -\n"
                           "  parameter at pointer input struct spot - -\n"
                           "  cancels start\n"
                           "    copy called name\n"
                           "    copy at.number place.number\n"
                           "operation a listen status\n"
                           "  parameter context context input none - - -\n"
                           "  parameter heard definition input none ear - -\n"
                           "  borrows\n"
                           "operation a free_thing nothing\n"
                           "  parameter context context input none - - -\n"
                           "  parameter thing handle input none thing - free_thing\n"
                           "operation a free_failed nothing\n"
                           "  parameter context context input none - - -\n"
                           "  parameter failed pointer refusal struct failed - -\n"
                           "struct a a sized 2\n"
                           "  member size u32 none - - -\n"
                           "  member context context none - - -\n"
                           "struct a word unsized 0\n"
                           "  member text text none - - -\n"
                           "  member weight f64 none - - -\n"
                           "struct a spot unsized 0\n"
                           "  member number u32 none - - -\n"
                           "struct a failed sized 3\n"
                           "  member size u32 none - - -\n"
                           "  member detail text none - - -\n"
                           "  member fix text none - - -\n"
                           "struct a held unsized 0\n"
                           "  member made described-definition none about - -\n"
                           "  member about description none - - -\n"
                           "  member items array u32 - item_count -\n"
                           "  member item_count size none - - -\n"
                           "enum a mode\n"
                           "  entry ONE 1\n"
                           "definition ear 0\n"
                           "operation ear hear status\n"
                           "  parameter context context input none - - -\n"
                           "  parameter word text input none - - -\n"
                           "struct ear ear sized 2\n"
                           "  member size u32 none - - -\n"
                           "  member context context none - - -\n";

/* No word of C. */

static int is_word_character(char character) {
    return isalnum((unsigned char)character) || character == '_';
}

/** Where `word` stands in `text` with no letter, digit or underscore beside it, or NULL. */
static const char *find_word(const char *text, const char *word) {
    size_t length = strlen(word);
    const char *at = text;
    while ((at = strstr(at, word)) != NULL) {
        if ((at == text || !is_word_character(at[-1])) && !is_word_character(at[length])) {
            return at;
        }
        at++;
    }
    return NULL;
}

/** Whether the answer has one of `words` as `weivel/description.h` spells it, in capitals. */
static int holds_a_number_of_the_header(const char *answer, const char *const *words, size_t count) {
    size_t at;
    for (at = 0; at < count; at++) {
        char spelled[32] = "";
        size_t letter;
        for (letter = 0; words[at][letter] != '\0' && letter + 1 < sizeof spelled; letter++) {
            spelled[letter] = words[at][letter] == '-' ? '_' : (char)toupper((unsigned char)words[at][letter]);
        }
        if (find_word(answer, spelled) != NULL) {
            return 1;
        }
    }
    return 0;
}

static int holds_a_word_of_c(const char *answer) {
    static const char *const WORDS[] = {"NULL",     "sizeof",   "offsetof", "size_t", "uint32_t", "uint64_t", "int64_t",
                                        "double",   "char",     "void",     "const",  "typedef",  "header",   "C",
                                        "compiled", "compiler", "declare",  "TEXTs",  "POINTERs", "VALUEs"};
    static const char *const PIECES[] = {"weivel/", "WEIVEL_", "weivel_standard_described", "function pointer", "["};
    size_t at;
    for (at = 0; at < sizeof WORDS / sizeof WORDS[0]; at++) {
        if (find_word(answer, WORDS[at]) != NULL) {
            return 1;
        }
    }
    for (at = 0; at < sizeof PIECES / sizeof PIECES[0]; at++) {
        if (strstr(answer, PIECES[at]) != NULL) {
            return 1;
        }
    }
    return holds_a_number_of_the_header(answer, weivel_standard_kind_words, WEIVEL_STANDARD_DESCRIBED_LAST + 1) ||
           holds_a_number_of_the_header(answer, weivel_standard_role_words, WEIVEL_STANDARD_DESCRIBED_ROLE_LAST + 1) ||
           holds_a_number_of_the_header(answer, weivel_standard_return_words,
                                        WEIVEL_STANDARD_DESCRIBED_RETURN_LAST + 1);
}

static void holds_no_word_of_c(const char *what, const weivel_standard_refusal *refusal) {
    if (refusal->detail == NULL || refusal->fix == NULL || holds_a_word_of_c(refusal->detail) ||
        holds_a_word_of_c(refusal->fix)) {
        fprintf(stderr, "%s: a word of C in \"%s\": \"%s\"\n", what,
                refusal->detail == NULL ? "" : refusal->detail, refusal->fix == NULL ? "" : refusal->fix);
        check_failures++;
    }
}

static void knows_a_word_of_c(void) {
    CHECK(holds_a_word_of_c("set types[0].name") && holds_a_word_of_c("set it to NULL") &&
          holds_a_word_of_c("a POINTER of it") && holds_a_word_of_c("as DESCRIBED_DEFINITION") &&
          holds_a_word_of_c("the size_t that counts it"));
    CHECK(!holds_a_word_of_c("the pointer to the struct, NULLABLE, of kind `size`"));
}

/* Each fault. */

/** An edit of the text: the first `from` becomes `to`. The answer names `place`, where `fault` is what is wrong. */
typedef struct faulty_text {
    const char *from;
    const char *to;
    const char *place;
    description_fault fault;
} faulty_text;

#define LISTEN "operation a listen status\n"
#define CONTEXT "  parameter context context input none - - -\n"
#define NAME "name text input none - - -"
#define MADE "made handle answer none thing - free_thing"
#define THING "  parameter thing handle input none thing - free_thing\n"

static const faulty_text FAULTY[] = {
    {"struct word count", "struct - count", "the type of the parameter `words`", FAULT_TYPE_MISSING},
    {"struct word count", "struct word -", "the count of the parameter `words`", FAULT_COUNT_MISSING},
    {MADE, "made handle answer none thing - -", "the release of the parameter `made`", FAULT_RELEASE_MISSING},
    {"place pointer input struct", "place pointer input u32", "the element of the parameter `place`",
     FAULT_POINTER_ELEMENT},
    {"items array u32", "items array text", "the element of the member `items`", FAULT_ARRAY_ELEMENT},
    {"none about", "none abuot", "the type of the member `made`", FAULT_DESCRIPTION_NOT_BESIDE},
    {"none about", "none item_count", "the type of the member `made`", FAULT_DESCRIPTION_OF_OTHER_KIND},
    {"struct word count", "struct wrod count", "the type of the parameter `words`", FAULT_STRUCT_UNKNOWN},
    {"none mode", "none mood", "the type of the parameter `mode`", FAULT_ENUM_UNKNOWN},
    {"none ear - -\n", "none ear - -\n  parameter other definition input none eye - -\n",
     "the type of the parameter `other`", FAULT_DEFINITION_UNKNOWN},
    {"- item_count", "- items_count", "the count of the member `items`", FAULT_COUNT_NOT_BESIDE},
    {"struct word count", "struct word mode", "the count of the parameter `words`", FAULT_COUNT_OF_OTHER_KIND},
    {MADE, "made handle answer none thing - free", "the release of the parameter `made`", FAULT_RELEASE_UNKNOWN},
    {"  member about", "  member second described-definition none about - -\n  member about",
     "the type of the member `second`", FAULT_DESCRIPTION_NAMED_TWICE},
    {NAME, "name description input none - - -", "the kind of the parameter `name`", FAULT_MEMBER_KIND_ON_PARAMETER},
    {NAME, "name value input none - - -", "the kind of the parameter `name`", FAULT_VALUE_ON_INPUT},
    {NAME, "name text input struct - - -", "the element of the parameter `name`", FAULT_ELEMENT_UNUSED},
    {NAME, "name text input none word - -", "the type of the parameter `name`", FAULT_TYPE_UNUSED},
    {"weight f64 none - - -", "weight f64 none - text -", "the count of the member `weight`", FAULT_COUNT_UNUSED},
    {"none ear - -", "none ear - free_thing", "the release of the parameter `heard`", FAULT_DEFINITION_RELEASED},
    {NAME, "name text input none - - free_thing", "the release of the parameter `name`", FAULT_RELEASE_UNUSED},
    {MADE, "made handle answer none thing - stop", "the release of the parameter `made`",
     FAULT_RELEASE_ANSWERS_STATUS},
    {"number u32", "number context", "the kind of the member `number`", FAULT_CONTEXT_OUTSIDE_DEFINITION},
    {"struct a word", "  member other context none - - -\nstruct a word", "the kind of the member `other`",
     FAULT_SECOND_CONTEXT},
    {"struct a a sized 2", "struct a a sized 1", "the member `context`", FAULT_CONTEXT_PAST_FIRST_SHAPE},
    {"struct a a sized 2\n  member size u32 none - - -\n", "struct a a unsized 0\n", "the member `context`",
     FAULT_DEFINITION_WITHOUT_SIZE},
    {"struct a a sized 2\n  member size u32 none - - -", "struct a a unsized 0\n  member size u64 none - - -",
     "the member `size`", FAULT_SIZE_OF_OTHER_KIND},
    {"operation a listen", "operation a context", "the operation `context`", FAULT_OPERATION_NAMED_AS_MEMBER},
    {NAME, "name struct input none word - -", "the kind of the parameter `name`", FAULT_INPUT_KIND},
    {MADE, "made storage answer none - - -", "the kind of the parameter `made`", FAULT_ANSWER_KIND},
    {MADE, "made pointer answer value - - free_thing", "the element of the parameter `made`",
     FAULT_ANSWER_POINTER_ELEMENT},
    {"refusal pointer refusal struct failed - free_failed", "refusal text refusal none - - -",
     "the kind of the parameter `refusal`", FAULT_REFUSAL_FORM},
    {MADE, "made u32 answer none - - free_thing", "the release of the parameter `made`",
     FAULT_RELEASE_OF_NOTHING_OWNED},
    {"member detail", "member details", "the type of the parameter `refusal`", FAULT_REFUSAL_WITHOUT_DETAIL},
    {"member fix", "member fixes", "the type of the parameter `refusal`", FAULT_REFUSAL_WITHOUT_FIX},
    {NAME, "name context input none - - -", "the kind of the parameter `name`", FAULT_CONTEXT_NOT_FIRST},
    {"context context input", "context context answer", "the role of the parameter `context`", FAULT_CONTEXT_ROLE},
    {"context context input", "context context refusal", "the role of the parameter `context`", FAULT_CONTEXT_ROLE},
    {"context context input", "context u32 input", "the kind of the parameter `context`",
     FAULT_CONTEXT_OF_OTHER_KIND},
    {LISTEN, "operation a idle status\n" LISTEN, "the operation `idle`", FAULT_NO_PARAMETER},
    {LISTEN, "operation a idle status\n  parameter word text input none - - -\n" LISTEN,
     "the kind of the parameter `word`", FAULT_FIRST_IS_NO_CONTEXT},
    {"  blocks\n", "  parameter late u32 input none - - -\n  blocks\n", "the role of the parameter `refusal`",
     FAULT_REFUSAL_NOT_LAST},
    {LISTEN, "operation a idle nothing\n" CONTEXT LISTEN, "the operation `idle`", FAULT_RELEASE_PARAMETERS},
    {LISTEN, "operation a idle nothing\n" CONTEXT "  parameter given definition input none ear - -\n" LISTEN,
     "the kind of the parameter `given`", FAULT_RELEASE_TAKES_DEFINITION},
    {"cancels start", "cancels begin", "the line `cancels begin`", FAULT_OPERATION_UNKNOWN},
    {THING, THING "  blocks\n", "the line `blocks`", FAULT_BLOCKING_RELEASE},
    {THING, THING "  borrows\n", "the line `borrows`", FAULT_BORROWING_RELEASE},
    {LISTEN, "operation a idle status\n" CONTEXT "  borrows\n" LISTEN, "the line `borrows`", FAULT_BORROWS_NOTHING},
    {"  member fix text none - - -\n", "  member fix text none - - -\n  member ear definition none ear - -\n",
     "the type of the parameter `refusal`", FAULT_REFUSAL_REACHES_DEFINITION},
    {"called text input none - - -", "called texts input none - length -\n  parameter length size input none - - -",
     "the line `cancels start`", FAULT_INPUT_NOT_COPIABLE},
    {"  cancels start\n", "  parameter also pointer input struct spot - -\n  cancels start\n",
     "the type of the parameter `also`", FAULT_INPUT_REACHED_TWICE},
    {THING, THING "  cancels listen\n", "the line `cancels listen`", FAULT_CANCELLING_RELEASE},
    {"  cancels start\n", "  blocks\n  cancels start\n", "the line `cancels start`", FAULT_CANCELLING_BLOCKS},
    {"cancels start", "cancels free_thing", "the line `cancels free_thing`", FAULT_CANCELLED_RELEASE},
    {"cancels start", "cancels stop", "the line `cancels stop`", FAULT_CANCELS_ITSELF},
    {LISTEN, "operation a idle status\n" CONTEXT "  cancels start\n" LISTEN, "the line `cancels start`",
     FAULT_CANCELLED_TWICE},
    {"copy called name", "copy caled name", "the path `caled`", FAULT_FILLS_NOTHING},
    {"copy at.number", "copy called name\n    copy at.number", "the path `called`", FAULT_FILLED_TWICE},
    {"copy called name", "copy called nmae", "the path `nmae`", FAULT_COPIES_NOTHING},
    {"copy called name", "copy called mode", "the path `mode`", FAULT_COPIES_OTHER_KIND},
    {"    copy called name\n", "", "the line `cancels start`", FAULT_LEFT_UNCOPIED},
    {"struct a a sized 2\n  member size u32 none - - -\n  member context context none - - -\n", "",
     "the definition `a`", FAULT_DEFINITION_WITHOUT_STRUCT},
};

/** How deep the structs lie an input leads through one behind the other: one more than a cancel copies. */
#define TOO_DEEP (WEIVEL_STANDARD_DESCRIPTION_CANCEL_DEPTH_LIMIT + 1)

static built_text edited(const char *from, const char *to) {
    const char *found = strstr(TEXT, from);
    built_text made = built_begin("");
    CHECK(found != NULL);
    if (found != NULL) {
        built_add(&made, "%.*s%s%s", (int)(found - TEXT), TEXT, to, found + strlen(from));
    }
    built_end(&made);
    return made;
}

/** Whether the line `detail` begins with the number of holds what `place` quotes. */
static int names_a_line_with(const char *text, const char *detail, const char *place) {
    const char *quoted = strchr(place, '`') + 1;
    size_t length = strcspn(quoted, "`");
    unsigned long number = strncmp(detail, "line ", 5) == 0 ? strtoul(detail + 5, NULL, 10) : 0;
    const char *end;
    const char *at;
    if (number == 0) {
        return 0;
    }
    while (--number > 0) {
        text = strchr(text, '\n') + 1;
    }
    end = strchr(text, '\n');
    for (at = text; at + length <= end; at++) {
        if (strncmp(at, quoted, length) == 0) {
            return 1;
        }
    }
    return 0;
}

static void is_told(const built_text *text, const char *place, description_fault fault) {
    const described_fault *told = description_fault_told(fault);
    weivel_standard_contracts *contracts = NULL;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    char detail[1024];
    char fix[1024];
    const char *said;
    if (told->in_a_text.detail == NULL || told->in_a_text.fix == NULL) {
        fprintf(stderr, "%s: the fault has no words for a text\n", place);
        check_failures++;
        return;
    }
    snprintf(detail, sizeof detail, told->in_a_text.detail, place);
    snprintf(fix, sizeof fix, told->in_a_text.fix, place);
    CHECK(weivel_standard_read_contracts(text->bytes, text->length, &contracts, &refusal) == WEIVEL_STATUS_REFUSED);
    CHECK(contracts == NULL && refusal.code == told->code);
    CHECK(refusal.path != NULL && strncmp(refusal.path, "line ", 5) != 0);
    said = refusal.detail == NULL ? NULL : strstr(refusal.detail, "in the contract `a.b`: ");
    check_text(said == NULL ? refusal.detail : said + strlen("in the contract `a.b`: "), detail, place);
    check_text(refusal.fix, fix, place);
    CHECK(refusal.detail != NULL && names_a_line_with(text->bytes, refusal.detail, place));
    holds_no_word_of_c(place, &refusal);
    weivel_standard_refusal_release(&refusal);
}

static void tells_a_struct_too_deep(void) {
    built_text structs = built_begin("");
    built_text text;
    char last[64];
    unsigned at;
    for (at = 0; at < TOO_DEEP; at++) {
        built_add(&structs, "struct a s%u unsized 0\n  member next%u ", at, at);
        built_add(&structs, at + 1 < TOO_DEEP ? "pointer struct s%u - -\n" : "u32 none - - -\n", at + 1);
    }
    built_add(&structs, "struct a spot unsized 0\n  member below pointer struct s0 - -\n");
    text = edited("struct a spot unsized 0\n", structs.bytes);
    snprintf(last, sizeof last, "the type of the member `next%u`", TOO_DEEP - 3);
    is_told(&text, last, FAULT_INPUT_TOO_DEEP);
    built_release(&text);
    built_release(&structs);
}

static void tells_every_fault_in_the_words_of_the_text(void) {
    int is_met[DESCRIPTION_FAULT_COUNT] = {0};
    built_text whole = edited("", "");
    weivel_standard_contracts *contracts = NULL;
    size_t at;
    CHECK(weivel_standard_read_contracts(whole.bytes, whole.length, &contracts, NULL) == WEIVEL_STATUS_OK);
    weivel_standard_contracts_release(contracts);
    built_release(&whole);
    for (at = 0; at < sizeof FAULTY / sizeof FAULTY[0]; at++) {
        built_text text = edited(FAULTY[at].from, FAULTY[at].to);
        is_told(&text, FAULTY[at].place, FAULTY[at].fault);
        is_met[FAULTY[at].fault] = 1;
        built_release(&text);
    }
    tells_a_struct_too_deep();
    is_met[FAULT_INPUT_TOO_DEEP] = 1;
    for (at = 0; at < DESCRIPTION_FAULT_COUNT; at++) {
        if (!is_met[at] && description_fault_told((description_fault)at)->in_a_text.detail != NULL) {
            fprintf(stderr, "no text has the fault \"%s\"\n",
                    description_fault_told((description_fault)at)->in_a_text.detail);
            check_failures++;
        }
    }
}

/* What a fix says to write. */

/** Room for a line of the text, its indent and its end. */
#define LINE_ROOM 128

/** The edits of which the answer says a line or a word to write. */
static const faulty_text MENDABLE[] = {
    {"struct a a sized 2\n  member size u32 none - - -", "struct a a unsized 0\n  member size u64 none - - -", "",
     FAULT_SIZE_OF_OTHER_KIND},
    {"struct a a sized 2\n  member size u32 none - - -", "struct a a unsized 0\n  member size text none - - -", "",
     FAULT_SIZE_OF_OTHER_KIND},
    {"struct a a sized 2\n  member size u32 none - - -\n", "struct a a unsized 0\n", "", FAULT_DEFINITION_WITHOUT_SIZE},
    {"sized 2\n  member size u32 none - - -\n  member context context none - - -\n",
     "unsized 0\n  member context context none - - -\n  member size u32 none - - -\n", "",
     FAULT_DEFINITION_WITHOUT_SIZE},
    {"context context input", "context context answer", "", FAULT_CONTEXT_ROLE},
    {"context context input", "context context refusal", "", FAULT_CONTEXT_ROLE},
    {"context context input", "context u32 input", "", FAULT_CONTEXT_OF_OTHER_KIND},
    {"context context input none -", "context u32 input none mode", "", FAULT_CONTEXT_OF_OTHER_KIND},
    {CONTEXT "  parameter words", "  parameter words", "", FAULT_FIRST_IS_NO_CONTEXT},
};

/** Puts `line` in the place of the `length` bytes at `at`. */
static void put_line(built_text *text, size_t at, size_t length, const char *line) {
    built_text made = built_begin("");
    built_add(&made, "%.*s%s%s", (int)at, text->bytes, line, text->bytes + at + length);
    built_release(text);
    *text = made;
}

static size_t start_of_line(const char *text, unsigned long number) {
    const char *at = text;
    while (--number > 0) {
        at = strchr(at, '\n') + 1;
    }
    return (size_t)(at - text);
}

/** Takes out the line below `at` that begins as `line` does up to its second word's end, within the same part. */
static void take_the_other_out(built_text *text, size_t at, const char *line) {
    size_t begins = strcspn(line + strcspn(line + 2, " ") + 3, " ") + strcspn(line + 2, " ") + 4;
    at += strcspn(text->bytes + at, "\n") + 1;
    while (strncmp(text->bytes + at, "  ", 2) == 0) {
        size_t length = strcspn(text->bytes + at, "\n") + 1;
        if (strncmp(text->bytes + at, line, begins) == 0) {
            put_line(text, at, length, "");
            return;
        }
        at += length;
    }
}

/**
 * Writes the line the fix quotes: in the place of the one refused, or before it when the fix says so. Only a fix that
 * lets the line be the first moves one of its name that stands there already.
 */
static void write_the_line(built_text *text, size_t at, const char *fix, const char *quoted) {
    char line[LINE_ROOM];
    int is_before = strstr(fix, " before ") != NULL;
    snprintf(line, sizeof line, "  %.*s\n", (int)strcspn(quoted, "`"), quoted);
    put_line(text, at, is_before ? 0 : strcspn(text->bytes + at, "\n") + 1, line);
    if (strncmp(fix, "let ", 4) == 0) {
        take_the_other_out(text, at, line);
    }
}

/** Writes the word the fix quotes as the column it names: the kind, the third word of a line, or the role. */
static void write_the_word(built_text *text, size_t at, const char *fix, const char *quoted) {
    char word[LINE_ROOM];
    size_t column = at + 2;
    int skipped = strstr(fix, "as the role of") != NULL ? 3 : 2;
    snprintf(word, sizeof word, "%.*s", (int)strcspn(quoted, "`"), quoted);
    while (skipped-- > 0) {
        column += strcspn(text->bytes + column, " ") + 1;
    }
    put_line(text, column, strcspn(text->bytes + column, " "), word);
}

/** Does to the text, whose last line is counted anew, what the fix says of the line numbered `number`. */
static void apply(built_text *text, unsigned long number, const char *fix) {
    const char *line = strstr(fix, "`member ");
    size_t at = start_of_line(text->bytes, number);
    size_t above = start_of_line(text->bytes, number - 1);
    line = line == NULL ? strstr(fix, "`parameter ") : line;
    *strstr(text->bytes, "\nend ") = '\0';
    text->length = strlen(text->bytes);
    built_add(text, "\n");
    if (line != NULL) {
        write_the_line(text, at, fix, line + 1);
    } else {
        write_the_word(text, at, fix, strchr(fix, '`') + 1);
    }
    if (strstr(fix, "say `sized`") != NULL) {
        size_t sized = above + strcspn(text->bytes + above, "\n") - strlen("unsized 0");
        CHECK(strncmp(text->bytes + sized, "unsized 0", strlen("unsized 0")) == 0);
        put_line(text, sized, strlen("unsized 0"), "sized 2");
    }
    built_end(text);
}

static void is_mended_as_it_says(const faulty_text *item) {
    built_text text = edited(item->from, item->to);
    weivel_standard_contracts *contracts = NULL;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    CHECK(weivel_standard_read_contracts(text.bytes, text.length, &contracts, &refusal) == WEIVEL_STATUS_REFUSED);
    if (refusal.detail != NULL && strncmp(refusal.detail, "line ", 5) == 0) {
        char fix[1024];
        snprintf(fix, sizeof fix, "%s", refusal.fix);
        apply(&text, strtoul(refusal.detail + 5, NULL, 10), fix);
        weivel_standard_refusal_release(&refusal);
        if (weivel_standard_read_contracts(text.bytes, text.length, &contracts, &refusal) != WEIVEL_STATUS_OK) {
            fprintf(stderr, "\"%s\" leads to \"%s\"\n", fix, refusal.detail);
            check_failures++;
        }
    }
    weivel_standard_refusal_release(&refusal);
    weivel_standard_contracts_release(contracts);
    built_release(&text);
}

static void mends_what_it_refuses(void) {
    size_t at;
    for (at = 0; at < sizeof MENDABLE / sizeof MENDABLE[0]; at++) {
        is_mended_as_it_says(&MENDABLE[at]);
    }
}

/* Every small edit. */

/** What each column in turn becomes: every word of the form, a name nothing has, and numbers. */
static const char *const PUT_IN[] = {
    "-",      "none",    "u32",    "u64",     "i64",     "f64",        "size",        "text",
    "texts",  "bytes",   "struct", "pointer", "array",   "value",      "handle",      "context",
    "storage", "definition", "description", "described-definition", "input", "answer", "refusal", "status",
    "nothing", "sized",  "unsized", "unheard", "0",      "1",          "2",           "9"};

/** Lines below whose column stands in for one, so a name is put where another of the text belongs. */
#define LENDING_LINES 6

typedef struct sweep {
    const char *text;
    size_t length;
    size_t refused;
    size_t told_by_the_check;
} sweep;

/** Reads the text with the `length` bytes at `at` replaced. */
static void try_edit(sweep *state, size_t at, size_t length, const char *put_in, size_t put_length) {
    built_text made = built_begin("");
    weivel_standard_contracts *contracts = NULL;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    built_add(&made, "%.*s%.*s%s", (int)at, state->text, (int)put_length, put_in, state->text + at + length);
    built_end(&made);
    if (weivel_standard_read_contracts(made.bytes, made.length, &contracts, &refusal) != WEIVEL_STATUS_OK) {
        state->refused++;
        state->told_by_the_check += refusal.path != NULL && strncmp(refusal.path, "line ", 5) != 0;
        holds_no_word_of_c("an edited text", &refusal);
    }
    weivel_standard_refusal_release(&refusal);
    weivel_standard_contracts_release(contracts);
    built_release(&made);
}

/** The column numbered `column` of the line at `line`, or NULL when it has fewer. */
static const char *column_of(const char *line, size_t column) {
    const char *at = line + strspn(line, " ");
    while (column-- > 0) {
        at += strcspn(at, " \n");
        if (*at != ' ') {
            return NULL;
        }
        at++;
    }
    return at;
}

static void edit_columns(sweep *state, const char *line) {
    const char *column;
    size_t number;
    size_t at;
    for (number = 0; (column = column_of(line, number)) != NULL; number++) {
        size_t place = (size_t)(column - state->text);
        size_t length = strcspn(column, " \n");
        const char *lending = line;
        for (at = 0; at < sizeof PUT_IN / sizeof PUT_IN[0]; at++) {
            try_edit(state, place, length, PUT_IN[at], strlen(PUT_IN[at]));
        }
        for (at = 0; at < LENDING_LINES && lending < state->text + state->length; at++) {
            const char *lent = column_of(lending, number);
            if (lent != NULL) {
                try_edit(state, place, length, lent, strcspn(lent, " \n"));
            }
            lending += strcspn(lending, "\n") + 1;
        }
    }
}

/** Every column of every line replaced, and every line left out, given twice and put after the next. */
static void sweeps(const char *text, size_t length) {
    sweep state = {text, length, 0, 0};
    const char *line = text;
    while (line < text + length) {
        size_t at = (size_t)(line - text);
        size_t taken = strcspn(line, "\n") + 1;
        size_t next = strcspn(line + taken, "\n") + (at + taken < length);
        edit_columns(&state, line);
        try_edit(&state, at, taken, "", 0);
        try_edit(&state, at, 0, line, taken);
        try_edit(&state, at + taken + next, 0, line, taken);
        line += taken;
    }
    CHECK(state.told_by_the_check > 500 && state.refused > 2 * state.told_by_the_check);
}

static void finds_no_word_of_c_in_any_answer(void) {
    char *kept = contracts_fixture("forms.contracts");
    char *to = kept;
    const char *from;
    for (from = kept; *from != '\0'; from++) {
        if (*from != '\r') {
            *to++ = *from;
        }
    }
    *to = '\0';
    *(strstr(kept, "\nend ") + 1) = '\0';
    sweeps(TEXT, strlen(TEXT));
    sweeps(kept, strlen(kept));
    free(kept);
}

/* The struct. */

static void tells_a_struct_in_its_own_words(void) {
    static const weivel_standard_described_member MEMBERS[] = {
        {"size", 0, sizeof(uint32_t), WEIVEL_STANDARD_DESCRIBED_U32, WEIVEL_STANDARD_DESCRIBED_NONE, NULL, NULL, NULL},
        {"items", sizeof(void *), sizeof(void *), WEIVEL_STANDARD_DESCRIBED_BYTES, WEIVEL_STANDARD_DESCRIBED_NONE,
         NULL, "length", NULL}};
    weivel_standard_described_type type = {0};
    weivel_standard_description description = WEIVEL_INIT(weivel_standard_description);
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    type.name = "a";
    type.size = 2 * sizeof(void *);
    type.first_shape = type.size;
    type.members = MEMBERS;
    type.member_count = 2;
    description.types = &type;
    description.type_count = 1;
    CHECK(weivel_standard_description_check(&description, &refusal) == WEIVEL_STATUS_MALFORMED);
    check_text(refusal.detail, "definition is NULL, and a description requires it", "a struct without its name");
    check_text(refusal.fix, "set definition", "a struct without its name");
    check_text(refusal.path, "definition", "a struct without its name");
    weivel_standard_refusal_release(&refusal);
    description.definition = "a";
    CHECK(weivel_standard_description_check(&description, &refusal) == WEIVEL_STATUS_MALFORMED);
    check_text(refusal.detail, "types[0].members[1].count names nothing beside it", "a count of nothing");
    check_text(refusal.fix, "name the size_t beside it in types[0].members[1].count", "a count of nothing");
    weivel_standard_refusal_release(&refusal);
}

int main(void) {
    knows_a_word_of_c();
    tells_every_fault_in_the_words_of_the_text();
    mends_what_it_refuses();
    finds_no_word_of_c_in_any_answer();
    tells_a_struct_in_its_own_words();
    return check_summary("contracts_words_test");
}
