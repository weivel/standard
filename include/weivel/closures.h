#ifndef WEIVEL_STANDARD_CLOSURES_H
#define WEIVEL_STANDARD_CLOSURES_H

/**
 * @file
 * A C definition made at run time from its description: the struct the description lays out, each function pointer a
 * libffi closure that hands its call to one callback. A language that cannot make a C function at run time (Rust,
 * Java) serves a definition through it instead of a fixed set of trampolines, so no count of operations, parameters
 * or floating-point arguments limits what it serves beyond libffi's own. The wire engine's stand-ins are made the same
 * way (`docs/closures.md`).
 *
 * Threads. A made definition may be called from any thread, concurrently, while it is held: the closures read only
 * what make wrote, and every call reaches the callback on the caller's own thread. Make and release are each one
 * call on one thread; release must not run while a call into the definition runs or may still start.
 */

#include <stddef.h>

#include "weivel/core.h"
#include "weivel/description.h"
#include "weivel/standard.h"
#include "weivel/standard_api.h"

/** A definition made by weivel_standard_closures_make, opaque, held until weivel_standard_closures_release. */
typedef struct weivel_standard_closures weivel_standard_closures;

/**
 * What every closure of a made definition calls, on the thread that called the operation.
 *
 * @param context what make was handed, the same for every call.
 * @param operation the index of the operation called in the description's `operations`.
 * @param arguments one pointer per parameter after the context, in the description's order, each pointing at that
 * parameter's value as libffi passes it: an input as itself (a `uint32_t *` for a U32, a `double *` for an F64, a
 * `const char **` for a TEXT, a `const T **` for a POINTER), an answer as the pointer the caller handed in (a
 * `uint64_t **` for a U64 answer, a `T **` for a POINTER of STRUCT answer), whose empty place the callback fills
 * before it returns. This is a HOST_NATIVE provider's SERVE layout (`weivel/wire_engine.h`). Valid during the call
 * only. An operation taking the context alone is handed a pointer that must not be read.
 * @return the status the operation answers its caller; ignored for an operation answering NOTHING, as a release
 * does.
 */
typedef weivel_status (*weivel_standard_closures_call)(void *context, size_t operation, void **arguments);

/**
 * Makes a C definition laid out by `description`: the struct its `definition` names, zeroed, its `size` set to that
 * struct's size, its CONTEXT member, when it has one, set to `context`, and every operation's function pointer a
 * closure calling `call` with the operation's index. Runs weivel_standard_description_check first.
 *
 * The definition is valid, and may be handed to any C code as the definition the description describes, until
 * weivel_standard_closures_release. `description` must live until this returns, and nothing of it is read after. The
 * made definition holds no lock and starts no thread. Its closures are libffi's, as the platform's libffi build makes them: Linux on x86-64, x86, and AArch64 with
 * 4 KB or 16 KB pages maps no page both writable and executable (static trampolines), nor does macOS arm64 (the
 * trampoline table); Windows and every other platform map closure pages writable and executable
 * (`docs/closures.md`). Where the system forbids that, as Windows' Arbitrary Code Guard does, make is REFUSED; a policy
 * turned on after a closure was made does not stop a later make that libffi serves from pages it already mapped.
 *
 * @param description Required.
 * @param call Required.
 * @param context handed to every call, and stored in the CONTEXT member; may be NULL.
 * @param refusal the caller's empty refusal, or NULL for none: filled as weivel_standard_description_check fills it
 * when the check refuses the description, and with PLATFORM_REFUSED at path "" when make is REFUSED.
 * @param made set to the made definition on OK, else to NULL. Required.
 * @param definition set to the struct the description lays out on OK, else to NULL. Required.
 * @return WEIVEL_STATUS_OK; WEIVEL_STATUS_MALFORMED for a NULL required argument or a description the check refuses;
 * WEIVEL_STATUS_REFUSED when the system forbids the process executable memory (on Windows read from its dynamic code
 * policy, elsewhere from libffi's failure being EPERM or EACCES) or libffi cannot prepare an operation's call on this
 * platform; WEIVEL_STATUS_OUT_OF_MEMORY, a closure libffi could not allocate for any other reason included.
 */
WEIVEL_STANDARD_API weivel_status weivel_standard_closures_make(const weivel_standard_description *description,
                                                                weivel_standard_closures_call call, void *context,
                                                                weivel_standard_refusal *refusal,
                                                                weivel_standard_closures **made,
                                                                const void **definition);

/**
 * Frees a made definition, its struct and its closures; a no-op for NULL. Every call into it must have returned and
 * none may start after: a closure called after its release runs freed code, which nothing can detect, so a language
 * ends its own holders' use of the definition first.
 */
WEIVEL_STANDARD_API void weivel_standard_closures_release(weivel_standard_closures *made);

#endif
