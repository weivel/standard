#include "wire_reader.h"
#include "weivel/wire_staged.h"

#include "wire_bytes.h"

#include <string.h>

int wire_is_measuring(const wire_reader *reader) {
    return reader->base == NULL;
}

/** Takes `bytes` at the next aligned place in the block, NULL while measuring; 0 past what the part may take. */
int wire_take(wire_reader *reader, size_t bytes, void **taken, const weivel_standard_field_path *path) {
    size_t alignment = sizeof(widest_field);
    size_t start = (reader->used + alignment - 1) / alignment * alignment;
    *taken = NULL;
    if (start < reader->used || start > reader->capacity || bytes > reader->capacity - start) {
        return weivel_standard_wire_fail(&reader->failure, path, "the part takes more memory than the limit");
    }
    if (!wire_is_measuring(reader)) {
        *taken = reader->base + start;
    }
    reader->used = start + bytes;
    return 1;
}

int wire_take_array(wire_reader *reader, size_t count, size_t stride, void **taken,
                      const weivel_standard_field_path *path) {
    if (stride != 0 && count > SIZE_MAX / stride) {
        return weivel_standard_wire_fail(&reader->failure, path, "the part takes more memory than the limit");
    }
    return wire_take(reader, count * stride, taken, path);
}

int wire_count_nodes(wire_reader *reader, size_t nodes, const weivel_standard_field_path *path) {
    if (nodes > reader->limits.nodes - reader->nodes) {
        return weivel_standard_wire_fail(&reader->failure, path, "the part holds more nodes than the limit");
    }
    reader->nodes += nodes;
    return 1;
}

int wire_read_bytes(wire_reader *reader, size_t length, const uint8_t **at, const weivel_standard_field_path *path) {
    *at = NULL;
    if (length > reader->length - reader->position) {
        return weivel_standard_wire_fail(&reader->failure, path, "the bytes end before what they say follows");
    }
    *at = reader->bytes + reader->position;
    reader->position += length;
    return 1;
}

int wire_read_u8(wire_reader *reader, uint8_t *value, const weivel_standard_field_path *path) {
    const uint8_t *at = NULL;
    *value = 0;
    if (!wire_read_bytes(reader, 1, &at, path)) {
        return 0;
    }
    *value = at[0];
    return 1;
}

int wire_read_u32(wire_reader *reader, uint32_t *value, const weivel_standard_field_path *path) {
    const uint8_t *at = NULL;
    *value = 0;
    if (!wire_read_bytes(reader, 4, &at, path)) {
        return 0;
    }
    *value = wire_get_u32(at);
    return 1;
}

int wire_read_u64(wire_reader *reader, uint64_t *value, const weivel_standard_field_path *path) {
    const uint8_t *at = NULL;
    *value = 0;
    if (!wire_read_bytes(reader, 8, &at, path)) {
        return 0;
    }
    *value = wire_get_u64(at);
    return 1;
}

int wire_read_presence(wire_reader *reader, int *present, const weivel_standard_field_path *path) {
    uint8_t byte = 0;
    *present = 0;
    if (!wire_read_u8(reader, &byte, path)) {
        return 0;
    }
    if (byte > 1) {
        return weivel_standard_wire_fail(&reader->failure, path, "a presence byte is neither 0 nor 1");
    }
    *present = byte;
    return 1;
}

/** A count the rest of the part must hold at least `smallest` bytes for each of, checked before anything is taken. */
int wire_read_count(wire_reader *reader, size_t smallest, size_t *count, const weivel_standard_field_path *path) {
    uint32_t read = 0;
    *count = 0;
    if (!wire_read_u32(reader, &read, path)) {
        return 0;
    }
    if (smallest != 0 && read > (reader->length - reader->position) / smallest) {
        return weivel_standard_wire_fail(&reader->failure, path, "a count says more than the bytes left hold");
    }
    *count = read;
    return 1;
}

/** Copies `length` bytes of well-formed UTF-8 holding no NUL into the block, NUL-terminated. */
int wire_read_text_bytes(wire_reader *reader, size_t length, const char **text,
                           const weivel_standard_field_path *path) {
    const uint8_t *at = NULL;
    void *taken = NULL;
    if (length == SIZE_MAX || !wire_read_bytes(reader, length, &at, path)) {
        return length == SIZE_MAX ? weivel_standard_wire_fail(&reader->failure, path, "a text is too long") : 0;
    }
    if (wire_is_measuring(reader) && !weivel_standard_wire_text_is_clean((const char *)at, length)) {
        return weivel_standard_wire_fail(&reader->failure, path, "a text holds NUL or ill-formed UTF-8");
    }
    if (!wire_take(reader, length + 1, &taken, path)) {
        return 0;
    }
    if (taken != NULL) {
        memcpy(taken, at, length);
        ((char *)taken)[length] = '\0';
    }
    *text = taken;
    return 1;
}

/** A staged TEXT, TEXTS or BYTES length or count: answers 0 for the NULL sentinel, so `*present` is 0. */
int wire_read_staged_count(wire_reader *reader, size_t smallest, int *present, size_t *count,
                           const weivel_standard_field_path *path) {
    uint32_t read = 0;
    *present = 0;
    *count = 0;
    if (!wire_read_u32(reader, &read, path)) {
        return 0;
    }
    if (read == WEIVEL_STANDARD_WIRE_STAGED_NULL) {
        return 1;
    }
    if (smallest != 0 && read > (reader->length - reader->position) / smallest) {
        return weivel_standard_wire_fail(&reader->failure, path, "a count says more than the bytes left hold");
    }
    *present = 1;
    *count = read;
    return 1;
}

int wire_read_text(wire_reader *reader, const char **text, const weivel_standard_field_path *path) {
    int present = 0;
    size_t length = 0;
    *text = NULL;
    if (reader->staged != NULL) {
        if (!wire_read_staged_count(reader, 1, &present, &length, path)) {
            return 0;
        }
        return !present || (wire_count_nodes(reader, 1, path) && wire_read_text_bytes(reader, length, text, path));
    }
    if (!wire_read_presence(reader, &present, path)) {
        return 0;
    }
    if (!present) {
        return 1;
    }
    return wire_count_nodes(reader, 1, path) && wire_read_count(reader, 1, &length, path) &&
           wire_read_text_bytes(reader, length, text, path);
}

