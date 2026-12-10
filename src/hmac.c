#include "hmac.h"

#include <string.h>

#define BLOCK_BYTES 64
#define INNER_PAD 0x36
#define OUTER_PAD 0x5c

void weivel_standard_hmac_begin(weivel_standard_hmac_context *context, const void *key, size_t key_length) {
    uint8_t block_key[BLOCK_BYTES];
    uint8_t inner_key[BLOCK_BYTES];
    size_t at;
    memset(block_key, 0, sizeof block_key);
    if (key_length > BLOCK_BYTES) {
        weivel_standard_sha256(key, key_length, block_key);
    } else if (key_length > 0) {
        memcpy(block_key, key, key_length);
    }
    for (at = 0; at < BLOCK_BYTES; at++) {
        inner_key[at] = (uint8_t)(block_key[at] ^ INNER_PAD);
        context->outer_key[at] = (uint8_t)(block_key[at] ^ OUTER_PAD);
    }
    weivel_standard_sha256_begin(&context->inner);
    weivel_standard_sha256_add(&context->inner, inner_key, sizeof inner_key);
    memset(block_key, 0, sizeof block_key);
    memset(inner_key, 0, sizeof inner_key);
}

void weivel_standard_hmac_add(weivel_standard_hmac_context *context, const void *bytes, size_t length) {
    weivel_standard_sha256_add(&context->inner, bytes, length);
}

void weivel_standard_hmac_finish(weivel_standard_hmac_context *context, uint8_t out[WEIVEL_STANDARD_SHA256_BYTES]) {
    weivel_standard_sha256_context outer;
    uint8_t inner_digest[WEIVEL_STANDARD_SHA256_BYTES];
    weivel_standard_sha256_finish(&context->inner, inner_digest);
    weivel_standard_sha256_begin(&outer);
    weivel_standard_sha256_add(&outer, context->outer_key, sizeof context->outer_key);
    weivel_standard_sha256_add(&outer, inner_digest, sizeof inner_digest);
    weivel_standard_sha256_finish(&outer, out);
    memset(context, 0, sizeof *context);
}

void weivel_standard_hmac_sha256(const void *key, size_t key_length, const void *bytes, size_t length,
                                 uint8_t out[WEIVEL_STANDARD_SHA256_BYTES]) {
    weivel_standard_hmac_context context;
    weivel_standard_hmac_begin(&context, key, key_length);
    weivel_standard_hmac_add(&context, bytes, length);
    weivel_standard_hmac_finish(&context, out);
}

int weivel_standard_bytes_equal_in_constant_time(const void *left, const void *right, size_t length) {
    const volatile uint8_t *first = left;
    const volatile uint8_t *second = right;
    volatile uint8_t difference = 0;
    size_t at;
    for (at = 0; at < length; at++) {
        difference |= (uint8_t)(first[at] ^ second[at]);
    }
    return difference == 0;
}
