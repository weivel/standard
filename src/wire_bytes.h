#ifndef WEIVEL_STANDARD_WIRE_BYTES_H
#define WEIVEL_STANDARD_WIRE_BYTES_H

#include "weivel/wire.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

static inline void wire_put_u32(uint8_t *at, uint32_t value) {
    at[0] = (uint8_t)value;
    at[1] = (uint8_t)(value >> 8);
    at[2] = (uint8_t)(value >> 16);
    at[3] = (uint8_t)(value >> 24);
}

static inline void wire_put_u64(uint8_t *at, uint64_t value) {
    wire_put_u32(at, (uint32_t)value);
    wire_put_u32(at + 4, (uint32_t)(value >> 32));
}

static inline uint32_t wire_get_u32(const uint8_t *at) {
    return (uint32_t)at[0] | ((uint32_t)at[1] << 8) | ((uint32_t)at[2] << 16) | ((uint32_t)at[3] << 24);
}

static inline uint64_t wire_get_u64(const uint8_t *at) {
    return (uint64_t)wire_get_u32(at) | ((uint64_t)wire_get_u32(at + 4) << 32);
}

static inline uint64_t wire_double_bits(double value) {
    uint64_t bits;
    memcpy(&bits, &value, sizeof bits);
    return bits;
}

static inline double wire_bits_double(uint64_t bits) {
    double value;
    memcpy(&value, &bits, sizeof value);
    return value;
}

/** Grows `buffer` so `more` bytes fit past its length; 0 when they would pass `limit` or memory runs out. */
int weivel_standard_wire_buffer_reserve(weivel_standard_wire_buffer *buffer, size_t more, size_t limit,
                                        int *out_of_memory);

/** The limits a caller's sized limits come to, each zero or past its default taking the default. */
weivel_standard_wire_limits weivel_standard_wire_limits_read(const weivel_standard_wire_limits *limits);

#endif
