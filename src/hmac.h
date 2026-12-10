#ifndef WEIVEL_STANDARD_HMAC_H
#define WEIVEL_STANDARD_HMAC_H

#include "weivel/sha256.h"

#include <stddef.h>
#include <stdint.h>

/** SHA-256 fed in pieces: begin, add any number of times, finish once. */
typedef struct weivel_standard_sha256_context {
    uint32_t state[8];
    uint8_t pending[64];
    size_t pending_length;
    uint64_t length;
} weivel_standard_sha256_context;

void weivel_standard_sha256_begin(weivel_standard_sha256_context *context);
void weivel_standard_sha256_add(weivel_standard_sha256_context *context, const void *bytes, size_t length);
void weivel_standard_sha256_finish(weivel_standard_sha256_context *context, uint8_t out[WEIVEL_STANDARD_SHA256_BYTES]);

/** HMAC-SHA256 (RFC 2104) fed in pieces; the key is read during begin alone. */
typedef struct weivel_standard_hmac_context {
    weivel_standard_sha256_context inner;
    uint8_t outer_key[64];
} weivel_standard_hmac_context;

void weivel_standard_hmac_begin(weivel_standard_hmac_context *context, const void *key, size_t key_length);
void weivel_standard_hmac_add(weivel_standard_hmac_context *context, const void *bytes, size_t length);
void weivel_standard_hmac_finish(weivel_standard_hmac_context *context, uint8_t out[WEIVEL_STANDARD_SHA256_BYTES]);

void weivel_standard_hmac_sha256(const void *key, size_t key_length, const void *bytes, size_t length,
                                 uint8_t out[WEIVEL_STANDARD_SHA256_BYTES]);

/**
 * 1 when the bytes are equal, in a time that depends on `length` alone, so how much of a guess was right never
 * shows.
 */
int weivel_standard_bytes_equal_in_constant_time(const void *left, const void *right, size_t length);

#endif
