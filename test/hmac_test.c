/**
 * @file
 * HMAC-SHA256 against the test cases of RFC 4231, whole and fed in pieces, and SHA-256 fed in pieces against the
 * one-shot digest at every split of a message spanning several blocks.
 */

#include "check.h"
#include "hmac.h"

#include "weivel/sha256.h"

#include <stdio.h>
#include <string.h>

typedef struct hmac_case {
    const char *key_hex;
    const char *data_hex;
    const char *expected_hex;
    /** RFC 4231 case 5 checks only the first 128 bits of the tag. */
    size_t compared_bytes;
} hmac_case;

static const hmac_case RFC_4231[] = {
    {"0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b0b", "4869205468657265",
     "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7", 32},
    {"4a656665", "7768617420646f2079612077616e7420666f72206e6f7468696e673f",
     "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843", 32},
    {"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
     "dddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddddd",
     "773ea91e36800e46854db8ebd09181a72959098b3ef8c122d9635514ced565fe", 32},
    {"0102030405060708090a0b0c0d0e0f10111213141516171819",
     "cdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcdcd",
     "82558a389a443c0ea4cc819899f2083a85f0faa3e578f8077a2e3ff46729665b", 32},
    {"0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c0c", "546573742057697468205472756e636174696f6e",
     "a3b6167473100ee06e0c796c2955552b", 16},
    {"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
     "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
     "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
     "54657374205573696e67204c6172676572205468616e20426c6f636b2d53697a65204b6579202d2048617368204b6579204669727374",
     "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54", 32},
    {"aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
     "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
     "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa",
     "5468697320697320612074657374207573696e672061206c6172676572207468616e20626c6f636b2d73697a65206b657920616e642061"
     "206c6172676572207468616e20626c6f636b2d73697a6520646174612e20546865206b6579206e6565647320746f20626520686173686564"
     "206265666f7265206265696e6720757365642062792074686520484d414320616c676f726974686d2e",
     "9b09ffa71b942fcb27635fbcd5b0e944bfdc63644f0713938a7f51535c3a35e2", 32}};

static unsigned digit_of(char character) {
    return character <= '9' ? (unsigned)(character - '0') : (unsigned)(character - 'a' + 10);
}

static size_t bytes_of_hex(const char *hex, unsigned char *bytes) {
    size_t length = strlen(hex) / 2;
    size_t at;
    for (at = 0; at < length; at++) {
        bytes[at] = (unsigned char)(digit_of(hex[at * 2]) * 16 + digit_of(hex[at * 2 + 1]));
    }
    return length;
}

static void matches_rfc_4231(void) {
    size_t at;
    for (at = 0; at < sizeof RFC_4231 / sizeof RFC_4231[0]; at++) {
        unsigned char key[256];
        unsigned char data[256];
        unsigned char expected[32];
        unsigned char whole[WEIVEL_STANDARD_SHA256_BYTES];
        unsigned char pieces[WEIVEL_STANDARD_SHA256_BYTES];
        size_t key_length = bytes_of_hex(RFC_4231[at].key_hex, key);
        size_t data_length = bytes_of_hex(RFC_4231[at].data_hex, data);
        weivel_standard_hmac_context context;
        bytes_of_hex(RFC_4231[at].expected_hex, expected);
        weivel_standard_hmac_sha256(key, key_length, data, data_length, whole);
        weivel_standard_hmac_begin(&context, key, key_length);
        weivel_standard_hmac_add(&context, data, data_length / 3);
        weivel_standard_hmac_add(&context, data + data_length / 3, data_length - data_length / 3);
        weivel_standard_hmac_finish(&context, pieces);
        if (memcmp(whole, expected, RFC_4231[at].compared_bytes) != 0 ||
            memcmp(pieces, expected, RFC_4231[at].compared_bytes) != 0) {
            fprintf(stderr, "RFC 4231 case %zu differs\n", at + 1);
            check_failures++;
        }
    }
}

static void a_digest_fed_in_pieces_equals_the_whole(void) {
    unsigned char message[300];
    unsigned char whole[WEIVEL_STANDARD_SHA256_BYTES];
    size_t split;
    int every_split_equal = 1;
    for (split = 0; split < sizeof message; split++) {
        message[split] = (unsigned char)(split * 7 + 3);
    }
    weivel_standard_sha256(message, sizeof message, whole);
    for (split = 0; split <= sizeof message; split++) {
        weivel_standard_sha256_context context;
        unsigned char pieces[WEIVEL_STANDARD_SHA256_BYTES];
        weivel_standard_sha256_begin(&context);
        weivel_standard_sha256_add(&context, message, split);
        weivel_standard_sha256_add(&context, message + split, sizeof message - split);
        weivel_standard_sha256_finish(&context, pieces);
        if (memcmp(whole, pieces, sizeof whole) != 0) {
            every_split_equal = 0;
        }
    }
    CHECK(every_split_equal);
}

static void tags_compare_equal_only_when_every_byte_is(void) {
    unsigned char left[32];
    unsigned char right[32];
    memset(left, 0x5A, sizeof left);
    memcpy(right, left, sizeof right);
    CHECK(weivel_standard_bytes_equal_in_constant_time(left, right, sizeof left));
    right[31] ^= 1;
    CHECK(!weivel_standard_bytes_equal_in_constant_time(left, right, sizeof left));
    right[31] ^= 1;
    right[0] ^= 0x80;
    CHECK(!weivel_standard_bytes_equal_in_constant_time(left, right, sizeof left));
}

int main(void) {
    matches_rfc_4231();
    a_digest_fed_in_pieces_equals_the_whole();
    tags_compare_equal_only_when_every_byte_is();
    return check_summary("hmac_test");
}
