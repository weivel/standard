#ifndef WEIVEL_STANDARD_TEST_CONTRACTS_SUPPORT_H
#define WEIVEL_STANDARD_TEST_CONTRACTS_SUPPORT_H

/**
 * @file
 * What the tests of the contract reader share: reading a text from `test/contracts`, and comparing two descriptions
 * field by field.
 */

#include <stddef.h>

#include "weivel/contracts.h"

/** The text named `name` under `test/contracts`, NUL-terminated and freed by the caller; ends the test when unread. */
char *contracts_fixture(const char *name);

/** A text a test puts together, its lines counted. */
typedef struct built_text {
    char *bytes;
    size_t length;
    size_t room;
} built_text;

/** Each ends the test when memory runs out. */
built_text built_begin(const char *lines);
void built_add(built_text *text, const char *format, ...);

/** Writes the last line, once, and answers the text. */
const char *built_end(built_text *text);
void built_release(built_text *text);

/**
 * Whether the two say the same in every field, the ones they nest included. `answered_by` is left out of the outermost,
 * where a text names a function and a compiled description points at one, and compared in those nested, which name none.
 * Prints each difference with where it is.
 */
int contracts_same_description(const char *where, const weivel_standard_description *one,
                               const weivel_standard_description *other);

#endif
