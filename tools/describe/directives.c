#include "directives.h"

#include <stdio.h>
#include <string.h>

/** The longest name a refusal repeats; a longer one is cut. */
#define SHOWN_NAME 48

/** One word of a directive, comments and continuations between words skipped. */
typedef struct directive_word {
    const char *start;
    size_t length;
} directive_word;

typedef struct word_cursor {
    const char *at;
    const char *end;
} word_cursor;

static int is_word_part(char character) {
    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
           (character >= '0' && character <= '9') || character == '_';
}

static int word_is(directive_word word, const char *spelled) {
    return word.length == strlen(spelled) && memcmp(word.start, spelled, word.length) == 0;
}

/** Past the comment, the string or the one character the cursor stands on. */
static const char *past_other(const word_cursor *cursor) {
    const char *at = cursor->at;
    char opening = *at++;
    if (opening == '/' && at < cursor->end && *at == '/') {
        return cursor->end;
    }
    if (opening == '/' && at < cursor->end && *at == '*') {
        for (at++; at + 1 < cursor->end; at++) {
            if (at[0] == '*' && at[1] == '/') {
                return at + 2;
            }
        }
        return cursor->end;
    }
    if (opening == '"') {
        while (at < cursor->end && *at != '"') {
            at += *at == '\\' && at + 1 < cursor->end ? 2 : 1;
        }
        return at < cursor->end ? at + 1 : cursor->end;
    }
    return at;
}

/** The next word, of length 0 past the last. */
static directive_word next_word(word_cursor *cursor) {
    directive_word word = {cursor->end, 0};
    while (cursor->at < cursor->end && !is_word_part(*cursor->at)) {
        cursor->at = past_other(cursor);
    }
    if (cursor->at < cursor->end) {
        word.start = cursor->at;
        while (cursor->at < cursor->end && is_word_part(*cursor->at)) {
            cursor->at++;
        }
        word.length = (size_t)(cursor->at - word.start);
    }
    return word;
}

int describe_is_pragma_operator(const char *text, size_t length) {
    directive_word word = {text, length};
    return word_is(word, "_Pragma") || word_is(word, "__pragma");
}

describe_outcome describe_refuse_moving(const char *file, uint32_t line, const char *what, describe_refusal *refusal) {
    return describe_refuse(refusal, file, line,
                           "`%s` may move a struct's members, and a description lays every struct out by the plain "
                           "rules of C; take it out",
                           what);
}

static describe_outcome refuse_word(const char *file, uint32_t line, const char *before, directive_word word,
                                    describe_refusal *refusal) {
    char what[SHOWN_NAME + 16];
    int length = word.length > SHOWN_NAME ? SHOWN_NAME : (int)word.length;
    snprintf(what, sizeof what, "%s%.*s", before, length, word.start);
    return describe_refuse_moving(file, line, what, refusal);
}

/** Whether a pragma's words say nothing of how a struct is laid out. */
static int is_harmless(directive_word first, directive_word second) {
    static const char *const ALONE[] = {"once", "warning", "region", "endregion", "mark", "comment", "message"};
    size_t at;
    for (at = 0; at < sizeof ALONE / sizeof ALONE[0]; at++) {
        if (word_is(first, ALONE[at])) {
            return 1;
        }
    }
    return (word_is(first, "GCC") || word_is(first, "clang")) &&
           (word_is(second, "diagnostic") || word_is(second, "visibility") || word_is(second, "system_header"));
}

static describe_outcome check_pragma(const char *file, uint32_t line, word_cursor *cursor,
                                     describe_refusal *refusal) {
    directive_word first = next_word(cursor);
    directive_word second = next_word(cursor);
    return first.length == 0 || is_harmless(first, second)
               ? DESCRIBE_DONE
               : refuse_word(file, line, "#pragma ", first, refusal);
}

/** Windows' headers that set the packing for whatever follows them, whose name says how closely. */
static describe_outcome check_include(const char *file, const describe_token *directive, describe_refusal *refusal) {
    static const char PACKING[] = "pshpack";
    size_t length = sizeof PACKING - 1;
    size_t at;
    for (at = 0; at + length <= directive->length; at++) {
        if (memcmp(directive->text + at, PACKING, length) == 0) {
            directive_word name = {directive->text + at, 0};
            while (at + name.length < directive->length &&
                   (is_word_part(name.start[name.length]) || name.start[name.length] == '.')) {
                name.length++;
            }
            return refuse_word(file, directive->line, "", name, refusal);
        }
    }
    return DESCRIBE_DONE;
}

static describe_outcome check_macro(const char *file, uint32_t line, word_cursor *cursor, describe_refusal *refusal) {
    directive_word word = next_word(cursor);
    while (word.length > 0) {
        if (describe_is_pragma_operator(word.start, word.length)) {
            return refuse_word(file, line, "", word, refusal);
        }
        word = next_word(cursor);
    }
    return DESCRIBE_DONE;
}

describe_outcome describe_check_directive(const char *file, const describe_token *directive,
                                          describe_refusal *refusal) {
    word_cursor cursor = {directive->text + 1, directive->text + directive->length};
    directive_word name = next_word(&cursor);
    if (word_is(name, "pragma")) {
        return check_pragma(file, directive->line, &cursor, refusal);
    }
    if (word_is(name, "include") || word_is(name, "include_next") || word_is(name, "import")) {
        return check_include(file, directive, refusal);
    }
    return check_macro(file, directive->line, &cursor, refusal);
}
