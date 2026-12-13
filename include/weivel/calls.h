#ifndef WEIVEL_STANDARD_CALLS_H
#define WEIVEL_STANDARD_CALLS_H

/**
 * @file
 * Calling an operation of a C definition laid out by a description, handed the native arguments, so a language that
 * cannot type a C call at run time (Rust, Java) calls any operation through one function instead of a fixed set of
 * typed calls, and no count of parameters or floating-point arguments limits what it calls beyond libffi's own. It is
 * the calling direction of `weivel/closures.h`, and has its shape: make prepares a description's calls once, invoke
 * calls one operation of any definition the description lays out, release frees what make prepared. Its arguments are
 * laid out as a closure's callback receives them, so a callback may hand its own arguments on to invoke unchanged. The
 * wire engine calls the definitions it serves through the same code (`docs/closures.md`).
 *
 * Threads. Prepared calls may be invoked from any thread, concurrently, while they are held: invoke reads only what make
 * wrote, and runs the operation on the caller's own thread. Make and release are each one call on one thread; release
 * must not run while an invoke runs or may still start.
 */

#include <stddef.h>

#include "weivel/core.h"
#include "weivel/description.h"
#include "weivel/standard.h"
#include "weivel/standard_api.h"

/** A description's calls prepared by weivel_standard_calls_make, opaque, held until weivel_standard_calls_release. */
typedef struct weivel_standard_calls weivel_standard_calls;

/**
 * Prepares the C call of every operation of `description`, once, for any number of invokes on any definition it lays
 * out. Runs weivel_standard_description_check first. `description` must outlive the prepared calls. They hold no lock,
 * start no thread and map no executable memory.
 *
 * @param description Required.
 * @param refusal the caller's empty refusal, or NULL for none: filled as weivel_standard_description_check fills it
 * when the check refuses the description, and with PLATFORM_REFUSED at path "" when libffi cannot prepare an
 * operation's call on this platform.
 * @param made set to the prepared calls on OK, else to NULL. Required.
 * @return WEIVEL_STATUS_OK; WEIVEL_STATUS_MALFORMED for a NULL required argument or a description the check refuses;
 * WEIVEL_STATUS_REFUSED when libffi cannot prepare an operation's call on this platform; WEIVEL_STATUS_OUT_OF_MEMORY.
 */
WEIVEL_STANDARD_API weivel_status weivel_standard_calls_make(const weivel_standard_description *description,
                                                             weivel_standard_refusal *refusal,
                                                             weivel_standard_calls **made);

/**
 * Calls operation `operation` of `definition`, handing it the definition's context first, then `arguments`, and
 * answers what it returned in `*answered`.
 *
 * The context is the definition's CONTEXT member, as a definition made by weivel_standard_closures_make holds it, or
 * NULL when its struct has none. An operation the definition does not offer, its function pointer NULL or past the
 * definition's `size` (a definition built against an older, shorter struct), is refused without a call, as the wire
 * engine reads the operations a definition offers.
 *
 * @param calls the calls prepared from the description that lays `definition` out. Required.
 * @param definition the definition called, whose struct begins with its `size`. Required.
 * @param operation the operation's index in the description's `operations`, a release included.
 * @param arguments one pointer per parameter after the context, in the description's order, laid out as
 * weivel_standard_closures_call receives them: each points at that parameter's value, an input as itself (a
 * `uint32_t *` for a U32, a `double *` for an F64, a `const char **` for a TEXT, a `const T **` for a POINTER), an
 * answer as the pointer handed to the operation (a `uint64_t **` for a U64 answer), whose place the operation fills.
 * Required, and each pointer in it non-NULL, when the operation takes a parameter after the context; may be NULL for
 * one taking the context alone. Read during the call only.
 * @param answered set to the status the operation returned on OK, to WEIVEL_STATUS_OK for an operation answering
 * NOTHING, as a release does, and to the returned status otherwise. Required.
 * @return WEIVEL_STATUS_OK when the operation was called; WEIVEL_STATUS_MALFORMED for a NULL required argument, a NULL
 * pointer among the arguments, or `operation` past the description's operations; WEIVEL_STATUS_REFUSED for an
 * operation the definition does not offer; WEIVEL_STATUS_OUT_OF_MEMORY when the call of an operation of more than 64
 * parameters could not gather them.
 */
WEIVEL_STANDARD_API weivel_status weivel_standard_calls_invoke(const weivel_standard_calls *calls,
                                                               const void *definition, size_t operation,
                                                               void **arguments, weivel_status *answered);

/** Frees prepared calls; a no-op for NULL. Every invoke through them must have returned and none may start after. */
WEIVEL_STANDARD_API void weivel_standard_calls_release(weivel_standard_calls *calls);

#endif
