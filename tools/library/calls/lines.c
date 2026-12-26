#include "lines.h"

#include <string.h>

#define FIRST_WORD "weivel-calls"
#define FORM "2"
#define STATUS_COUNT_OF_FORM_1 5u

static const char *const STATUSES[] = {"ok", "none", "malformed", "refused", "out-of-memory",
                                       "outcome-unknown"};

#define STATUS_COUNT (sizeof STATUSES / sizeof *STATUSES)

typedef struct reading {
    arena *from;
    call_lines *lines;
    written_text *why;
    size_t number;
    /** Where the line not yet read begins, its end being a NUL. */
    char *at;
} reading;

const char *call_status_word(weivel_status status) {
    return (size_t)status < STATUS_COUNT ? STATUSES[status] : "a status the core does not know";
}

const char *call_status_read(const char *word, unsigned form, weivel_status *status) {
    size_t at;
    for (at = 0; word != NULL && at < STATUS_COUNT; at++) {
        if (strcmp(word, STATUSES[at]) == 0) {
            *status = (weivel_status)at;
            return form > 1 || at < STATUS_COUNT_OF_FORM_1
                       ? NULL
                       : "needs `" FIRST_WORD " " FORM "` as the first line for its status";
        }
    }
    return "says no status a call answers";
}

static int refuse(const reading *state, const char *what, const char *fix) {
    written_put(state->why, "line %lu %s. Fix: %s", (unsigned long)state->number, what, fix);
    return 0;
}

static void skip_spaces(reading *state) {
    while (*state->at == ' ' || *state->at == '\t') {
        state->at++;
    }
}

/** The next word, or NULL at the end of the line. */
static char *take_word(reading *state) {
    char *word;
    skip_spaces(state);
    word = state->at;
    while (*state->at != '\0' && *state->at != ' ' && *state->at != '\t') {
        state->at++;
    }
    if (*state->at != '\0') {
        *state->at++ = '\0';
    }
    return *word == '\0' ? NULL : word;
}

/** How many bytes the object at the start of `text` takes, a brace inside a text not counted; 0 when it never ends. */
static size_t object_length(const char *text) {
    size_t depth = 0;
    int is_in_text = 0;
    size_t at;
    for (at = 0; text[at] != '\0'; at++) {
        if (is_in_text && text[at] == '\\') {
            at += text[at + 1] != '\0';
        } else if (is_in_text) {
            is_in_text = text[at] != '"';
        } else if (text[at] == '"') {
            is_in_text = 1;
        } else if (text[at] == '{') {
            depth++;
        } else if (text[at] == '}' && --depth == 0) {
            return at + 1;
        }
    }
    return 0;
}

static int read_json(reading *state, size_t length, weivel_json_value **value) {
    weivel_json_error error = WEIVEL_INIT(weivel_json_error);
    *value = weivel_json_parse(state->at, length, &error);
    if (*value == NULL && error.out_of_memory) {
        state->from->failed = 1;
        return 0;
    }
    state->at += length;
    return *value != NULL || refuse(state, error.message, "write its inputs and answers as JSON");
}

static int read_object(reading *state, weivel_json_value **value) {
    size_t length;
    skip_spaces(state);
    length = *state->at == '{' ? object_length(state->at) : 0;
    if (length == 0) {
        return refuse(state, "holds no whole JSON object where one is needed",
                      "write the inputs, and after the status the answers, as {\"name\": value}, or {} for none");
    }
    return read_json(state, length, value);
}

static int read_status(reading *state, call_line *line) {
    const char *word = take_word(state);
    const char *wrong;
    line->is_nothing = word != NULL && strcmp(word, "nothing") == 0;
    wrong = line->is_nothing ? NULL : call_status_read(word, state->lines->form, &line->status);
    return wrong == NULL ||
           refuse(state, wrong,
                  "write ok, none, malformed, refused, out-of-memory or outcome-unknown, or nothing for an operation "
                  "returning nothing");
}

static int ends_here(reading *state) {
    skip_spaces(state);
    return *state->at == '\0' || refuse(state, "goes on after its end", "write one call a line");
}

static int read_call(reading *state, call_line *line) {
    if (!read_object(state, &line->inputs) || !read_status(state, line)) {
        return 0;
    }
    skip_spaces(state);
    return *state->at == '\0' || (read_object(state, &line->answers) && ends_here(state));
}

/** `uncalled` stands with a reason, or nobody could tell a decision from a line forgotten. */
static int read_uncalled(reading *state, call_line *line) {
    weivel_json_value *reason = NULL;
    int has_reason;
    line->kind = CALL_LINE_UNCALLED;
    skip_spaces(state);
    if (*state->at != '\0' && !read_json(state, strlen(state->at), &reason)) {
        return 0;
    }
    has_reason = weivel_json_string_length(reason) > 0;
    weivel_json_free(reason);
    return has_reason || refuse(state, "says no reason", "write why the operation is not called, in double quotes");
}

static call_line *add_line(reading *state) {
    call_line *line = arena_take(state->from, 1, sizeof *line);
    if (line != NULL) {
        line->number = state->number;
        *state->lines->last = line;
        state->lines->last = &line->next;
    }
    return line;
}

static int read_line(reading *state) {
    call_line *line;
    int is_uncalled;
    skip_spaces(state);
    if (*state->at == '\0' || *state->at == '#') {
        return 1;
    }
    line = add_line(state);
    if (line == NULL) {
        return 0;
    }
    line->target = take_word(state);
    is_uncalled = strcmp(line->target, "uncalled") == 0;
    line->target = is_uncalled ? take_word(state) : line->target;
    line->operation = take_word(state);
    if (line->target == NULL || line->operation == NULL) {
        return refuse(state, "names no operation", "write a contract's id, then the operation's name");
    }
    return is_uncalled ? read_uncalled(state, line) : read_call(state, line);
}

static int read_first_line(reading *state) {
    const char *word = take_word(state);
    const char *form = take_word(state);
    if (word == NULL || strcmp(word, FIRST_WORD) != 0 || form == NULL) {
        return refuse(state, "is not `" FIRST_WORD " " FORM "`", "begin a file of calls with that line");
    }
    state->lines->form = strcmp(form, "1") == 0 ? 1 : 2;
    return (state->lines->form == 1 || strcmp(form, FORM) == 0 ||
            refuse(state, "says a form this program does not know", "update weivel-library, or write form " FORM)) &&
           ends_here(state);
}

/** Ends the line at `*next` with a NUL and moves `*next` behind it; 0 when it held one, which would hide the rest. */
static int cut_line(char **next, char *end) {
    char *begin = *next;
    char *line_end = memchr(*next, '\n', (size_t)(end - *next));
    char *behind = line_end == NULL ? end : line_end + 1;
    line_end = line_end == NULL ? end : line_end;
    if (line_end > *next && line_end[-1] == '\r') {
        line_end--;
    }
    *line_end = '\0';
    *next = behind;
    return strlen(begin) == (size_t)(line_end - begin);
}

int call_lines_read(char *bytes, size_t length, arena *from, call_lines *lines, written_text *why) {
    reading state = {from, lines, why, 0, NULL};
    char *next = arena_copy(from, bytes, length);
    char *end = next + length;
    lines->last = &lines->first;
    if (next == NULL) {
        return 0;
    }
    do {
        state.number++;
        state.at = next;
        if (!cut_line(&next, end)) {
            return refuse(&state, "holds a NUL", "write a calls file as text");
        }
        if (!(state.number == 1 ? read_first_line(&state) : read_line(&state))) {
            return 0;
        }
    } while (next < end);
    return 1;
}

void call_lines_release(call_lines *lines) {
    call_line *line;
    for (line = lines->first; line != NULL; line = line->next) {
        weivel_json_free(line->inputs);
        weivel_json_free(line->answers);
    }
}
