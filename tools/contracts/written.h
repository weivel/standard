#ifndef WEIVEL_CONTRACTS_WRITTEN_H
#define WEIVEL_CONTRACTS_WRITTEN_H

/**
 * @file
 * The one writer of a text of contracts, whose form `weivel/contracts.h` states: what weivel-describe makes of a header,
 * what weivel-record records and what weivel-library prints all come from here. It says each contract in the order the
 * reader asks for.
 */

#include <stddef.h>

#include "weivel/contracts.h"

/** Text a tool made, NUL-terminated, `length` not counting the NUL; `failed` once memory ran out. */
typedef struct written_text {
    char *bytes;
    size_t length;
    size_t capacity;
    int failed;
} written_text;

#if defined(__GNUC__)
#define WRITTEN_PRINTF __attribute__((format(printf, 2, 3)))
#else
#define WRITTEN_PRINTF
#endif

void written_put(written_text *text, const char *format, ...) WRITTEN_PRINTF;
void written_release(written_text *text);

/** The id of the contract a nested description was copied from, or NULL for one that is no contract. */
typedef const char *(*written_origin)(void *context, const weivel_standard_description *nested);

/** The text's first line, into an empty `text`. */
void written_begin(written_text *text);

/**
 * One contract, its nested definitions included; `origin` may be NULL when none is a contract. Answers NULL, or the
 * definition of a nested contract, one of a revision, that `origin` names no id for, the text then being of no use.
 */
const char *written_contract(written_text *text, const weivel_standard_contract *contract, written_origin origin,
                             void *context);

/** The last line, which counts those before it. */
void written_end(written_text *text);

/** How many members the first shape of a struct holds, 0 for one without a leading `size`. */
size_t written_members_in_first_shape(const weivel_standard_described_type *type);

/** How many operations the first shape of the described definition holds. */
size_t written_operations_in_first_shape(const weivel_standard_description *description);

/** The description at `theirs` as this build knows it, each field past the `size` it states zero. */
weivel_standard_description written_description(const weivel_standard_description *theirs);

#endif
