#ifndef WEIVEL_STANDARD_CONTRACT_NESTING_H
#define WEIVEL_STANDARD_CONTRACT_NESTING_H

/**
 * @file
 * Which definitions of a contract nest which, worked out from the names their members and parameters hold, before
 * anything follows a description into the ones it nests.
 */

#include <stddef.h>

#include "weivel/description.h"

#include "contract_lines.h"

/** One definition of a contract, in the text's order: `lines` is how many its own part of the text has. */
typedef struct contract_definition {
    weivel_standard_description *description;
    size_t line;
    size_t lines;
    size_t operations_in_first_shape;
    /** The contract a nested one was copied from, NULL for none. */
    const char *origin;
} contract_definition;

/** Hands out `count` zeroed items that live as long as the descriptions; NULL when memory runs out. */
typedef void *(*contract_take)(void *context, size_t count, size_t size);

/**
 * Sets the `definitions` of every one of `count` definitions, the first being the contract's own. Refuses a circle, a
 * nesting too deep, a definition standing in another place than the walk reaches it in or reached by nothing, and a
 * contract of more than WEIVEL_STANDARD_CONTRACT_LINE_LIMIT lines.
 */
int contract_nest(contract_text *text, const contract_definition *definitions, size_t count, contract_take take,
                  void *context);

#endif
