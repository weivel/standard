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

/** Answers the description a library's symbol answers, or NULL when it has no such symbol. */
typedef const weivel_standard_description *(*record_describe)(void *context, const char *symbol);

/**
 * What a library holds now: its declaration, its described contracts, and the text it carries, NULL for one that answers
 * compiled descriptions, whose text is written from them. `origin` names the contracts nested ones were copied from and
 * may be NULL.
 */
typedef struct record_source {
    const weivel_standard_library *library;
    const weivel_standard_contract *contracts;
    size_t contract_count;
    const char *carried;
    written_origin origin;
    void *context;
} record_source;

typedef enum record_verdict {
    /** The record says what the library holds. */
    RECORD_SAME = 0,
    /** The library holds more, or a later revision, and breaks nothing: it is to be recorded. */
    RECORD_GROWN = 1,
    RECORD_BREAKS = 2,
    RECORD_OUT_OF_MEMORY = 3,
    /** A description is missing, malformed, or states another revision than the declaration. */
    RECORD_UNREADABLE = 4
} record_verdict;

/**
 * Reads the compiled description of every contract the declaration names a symbol for into `contracts`, which has room
 * for each of its services and contracts, `*count` of them: SAME, or UNREADABLE with `why` filled, or OUT_OF_MEMORY.
 */
record_verdict record_read_declared(const weivel_standard_library *library, record_describe describe, void *context,
                                    weivel_standard_contract *contracts, size_t *count, written_text *why);

/** Writes the record of `source` into the empty `text`: SAME, or UNREADABLE with `why` filled, or OUT_OF_MEMORY. */
record_verdict record_render(const record_source *source, written_text *text, written_text *why);

/**
 * Compares what was recorded with what `source` holds now, rendered as `current`. BREAKS fills `why` with the first
 * place that breaks a contract and what to do instead. `recorded` may hold either line ending.
 */
record_verdict record_compare(const record_source *source, const char *recorded, const char *current,
                              written_text *why);

#endif
