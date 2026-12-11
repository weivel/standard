#ifndef WEIVEL_STANDARD_WIRE_STAGED_CODEC_H
#define WEIVEL_STANDARD_WIRE_STAGED_CODEC_H

#include "weivel/wire.h"
#include <stddef.h>
#include <stdint.h>

/**
 * @file
 * The staged form (`weivel/wire_staged.h`) read into and written from C memory by the wire's own walk, since the two
 * forms differ only in a TEXT's, TEXTS' and BYTES' NULL, a definition's and a description's reference, and a held
 * answer's id, which the staged form leaves out. The handles map references to what they name, as they map ids on the
 * wire: a definition is named with WEIVEL_STANDARD_WIRE_SENDERS and its reference, and found by its reference.
 */

/** How a staged description's reference is named and found. */
typedef struct wire_staged {
    void *context;
    /** Names the reference a description, never NULL, is staged as. */
    weivel_status (*identify_description)(void *context, const weivel_standard_description *description,
                                          uint64_t *reference);
    /** Finds the description a reference, never 0, names; it must outlive what the decode filled. */
    weivel_status (*find_description)(void *context, uint64_t reference,
                                      const weivel_standard_description **description);
} wire_staged;

/** As weivel_standard_wire_encode, writing the staged form. */
weivel_status wire_staged_encode(const weivel_standard_wire_contract *contract, size_t operation,
                                 weivel_standard_wire_part part, void *const *arguments,
                                 const weivel_standard_wire_handles *handles, const wire_staged *staged,
                                 const weivel_standard_wire_limits *limits, weivel_standard_wire_buffer *buffer,
                                 weivel_standard_refusal *refusal);

/** As weivel_standard_wire_decode, reading the staged form. */
weivel_status wire_staged_decode(const weivel_standard_wire_contract *contract, size_t operation,
                                 weivel_standard_wire_part part, const uint8_t *bytes, size_t length,
                                 void *const *arguments, const weivel_standard_wire_handles *handles,
                                 const wire_staged *staged, const weivel_standard_wire_limits *limits,
                                 void **storages, weivel_standard_refusal *refusal);

#endif
