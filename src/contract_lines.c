#include "contract_lines.h"

#include "allocation.h"
#include "report.h"
#include "same_text.h"
#include "utf8.h"

#include <stdio.h>
#include <string.h>

#define FORMAT_WORD "weivel-contracts"
#define FORMAT 1u
#define END_WORD "end"
#define NOTHING_PASSED_OVER SIZE_MAX
#define SPACES_PER_DEPTH 2u

/** Where a word stands and how many columns its line has, itself the first. */
typedef struct word_form {
    const char *word;
    unsigned depth;
    size_t columns;
    const char *written;
} word_form;

/** Indexed by contract_word. */
static const word_form FORMS[] = {
    {"contract", 0, 3, "contract <id> <revision>"},
    {"answered-by", 1, 2, "answered-by <function>"},
    {"provided-by-plugins", 1, 1, "provided-by-plugins"},
    {"made-at-run-time", 1, 1, "made-at-run-time"},
    {"definition", 0, 3, "definition <table> <operations in its first shape>"},
    {"of", 1, 3, "of <id> <revision>"},
    {"operation", 0, 4, "operation <table> <name> status|nothing"},
    {"parameter", 1, 8, "parameter <name> <kind> <role> <element> <type> <count> <release>"},
    {"borrows", 1, 1, "borrows"},
    {"blocks", 1, 1, "blocks"},
    {"cancels", 1, 2, "cancels <operation>"},
    {"copy", 2, 3, "copy <to> <from>"},
    {"struct", 0, 5, "struct <table> <name> sized|unsized <members in its first shape>"},
    {"member", 1, 7, "member <name> <kind> <element> <type> <count> <release>"},
    {"enum", 0, 3, "enum <table> <name>"},
    {"entry", 1, 3, "entry <name> <number>"}};

#define COUNT_OF(array) (sizeof(array) / sizeof((array)[0]))

_Static_assert(COUNT_OF(FORMS) == CONTRACT_WORD_ENTRY + 1, "a word has no form");

/**
 * Where the text is being taken apart. `deepest` is the depth the next line may stand at, `passed_over` the spaces
 * before the marked line whose lines below are being passed over, and `ended` is set once the last line was read.
 */
typedef struct splitting {
    contract_text *text;
    size_t number;
    unsigned deepest;
    size_t passed_over;
    int ended;
} splitting;

int contract_text_out_of_memory(contract_text *text) {
    text->status = WEIVEL_STATUS_OUT_OF_MEMORY;
    return 0;
}

int contract_text_refuse(contract_text *text, uint32_t code, size_t line, const char *what, const char *word,
                         const char *fix) {
    weivel_standard_refusal_texts texts = {NULL, NULL, NULL};
    char *told;
    text->status = WEIVEL_STATUS_REFUSED;
    if (text->refusal == NULL) {
        return 0;
    }
    told = weivel_standard_format_text(what, word);
    if (told != NULL) {
        texts.path = weivel_standard_format_text("line %u", (unsigned)line);
        texts.detail = weivel_standard_format_text("line %u %s", (unsigned)line, told);
        texts.fix = weivel_standard_format_text(fix, word);
        weivel_standard_memory_release(told);
    }
    return weivel_standard_fill_refusal(text->refusal, code, texts) ? 0 : contract_text_out_of_memory(text);
}

static int refuse_line(const splitting *state, const char *what, const char *word, const char *fix) {
    return contract_text_refuse(state->text, WEIVEL_STANDARD_REFUSAL_INVALID_VALUE, state->number, what, word, fix);
}

int contract_number(const char *written, uint32_t *number) {
    uint64_t read = 0;
    size_t at;
    if (written[0] == '\0' || (written[0] == '0' && written[1] != '\0')) {
        return 0;
    }
    for (at = 0; written[at] != '\0'; at++) {
        if (written[at] < '0' || written[at] > '9') {
            return 0;
        }
        read = read * 10 + (uint64_t)(written[at] - '0');
        if (read > UINT32_MAX) {
            return 0;
        }
    }
    *number = (uint32_t)read;
    return 1;
}

#define EACH_BYTE(value) (UINT64_C(0x0101010101010101) * (value))

/** How many bytes from the start are plain, neither a control character nor beyond ASCII, eight looked at in one go. */
static size_t plain_bytes(const char *line, size_t length) {
    size_t at = 0;
    while (at + sizeof(uint64_t) <= length) {
        uint64_t word;
        uint64_t is_space_or_more;
        uint64_t is_delete;
        memcpy(&word, line + at, sizeof word);
        is_space_or_more = (word | EACH_BYTE(0x80)) - EACH_BYTE(0x20);
        is_delete = word + EACH_BYTE(0x01);
        if (((word | ~is_space_or_more | is_delete) & EACH_BYTE(0x80)) != 0) {
            break;
        }
        at += sizeof word;
    }
    while (at < length && (unsigned char)line[at] >= 0x20 && (unsigned char)line[at] < 0x7f) {
        at++;
    }
    return at;
}

static int holds_a_control_character(const char *line, size_t length) {
    size_t at;
    for (at = 0; at < length; at++) {
        unsigned char byte = (unsigned char)line[at];
        if (byte < 0x20 || byte == 0x7f) {
            return 1;
        }
    }
    return 0;
}

static int check_characters(const splitting *state, const char *line, size_t length) {
    if (plain_bytes(line, length) == length) {
        return 1;
    }
    if (holds_a_control_character(line, length)) {
        return refuse_line(state, "holds a control character", NULL,
                           "separate columns by one space and end a line with LF or CRLF");
    }
    return weivel_standard_first_invalid_utf8(line, length) == length ||
           refuse_line(state, "is not UTF-8", NULL, "write the text as UTF-8");
}

/** Cuts the line at each space into at most `room` columns and answers how many it has, `room` + 1 for more. */
static size_t cut_columns(char *line, const char **columns, size_t room) {
    size_t count = 0;
    char *at = line;
    while (count < room) {
        columns[count++] = at;
        while (*at != ' ' && *at != '\0') {
            at++;
        }
        if (*at == '\0') {
            return count;
        }
        *at++ = '\0';
    }
    return room + 1;
}

static int read_format(const splitting *state, char *line) {
    const char *columns[2] = {"", ""};
    uint32_t format = 0;
    if (cut_columns(line, columns, 2) != 2 || strcmp(columns[0], FORMAT_WORD) != 0 ||
        !contract_number(columns[1], &format) || format == 0) {
        return refuse_line(state, "is not `" FORMAT_WORD "` and the number of its form", NULL,
                           "begin the text with `" FORMAT_WORD " 1`");
    }
    return format == FORMAT ||
           refuse_line(state, "says the text has form %s, and this program reads form 1", columns[1],
                       "update the program that reads the text, or write the text in form 1");
}

/** The last line counts the lines before it, so a text cut off, or put together from two, is found. */
static int read_end(splitting *state, const char *const *columns, size_t count) {
    uint32_t before = 0;
    char counted[24];
    state->ended = 1;
    if (count != 2 || !contract_number(columns[1], &before)) {
        return refuse_line(state, "is not `end` and the number of lines before it", NULL,
                           "end the text with `end` and the number of lines before that line");
    }
    if (before != state->number - 1) {
        snprintf(counted, sizeof counted, "%lu", (unsigned long)(state->number - 1));
        return refuse_line(state, "says another number than the %s lines that stand before it", counted,
                           "read the text whole, or, when it is, write `end %s`");
    }
    return 1;
}

static int find_word(const char *word, contract_word *found) {
    size_t at;
    for (at = 0; at < COUNT_OF(FORMS); at++) {
        if (same_text(FORMS[at].word, word)) {
            *found = (contract_word)at;
            return 1;
        }
    }
    return 0;
}

static int has_empty_column(const char *const *columns, size_t count) {
    size_t at;
    for (at = 0; at < count; at++) {
        if (columns[at][0] == '\0') {
            return 1;
        }
    }
    return 0;
}

static int check_form(const splitting *state, const contract_line *line, size_t count) {
    const word_form *form = &FORMS[line->word];
    size_t held = count < CONTRACT_LINE_COLUMNS ? count : CONTRACT_LINE_COLUMNS;
    if (has_empty_column(line->columns, held)) {
        return refuse_line(state, "holds two spaces in a row or ends with one", NULL,
                           "separate the columns by one space, and write `-` for a name that is none");
    }
    if (count != form->columns) {
        return refuse_line(state, count < form->columns ? "has fewer columns than `%s`" : "has more columns than `%s`",
                           form->written, "write the line as `%s`, with `-` for a name that is none");
    }
    return line->depth == form->depth ||
           refuse_line(state, "holds `%s` at another depth than its own", form->word,
                       "indent `%s` by two spaces for each line it stands below");
}

static int read_columns(splitting *state, char *content, unsigned depth) {
    contract_line *line = &state->text->lines[state->text->line_count];
    size_t count = cut_columns(content, line->columns, CONTRACT_LINE_COLUMNS);
    if (depth == 0 && strcmp(line->columns[0], END_WORD) == 0) {
        return read_end(state, line->columns, count);
    }
    line->number = state->number;
    line->depth = depth;
    if (!find_word(line->columns[0], &line->word)) {
        return refuse_line(state, "begins with `%s`, which is no word of form 1", line->columns[0],
                           "remove the line that begins with `%s`, or update the program that reads the text");
    }
    state->text->line_count++;
    return check_form(state, line, count);
}

static int is_marked(const char *content) {
    return content[0] == '?' && (content[1] == ' ' || content[1] == '\0');
}

/** A mark lets an older reader pass a line over, so it may not stand before a word every reader of form 1 takes. */
static int check_marked_word(const splitting *state, char *content) {
    char *word = content + 1 + strspn(content + 1, " ");
    contract_word known;
    word[strcspn(word, " ")] = '\0';
    return (!find_word(word, &known) && strcmp(word, END_WORD) != 0) ||
           refuse_line(state, "marks `%s`, which is a word of the form and may not be passed over", word,
                       "write `%s` without the mark, or say it in other words");
}

/** A line after the first; one below a marked line is passed over unread, however it is indented further. */
static int read_line(splitting *state, char *line) {
    size_t spaces = strspn(line, " ");
    if (line[spaces] == '\0') {
        return refuse_line(state, "is empty", NULL, "remove the empty line");
    }
    if (state->passed_over != NOTHING_PASSED_OVER && spaces > state->passed_over) {
        return 1;
    }
    state->passed_over = NOTHING_PASSED_OVER;
    if (spaces % SPACES_PER_DEPTH != 0 || spaces / SPACES_PER_DEPTH > state->deepest) {
        return refuse_line(state, "is indented by no line it could stand below", NULL,
                           "indent a line by two spaces more than the line it stands below");
    }
    if (is_marked(line + spaces)) {
        state->passed_over = spaces;
        return check_marked_word(state, line + spaces);
    }
    state->deepest = (unsigned)(spaces / SPACES_PER_DEPTH) + 1;
    return read_columns(state, line + spaces, (unsigned)(spaces / SPACES_PER_DEPTH));
}

/** Reads the line at `*at` and moves past it and its line end. */
static int take_line(splitting *state, size_t length, size_t *at) {
    char *line = state->text->bytes + *at;
    char *line_end = memchr(line, '\n', length - *at);
    size_t taken = line_end == NULL ? length - *at : (size_t)(line_end - line);
    state->number++;
    *at += line_end == NULL ? taken : taken + 1;
    if (state->ended) {
        return refuse_line(state, "stands after the last line", NULL, "end the text with its `end` line");
    }
    if (line_end != NULL && taken > 0 && line[taken - 1] == '\r') {
        taken--;
    }
    if (!check_characters(state, line, taken)) {
        return 0;
    }
    line[taken] = '\0';
    return state->number == 1 ? read_format(state, line) : read_line(state, line);
}

static size_t count_line_ends(const char *bytes, size_t length) {
    const char *end = bytes + length;
    size_t count = 0;
    while ((bytes = memchr(bytes, '\n', (size_t)(end - bytes))) != NULL) {
        bytes++;
        count++;
    }
    return count;
}

static int take_copy(contract_text *text, const char *given, size_t length) {
    text->bytes = weivel_standard_memory_allocate(length + 1);
    text->lines = weivel_standard_memory_allocate((count_line_ends(given, length) + 1) * sizeof *text->lines);
    if (text->bytes == NULL || text->lines == NULL) {
        return contract_text_out_of_memory(text);
    }
    memcpy(text->bytes, given, length);
    text->bytes[length] = '\0';
    return 1;
}

int contract_text_split(contract_text *text, const char *given, size_t length) {
    splitting state = {text, 0, 0, NOTHING_PASSED_OVER, 0};
    size_t at = 0;
    if (!take_copy(text, given, length)) {
        return 0;
    }
    while (at < length) {
        if (!take_line(&state, length, &at)) {
            return 0;
        }
    }
    state.number += state.number == 0;
    return state.ended ||
           refuse_line(&state, "is the last of a text without its `end` line, so the text was cut off", NULL,
                       "read the text whole, or end it with `end` and the number of lines before it");
}

void contract_text_release(contract_text *text) {
    weivel_standard_memory_release(text->lines);
    weivel_standard_memory_release(text->bytes);
    text->lines = NULL;
    text->bytes = NULL;
}
