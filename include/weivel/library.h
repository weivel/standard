#ifndef WEIVEL_STANDARD_LIBRARY_H
#define WEIVEL_STANDARD_LIBRARY_H

#include <stddef.h>
#include <stdint.h>

#include "weivel/core.h"
#include "weivel/standard.h"
#include "weivel/standard_api.h"

/** How a library function is called. The value 1 is retired and never reused. */
typedef enum weivel_standard_function_kind {
    /**
     * Opaque bytes in and opaque bytes out, as
     * `int32_t f(const uint8_t *input, size_t input_length, uint8_t **output, size_t *output_length)`. Status 0
     * answers the result; any other status refuses, its body, when there is one, English UTF-8 saying why. Every
     * body is the library's, freed by its `release` symbol as `void release(uint8_t *buffer)`; the input is the
     * caller's, borrowed for the call only.
     */
    WEIVEL_STANDARD_FUNCTION_BYTES = 2,
    /**
     * One service's whole definition, as `const void *f(void)`: answers a static struct of function pointers that
     * begins with its `uint32_t size` and lives until the library is unloaded. The struct's layout is the library's,
     * published in its own header; the host never reads past `size`. Its operations and their memory rules are the
     * library's too. A service that declares one declares it as its only function, and it declares no `context`,
     * since its struct carries its own. Its service may declare a `description` symbol beside its functions, so a
     * language that cannot read the header binds the struct from weivel_standard_description.
     */
    WEIVEL_STANDARD_FUNCTION_DEFINITION = 3
} weivel_standard_function_kind;

/** The facts of the calling process a library function reads, as bits of its `context`. */
typedef enum weivel_standard_context_fact {
    WEIVEL_STANDARD_CONTEXT_ENVIRONMENT = 1,
    WEIVEL_STANDARD_CONTEXT_HOME = 2,
    WEIVEL_STANDARD_CONTEXT_ARGUMENTS = 4
} weivel_standard_context_fact;

typedef struct weivel_standard_library_function {
    /** The name a plugin calls the function by. */
    const char *name;
    /** The exported C symbol that implements it. */
    const char *symbol;
    /** A weivel_standard_function_kind. */
    uint32_t kind;
    /** The facts the function reads, as weivel_standard_context_fact bits; 0 when it reads none. */
    uint32_t context;
} weivel_standard_library_function;

typedef struct weivel_standard_library_service {
    /** The service id plugins request. */
    const char *id;
    /** NULL and 0 for a service that states `"kind": "definition"`, whose one function the library's text names. */
    const weivel_standard_library_function *functions;
    size_t function_count;
    /**
     * Which revision of the service's contract the library serves, from 1, as a plugin names the one it was built with.
     * A described service's description says the same (`revision` in `weivel/description.h`), and a host loads no
     * library whose two differ.
     */
    uint32_t revision;
    /**
     * 1 for a service the library offers the host that loads it and no plugin, 0 for any other. A host binds it for
     * itself, and to a plugin it is as if nobody offered it.
     */
    uint32_t host_only;
} weivel_standard_library_service;

/**
 * A description the library publishes for plugins to implement under a capability, where it serves no definition of
 * its own: a definition no service of the library answers, whose layout a plugin providing the capability fills and
 * a language binds from the description alone. An element of `contracts`: no size, and it never grows.
 */
typedef struct weivel_standard_library_contract {
    /** The capability id a plugin implementing the contract provides, unique within the declaration. */
    const char *capability;
    /**
     * The exported symbol answering the description, as a service's `description` does; NULL in a declaration with a
     * `describedBy`, whose text describes the contract.
     */
    const char *description;
    /** Which revision of the contract the library publishes, from 1, held to the description's as a service's is. */
    uint32_t revision;
} weivel_standard_library_contract;

/**
 * A contract whose tables are made for each plugin while a host runs, described in the library's text. A host compares
 * its id and revision with the text and offers it to nobody: whoever opens a plugin's scope does. An element of
 * `madeAtRunTime`: no size, and it never grows.
 */
typedef struct weivel_standard_library_made {
    const char *id;
    uint32_t revision;
} weivel_standard_library_made;

/**
 * A C library's declaration: the name plugins import it by, its version, the symbol that frees what its bytes
 * functions return, NULL when it declares none and every service is a definition, the services its functions
 * offer, and the contracts it publishes for plugins to implement. It declares at least one service or one contract,
 * so a library that only publishes contracts has no service, and `services` and `descriptions` are NULL and
 * `service_count` 0. Everything it points at lives in `storage`, private to the standard, until
 * weivel_standard_library_release. An empty declaration has its `size` set and every other field zero, as WEIVEL_INIT
 * or a release leaves it. First shape ends at `storage`.
 */
typedef struct weivel_standard_library {
    uint32_t size;
    const char *import_name;
    const char *version;
    const char *release;
    const weivel_standard_library_service *services;
    size_t service_count;
    void *storage;
    /**
     * One per service, in the order of `services`: the exported symbol answering the service's definition described,
     * as `const weivel_standard_description *f(void)` (`weivel/description.h`), or NULL for a service that declares
     * no `description`. Only a definition's service declares one. NULL when the declaration has no service.
     */
    const char *const *descriptions;
    /** The contracts the declaration's optional `contracts` lists, in its order; NULL and 0 when it lists none. */
    const weivel_standard_library_contract *contracts;
    size_t contract_count;
    /**
     * The exported function answering the text the library's contracts are described in, as `const char *f(void)`
     * (`weivel/contracts.h`), or NULL for a declaration without a `describedBy`. Every service of the kind
     * "definition" is described there, and every contract, so neither names a function here.
     */
    const char *described_by;
    /** The contracts the declaration's optional `madeAtRunTime` lists, in its order; NULL and 0 when it lists none. */
    const weivel_standard_library_made *made_at_run_time;
    size_t made_at_run_time_count;
} weivel_standard_library;

/**
 * Reads a library declaration and checks it by the declaration's rules, answering the first field that breaks one.
 * A field the format does not define is ignored at every level, so a declaration written for a later version still
 * loads; `$schema` is one of them, as where a schema is published is no part of what a library is. How a language
 * binds the functions is the language layer's business, not the declaration's.
 *
 * @param json the document, read only during the call; it need not be NUL-terminated. Required.
 * @param library the caller's empty declaration; filled on WEIVEL_STATUS_OK, within its `size`, and left empty on
 * every other answer. Required.
 * @param refusal the caller's empty refusal, or NULL for none; filled on WEIVEL_STATUS_REFUSED with the field's
 * `path`, as `services[0].functions[1].symbol`, and on WEIVEL_STATUS_MALFORMED.
 * @return WEIVEL_STATUS_OK; WEIVEL_STATUS_REFUSED for malformed JSON (path "") or a field the rules refuse;
 * WEIVEL_STATUS_MALFORMED for a NULL json or library, a library or refusal below its first shape, or one still holding
 * an answer, which is left as it was; WEIVEL_STATUS_OUT_OF_MEMORY, with nothing allocated.
 */
WEIVEL_STANDARD_API weivel_status weivel_standard_read_library(const char *json, size_t length,
                                                               weivel_standard_library *library,
                                                               weivel_standard_refusal *refusal);

/** Frees what a declaration holds and leaves it empty with its `size` kept; a no-op for NULL or an empty one. */
WEIVEL_STANDARD_API void weivel_standard_library_release(weivel_standard_library *library);

#endif
