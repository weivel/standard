#ifndef WEIVEL_STANDARD_UTF8_H
#define WEIVEL_STANDARD_UTF8_H

#include <stddef.h>

/**
 * The offset of the first byte that starts ill-formed UTF-8, or `length` when all of it is well-formed. Follows the
 * table in RFC 3629: overlong forms, surrogates and anything past U+10FFFF are refused.
 */
size_t weivel_standard_first_invalid_utf8(const char *text, size_t length);

#endif
