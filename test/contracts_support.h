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

/**
 * Whether the two say the same in every field, the ones they nest included. `answered_by` is left out, since a text
 * names a function where a compiled description points at one. Prints each difference with where it is.
 */
int contracts_same_description(const char *where, const weivel_standard_description *one,
                               const weivel_standard_description *other);

#endif
