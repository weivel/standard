#ifndef WEIVEL_RECORD_RECORD_H
#define WEIVEL_RECORD_RECORD_H

/**
 * @file
 * The record of a library's contracts: a text, committed beside the library, saying what each contract held when it was
 * last recorded, so a change that breaks what was built with it is found before it is published.
 *
 * It is the text of `weivel/contracts.h`, as a library carries it, with one thing more: a service nothing describes, as
 * one of bytes functions, is a `contract <id> <revision>` with a `function <name> <kind> <context>` for each of its
 * functions, after every described contract. No line holds an offset or a size, so one record is right on every platform.
 *
 * What is compared: a section is a line at the margin and the indented lines after it, known by its first two or three
 * words, so a nested definition's sections stay apart from the outer one's.
 */

#include <stddef.h>

#include "weivel/description.h"
#include "weivel/library.h"

#include "written.h"

/**
 * What a library holds now: its declaration, the text it carries and the contracts read from it, NULL and none for a
 * library of bytes functions alone.
 */
typedef struct record_source {
    const weivel_standard_library *library;
    const weivel_standard_contract *contracts;
    size_t contract_count;
    const char *carried;
} record_source;

typedef enum record_verdict {
    /** The record says what the library holds. */
    RECORD_SAME = 0,
    /** The library holds more, or a later revision, and breaks nothing: it is to be recorded. */
    RECORD_GROWN = 1,
    RECORD_BREAKS = 2,
    RECORD_OUT_OF_MEMORY = 3,
    /** The record is no text that can be compared. */
    RECORD_UNREADABLE = 4
} record_verdict;

/** Writes the record of `source` into the empty `text`; 0 when memory ran out. */
int record_render(const record_source *source, written_text *text);

/**
 * Compares what was recorded with what `source` holds now, rendered as `current`. BREAKS fills `why` with the first
 * place that breaks a contract and what to do instead. `recorded` may hold either line ending.
 */
record_verdict record_compare(const record_source *source, const char *recorded, const char *current,
                              written_text *why);

#endif
