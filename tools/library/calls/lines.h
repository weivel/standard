#ifndef WEIVEL_CALLS_LINES_H
#define WEIVEL_CALLS_LINES_H

/**
 * @file
 * The form of a calls file, one item a line:
 *
 *     weivel-calls 2
 *     # a comment
 *     <contract> <operation> <inputs> <status> <answers>
 *     $<name> <operation> <inputs> <status> <answers>
 *     uncalled <contract or definition> <operation> "<why>"
 *
 * - The first line says the form. An empty line and one whose first character is `#` say nothing. A line ends with LF
 *   or CRLF, and its parts are parted by one space or more.
 * - Inputs and answers are JSON objects. A name in one is a parameter's, inside a struct a member's. The answers may be
 *   left out.
 * - A status is `ok`, `none`, `malformed`, `refused`, `out-of-memory` or `outcome-unknown`, and `nothing` for an
 *   operation that returns nothing. Answers stand after `ok` alone, and a refusal after `refused` alone, since no other
 *   status fills one.
 *
 * How it grows: a line never changes what it means. The number in the first line rises when a new form of line, status
 * or value is added, and a program refuses a number above the one it knows. Form 1 stays readable, and form 2 added the
 * status `outcome-unknown`, which a file of form 1 does not say.
 */

#include "arena.h"
#include "weivel/core.h"
#include "weivel/json.h"
#include "written.h"

typedef enum call_line_kind { CALL_LINE_CALL, CALL_LINE_UNCALLED } call_line_kind;

/** One line that says something. `target` is a contract's id, a kept name with its `$`, or a definition's name. */
typedef struct call_line {
    struct call_line *next;
    size_t number;
    call_line_kind kind;
    const char *target;
    const char *operation;
    weivel_json_value *inputs;
    /** NULL when the line gives none. */
    weivel_json_value *answers;
    weivel_status status;
    /** Whether the line expects an operation that returns nothing. */
    int is_nothing;
} call_line;

/** The lines of a file in their order; its JSON is freed by call_lines_release, all else with the arena. */
typedef struct call_lines {
    unsigned form;
    call_line *first;
    call_line **last;
} call_lines;

/** Reads the `length` bytes of a calls file into the empty `lines`; 0 with `why` at the first line of no known form. */
int call_lines_read(char *bytes, size_t length, arena *from, call_lines *lines, written_text *why);

void call_lines_release(call_lines *lines);

/** Reads the word a calls file of `form` writes for a status; NULL for one read, else what is wrong with it. */
const char *call_status_read(const char *word, unsigned form, weivel_status *status);

/** The word a calls file writes for a status. */
const char *call_status_word(weivel_status status);

#endif
