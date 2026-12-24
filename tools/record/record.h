#ifndef WEIVEL_RECORD_RECORD_H
#define WEIVEL_RECORD_RECORD_H

/**
 * @file
 * The record of a library's contracts: a text, committed beside the library, saying what each contract held when it was
 * last recorded, so a change that breaks what was built with it is found before it is published.
 *
 * A record is lines. `contract <id> <revision>` opens a contract, and everything up to the next is its. A section is a
 * line at the margin and the indented lines after it:
 *
 *     definition <definition> <operations in its first shape>
 *     operation <definition> <name> <return>      then its parameters, `borrows`, `blocks` and `cancels`
 *     struct <definition> <name> sized|unsized <members in its first shape>      then its members
 *     enum <definition> <name>                    then its entries with their numbers
 *     function <name> <kind> <context>            of a service without a description
 *
 * `<definition>` is the definition whose description holds the section, so a nested one's stay apart. No line holds an
 * offset or a size, so one record is right on every platform.
 */

#include <stddef.h>

#include "weivel/description.h"
#include "weivel/library.h"

/** Text the recorder made, NUL-terminated, `length` not counting the NUL; `failed` once memory ran out. */
typedef struct record_text {
    char *bytes;
    size_t length;
    size_t capacity;
    int failed;
} record_text;

#if defined(__GNUC__)
#define RECORD_PRINTF __attribute__((format(printf, 2, 3)))
#else
#define RECORD_PRINTF
#endif

/** The description at `theirs` as this build knows it, each field past the `size` it states zero. */
weivel_standard_description record_description(const weivel_standard_description *theirs);

void record_put(record_text *text, const char *format, ...) RECORD_PRINTF;
void record_text_release(record_text *text);

/** Answers the description a library's symbol answers, or NULL when it has no such symbol. */
typedef const weivel_standard_description *(*record_describe)(void *context, const char *symbol);

/** A declaration and where its descriptions are read from. */
typedef struct record_source {
    const weivel_standard_library *library;
    record_describe describe;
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
 * Writes the record of every service and contract the declaration names into the empty `text`: SAME, or UNREADABLE with
 * `why` filled, or OUT_OF_MEMORY.
 */
record_verdict record_render(const record_source *source, record_text *text, record_text *why);

/**
 * Compares what was recorded with what `source` holds now, rendered as `current`. BREAKS fills `why` with the first
 * place that breaks a contract and what to do instead. `recorded` may hold either line ending.
 */
record_verdict record_compare(const record_source *source, const char *recorded, const char *current,
                              record_text *why);

#endif
