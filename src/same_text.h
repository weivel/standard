#ifndef WEIVEL_STANDARD_SAME_TEXT_H
#define WEIVEL_STANDARD_SAME_TEXT_H

#include <string.h>

/** Whether two texts are the same, most that differ told apart by their first byte without a call. */
static inline int same_text(const char *one, const char *other) {
    return one[0] == other[0] && strcmp(one, other) == 0;
}

#endif
