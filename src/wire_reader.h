#ifndef WEIVEL_STANDARD_WIRE_READER_H
#define WEIVEL_STANDARD_WIRE_READER_H

#include "wire_contract.h"
#include "wire_staged_codec.h"
#include "wire_walk.h"

#include <stddef.h>
#include <stdint.h>

/**
 * Reads a part twice over the same bytes: first measuring, with no `base`, which checks every byte and sizes what the
 * part takes, then filling the one block measured, so nothing hostile bytes say is allocated before it was checked.
 */
typedef struct wire_reader {
    const weivel_standard_wire_contract *contract;
    const uint8_t *bytes;
    size_t length;
    size_t position;
    unsigned char *base;
    size_t used;
    size_t capacity;
    size_t nodes;
    const weivel_standard_wire_handles *handles;
    weivel_standard_wire_limits limits;
    wire_failure failure;
    /** How many definitions and descriptions, not NULL, the parameter being read holds so far. */
    size_t holdings;
    /** The definitions read, resolved once the whole part has been filled; counted while measuring. */
    struct wire_deferred *deferred;
    size_t deferred_count;
    size_t deferred_capacity;
    /** How many descriptions, not NULL, the part holds so far. */
    size_t descriptions;
    /**
     * While a refusal's path is being found: the payload offset of the definition whose path is wanted, and the path
     * once a walk reached it; SIZE_MAX and NULL otherwise.
     */
    size_t locating;
    char *located;
    /** The staged form's references, when the bytes are staged rather than the wire's; NULL for the wire. */
    const wire_staged *staged;
} wire_reader;

/** A definition read but not yet resolved, since its description may lie later in its struct. */
typedef struct wire_deferred {
    /** Where it begins in the payload. */
    const uint8_t *at;
    uint32_t whose;
    uint64_t id;
    /** The sender's: how many operations its description lists, and the offered mask, `ceil(n / 8)` bytes. */
    uint32_t operations;
    const uint8_t *mask;
    void *slot;
    /** What describes it: a DEFINITION's nested description, or NULL for a DESCRIBED_DEFINITION. */
    const weivel_standard_description *description;
    /** A DESCRIBED_DEFINITION's DESCRIPTION member, where its description lies once read. */
    void *description_slot;
} wire_deferred;

typedef union widest_field {
    double number;
    void *pointer;
    uint64_t integer;
} widest_field;

int wire_is_measuring(const wire_reader *reader);

/** Takes `bytes` at the next aligned place in the block, NULL while measuring; 0 past what the part may take. */
int wire_take(wire_reader *reader, size_t bytes, void **taken, const weivel_standard_field_path *path);

int wire_take_array(wire_reader *reader, size_t count, size_t stride, void **taken,
                    const weivel_standard_field_path *path);

int wire_count_nodes(wire_reader *reader, size_t nodes, const weivel_standard_field_path *path);

int wire_read_bytes(wire_reader *reader, size_t length, const uint8_t **at, const weivel_standard_field_path *path);

int wire_read_u8(wire_reader *reader, uint8_t *value, const weivel_standard_field_path *path);

int wire_read_u32(wire_reader *reader, uint32_t *value, const weivel_standard_field_path *path);

int wire_read_u64(wire_reader *reader, uint64_t *value, const weivel_standard_field_path *path);

int wire_read_presence(wire_reader *reader, int *present, const weivel_standard_field_path *path);

/** A count the rest of the part must hold at least `smallest` bytes for each of, checked before anything is taken. */
int wire_read_count(wire_reader *reader, size_t smallest, size_t *count, const weivel_standard_field_path *path);

/** Copies `length` bytes of well-formed UTF-8 holding no NUL into the block, NUL-terminated. */
int wire_read_text_bytes(wire_reader *reader, size_t length, const char **text, const weivel_standard_field_path *path);

int wire_read_staged_count(wire_reader *reader, size_t smallest, int *present, size_t *count,
                           const weivel_standard_field_path *path);
int wire_read_text(wire_reader *reader, const char **text, const weivel_standard_field_path *path);

#endif
