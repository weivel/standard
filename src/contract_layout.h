#ifndef WEIVEL_STANDARD_CONTRACT_LAYOUT_H
#define WEIVEL_STANDARD_CONTRACT_LAYOUT_H

#include "weivel/core.h"

#include "contract_nesting.h"

/**
 * Lays the definition's structs out for this platform: every offset and size, and each first shape, which until now was
 * the number of members, or of operations, counted into it. REFUSED, with `*why`, for a struct that cannot be laid out
 * or holds others deeper than WEIVEL_STANDARD_CONTRACT_HELD_LIMIT; OUT_OF_MEMORY.
 */
weivel_status contract_lay_out(const contract_definition *definition, const char **why);

#endif
