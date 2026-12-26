#ifndef WEIVEL_LIBRARY_LIBRARY_H
#define WEIVEL_LIBRARY_LIBRARY_H

/**
 * @file
 * What weivel-library does, each command apart from its command line. Each answers 1, or 0 with `why` saying what is
 * wrong and what to do, or `failed` when memory ran out; what a command makes goes into the empty `text`.
 */

#include "carried.h"
#include "weivel/contracts.h"
#include "written.h"

/**
 * Checks a built library as a host does when it loads one, and what a host cannot: that the declaration and the text
 * agree, that every function either names is exported, that each table has the size the text gives it and answers one
 * contract, and that each contract of the standard's, nested or not, holds what the standard's own does.
 */
int library_check(const carried_library *carried, written_text *why);

/** Every size and offset of the contracts on this machine, a line each; 0 when memory ran out. */
int library_layout(const weivel_standard_contracts *contracts, written_text *text);

/** The same of the standard's own structs an author needs, and the numbers its words and enums stand for. */
int library_layout_of_the_standard(written_text *text);

/** A type and the header declaring it, as an `#include` names that between its quotes. */
typedef struct declared_elsewhere {
    const char *header;
    const char *type;
} declared_elsewhere;

/** What a made header leaves to other headers; `status` is what operations answer, NULLs for weivel's own. */
typedef struct header_request {
    const declared_elsewhere *types;
    size_t type_count;
    declared_elsewhere status;
} header_request;

/**
 * A C header declaring the contracts, which weivel-describe reads back as the same text when each struct stands in the
 * text after those it needs, as C asks. What the standard's headers declare is included and not declared again, and so
 * is each type of `request` with every struct and handle it is made of, since the header declaring it cannot do without
 * those; an enum stays unless the request names it. A compiler refuses the made header when one of them, or the status,
 * is laid out or numbered otherwise than the text says.
 */
int library_header(const weivel_standard_contracts *contracts, const header_request *request, written_text *text,
                   written_text *why);

#endif
