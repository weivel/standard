#ifndef WEIVEL_STANDARD_CLOSURES_INTERNAL_H
#define WEIVEL_STANDARD_CLOSURES_INTERNAL_H

#include "weivel/closures.h"

#include <ffi.h>

/** One operation's C call shape, prepared from its description. */
typedef struct weivel_standard_signature {
    ffi_cif cif;
    ffi_type **arguments;
    size_t argument_count;
    int prepared;
} weivel_standard_signature;

/**
 * One signature per operation of `description`, which the check passed; NULL when memory ran out or libffi refused
 * one, `*refused` then set to 1 for the latter. Freed with weivel_standard_signatures_free.
 */
weivel_standard_signature *weivel_standard_signatures_prepare(const weivel_standard_description *description,
                                                              int *refused);

void weivel_standard_signatures_free(weivel_standard_signature *signatures, size_t count);

/**
 * Makes the definition `description` lays out over signatures prepared from it, which the made definition borrows,
 * without checking the description again: weivel_standard_closures_make's work after the check, for a caller that
 * keeps the signatures itself, as the wire engine keeps one set per shape for all its stand-ins. On REFUSED,
 * `*refused_because`, when given, names why in a static text.
 */
weivel_status weivel_standard_closures_lay_out(const weivel_standard_description *description,
                                               const weivel_standard_signature *signatures,
                                               weivel_standard_closures_call call, void *context,
                                               weivel_standard_closures **made, void **definition,
                                               const char **refused_because);

#ifdef WEIVEL_STANDARD_TESTING
/** The closures allocated and not yet freed, counted in the testing build alone, as its allocator counts blocks. */
int64_t weivel_standard_closures_live(void);
#endif

#endif
