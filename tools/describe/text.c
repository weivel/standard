#include "reading.h"

#include <string.h>

char *describe_copy_text(const char *text) {
    size_t length = strlen(text);
    char *copy = weivel_standard_memory_allocate(length + 1);
    if (copy != NULL) {
        memcpy(copy, text, length + 1);
    }
    return copy;
}
