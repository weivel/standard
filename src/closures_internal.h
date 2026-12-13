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

/**
 * Fills `refusal`, when given, with the PLATFORM_REFUSED of a signature libffi cannot prepare; REFUSED, or
 * OUT_OF_MEMORY.
 */
weivel_status weivel_standard_signature_refuse(weivel_standard_refusal *refusal);

/**
 * The function pointer of operation `operation` of `definition`, which `description` lays out; NULL for an operation
 * past the description's, or one the definition does not offer: NULL, or past its `size`.
 */
const void *weivel_standard_offered_function(const weivel_standard_description *description, const void *definition,
                                             size_t operation);

/** The offset of the CONTEXT member of the struct `description` lays out, or SIZE_MAX when it has none. */
size_t weivel_standard_context_offset(const weivel_standard_description *description);

/** The context `definition` holds at `context_offset`; NULL for SIZE_MAX or an offset past its `size`. */
void *weivel_standard_context_of(const void *definition, size_t context_offset);

/**
 * Calls `function` through `signature`, handing it `context`, then `arguments`, one per parameter after the context,
 * and sets `*answered` to its status, or to OK for one answering NOTHING; OUT_OF_MEMORY, the call not made, when more
 * than 64 parameters could not be gathered, else OK.
 */
weivel_status weivel_standard_signature_call(const weivel_standard_signature *signature, const void *function,
                                             void *context, void **arguments, weivel_status *answered);

#ifdef WEIVEL_STANDARD_TESTING
/** The closures allocated and not yet freed, counted in the testing build alone, as its allocator counts blocks. */
int64_t weivel_standard_closures_live(void);
#endif

#endif
