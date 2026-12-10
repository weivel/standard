#include "wire_bytes.h"

#include "allocation.h"
#include "sized.h"

#include <stddef.h>

#define BUFFER_FIRST_SHAPE (offsetof(weivel_standard_wire_buffer, capacity) + sizeof(size_t))
#define HEADER_FIRST_SHAPE (offsetof(weivel_standard_wire_header, status) + sizeof(uint32_t))
#define LIMITS_FIRST_SHAPE (offsetof(weivel_standard_wire_limits, depth) + sizeof(uint32_t))
#define LENGTH_PREFIX_SIZE 4u
#define FIRST_CAPACITY 256u

static size_t default_when_unset(size_t value, size_t default_value) {
    return value == 0 || value > default_value ? default_value : value;
}

weivel_standard_wire_limits weivel_standard_wire_limits_read(const weivel_standard_wire_limits *limits) {
    weivel_standard_wire_limits read;
    memset(&read, 0, sizeof read);
    if (limits != NULL && limits->size >= LIMITS_FIRST_SHAPE) {
        weivel_standard_sized_read(&read, sizeof read, limits);
    }
    read.size = (uint32_t)sizeof read;
    read.frame_bytes = default_when_unset(read.frame_bytes, WEIVEL_STANDARD_WIRE_FRAME_LIMIT);
    read.nodes = default_when_unset(read.nodes, WEIVEL_STANDARD_WIRE_NODE_LIMIT);
    read.memory_bytes = default_when_unset(read.memory_bytes, WEIVEL_STANDARD_WIRE_MEMORY_LIMIT);
    read.depth = (uint32_t)default_when_unset(read.depth, WEIVEL_STANDARD_WIRE_DEPTH_LIMIT);
    return read;
}

static int buffer_usable(const weivel_standard_wire_buffer *buffer) {
    return buffer != NULL && buffer->size >= BUFFER_FIRST_SHAPE && buffer->length <= buffer->capacity &&
           (buffer->bytes != NULL || buffer->capacity == 0);
}

int weivel_standard_wire_buffer_reserve(weivel_standard_wire_buffer *buffer, size_t more, size_t limit,
                                        int *out_of_memory) {
    size_t wanted;
    size_t capacity;
    uint8_t *grown;
    if (more > limit || buffer->length > limit - more) {
        return 0;
    }
    wanted = buffer->length + more;
    if (wanted <= buffer->capacity) {
        return 1;
    }
    capacity = buffer->capacity < FIRST_CAPACITY ? FIRST_CAPACITY : buffer->capacity;
    while (capacity < wanted) {
        capacity = capacity > limit / 2 ? limit : capacity * 2;
    }
    grown = weivel_standard_memory_reallocate(buffer->bytes, capacity);
    if (grown == NULL) {
        *out_of_memory = 1;
        return 0;
    }
    buffer->bytes = grown;
    buffer->capacity = capacity;
    return 1;
}

void weivel_standard_wire_buffer_release(weivel_standard_wire_buffer *buffer) {
    if (buffer == NULL || buffer->size < BUFFER_FIRST_SHAPE) {
        return;
    }
    weivel_standard_memory_release(buffer->bytes);
    buffer->bytes = NULL;
    buffer->length = 0;
    buffer->capacity = 0;
}

static int is_published_kind(uint32_t kind) {
    return kind >= WEIVEL_STANDARD_WIRE_CALL && kind <= WEIVEL_STANDARD_WIRE_KIND_LAST;
}

weivel_status weivel_standard_wire_frame_begin(weivel_standard_wire_buffer *buffer,
                                               const weivel_standard_wire_header *header) {
    weivel_standard_wire_header read;
    int out_of_memory = 0;
    uint8_t *at;
    if (!buffer_usable(buffer) || header == NULL || header->size < HEADER_FIRST_SHAPE) {
        return WEIVEL_STATUS_MALFORMED;
    }
    weivel_standard_sized_read(&read, sizeof read, header);
    if (!is_published_kind(read.kind)) {
        return WEIVEL_STATUS_MALFORMED;
    }
    if (!weivel_standard_wire_buffer_reserve(buffer, WEIVEL_STANDARD_WIRE_HEADER_SIZE, SIZE_MAX, &out_of_memory)) {
        return out_of_memory ? WEIVEL_STATUS_OUT_OF_MEMORY : WEIVEL_STATUS_MALFORMED;
    }
    at = buffer->bytes + buffer->length;
    wire_put_u32(at, 0);
    wire_put_u32(at + 4, read.kind);
    wire_put_u64(at + 8, read.call);
    wire_put_u32(at + 16, read.operation);
    wire_put_u32(at + 20, read.status);
    buffer->length += WEIVEL_STANDARD_WIRE_HEADER_SIZE;
    return WEIVEL_STATUS_OK;
}

weivel_status weivel_standard_wire_frame_end(weivel_standard_wire_buffer *buffer, size_t start,
                                             const weivel_standard_wire_limits *limits) {
    weivel_standard_wire_limits read = weivel_standard_wire_limits_read(limits);
    size_t frame_length;
    if (!buffer_usable(buffer) || start > buffer->length ||
        buffer->length - start < WEIVEL_STANDARD_WIRE_HEADER_SIZE) {
        return WEIVEL_STATUS_MALFORMED;
    }
    frame_length = buffer->length - start;
    if (frame_length > read.frame_bytes || frame_length - LENGTH_PREFIX_SIZE > UINT32_MAX) {
        return WEIVEL_STATUS_MALFORMED;
    }
    wire_put_u32(buffer->bytes + start, (uint32_t)(frame_length - LENGTH_PREFIX_SIZE));
    return WEIVEL_STATUS_OK;
}

weivel_status weivel_standard_wire_frame_parse(const uint8_t *bytes, size_t length,
                                               weivel_standard_wire_header *header, const uint8_t **payload,
                                               size_t *payload_length) {
    weivel_standard_wire_header read;
    if (bytes == NULL || header == NULL || payload == NULL || payload_length == NULL ||
        header->size < HEADER_FIRST_SHAPE || length < WEIVEL_STANDARD_WIRE_HEADER_SIZE ||
        wire_get_u32(bytes) != length - LENGTH_PREFIX_SIZE) {
        return WEIVEL_STATUS_MALFORMED;
    }
    read.size = (uint32_t)sizeof read;
    read.kind = wire_get_u32(bytes + 4);
    read.call = wire_get_u64(bytes + 8);
    read.operation = wire_get_u32(bytes + 16);
    read.status = wire_get_u32(bytes + 20);
    if (!is_published_kind(read.kind)) {
        return WEIVEL_STATUS_MALFORMED;
    }
    weivel_standard_sized_write(header, &read, sizeof read);
    *payload_length = length - WEIVEL_STANDARD_WIRE_HEADER_SIZE;
    *payload = *payload_length == 0 ? NULL : bytes + WEIVEL_STANDARD_WIRE_HEADER_SIZE;
    return WEIVEL_STATUS_OK;
}
