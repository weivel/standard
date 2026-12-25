#ifndef WEIVEL_CONTRACTS_COMPARED_H
#define WEIVEL_CONTRACTS_COMPARED_H

/**
 * @file
 * Whether two descriptions of one definition say the same, for the tools that copy a contract from one text into
 * another and must never choose silently between two that differ.
 */

#include "written.h"

/** One description, and who names the contracts its nested definitions are. */
typedef struct compared_side {
    const weivel_standard_description *description;
    written_origin origin;
    void *context;
} compared_side;

/**
 * NULL when both hold the same operations, structs, enums and nested definitions, a nested one at the same id and
 * revision; else the name of the first of them that only one holds or that differs. The revisions of the two themselves
 * are the caller's to compare. Structs and enums may stand in another order, which changes no layout and no call.
 */
const char *compared_difference(const compared_side *one, const compared_side *other);

#endif
