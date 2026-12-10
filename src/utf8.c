#include "utf8.h"

static int is_continuation(const char *text, size_t length, size_t index) {
    return index < length && ((unsigned char)text[index] & 0xC0) == 0x80;
}

/**
 * Returns how many bytes the well-formed UTF-8 sequence at index spans, or 0 when it is not
 * well-formed. Follows the table in RFC 3629: the second byte of E0, ED, F0 and F4 is narrowed so
 * overlong forms, surrogates and anything past U+10FFFF are refused.
 */
static size_t utf8_sequence_length(const char *text, size_t length, size_t index) {
    unsigned char lead = (unsigned char)text[index];
    unsigned char second_minimum = 0x80;
    unsigned char second_maximum = 0xBF;
    size_t span;
    size_t position;
    if (lead < 0x80) {
        return 1;
    }
    if (lead >= 0xC2 && lead <= 0xDF) {
        span = 2;
    } else if (lead >= 0xE0 && lead <= 0xEF) {
        span = 3;
        second_minimum = lead == 0xE0 ? 0xA0 : 0x80;
        second_maximum = lead == 0xED ? 0x9F : 0xBF;
    } else if (lead >= 0xF0 && lead <= 0xF4) {
        span = 4;
        second_minimum = lead == 0xF0 ? 0x90 : 0x80;
        second_maximum = lead == 0xF4 ? 0x8F : 0xBF;
    } else {
        return 0;
    }
    if (index + 1 >= length || (unsigned char)text[index + 1] < second_minimum ||
        (unsigned char)text[index + 1] > second_maximum) {
        return 0;
    }
    for (position = index + 2; position < index + span; position++) {
        if (!is_continuation(text, length, position)) {
            return 0;
        }
    }
    return span;
}

size_t weivel_standard_first_invalid_utf8(const char *text, size_t length) {
    size_t index = 0;
    while (index < length) {
        size_t span;
        if ((unsigned char)text[index] < 0x80) {
            index++;
            continue;
        }
        span = utf8_sequence_length(text, length, index);
        if (span == 0) {
            return index;
        }
        index += span;
    }
    return length;
}
