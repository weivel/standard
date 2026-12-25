#if defined(_MSC_VER)
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "described.h"

#include <stdlib.h>
#include <string.h>

#define MOST_BYTES (32 * 1024)

/** The text of described.contracts, whose source the build writes. */
extern const char *described_text(void);

/** A text made once by its first call; a change that finds nothing ends the program, since the fixture is wrong. */
typedef struct variant {
    char bytes[MOST_BYTES];
} variant;

static void replace(variant *made, const char *from, const char *to) {
    char *at = strstr(made->bytes, from);
    size_t length = strlen(made->bytes);
    if (at == NULL || length + strlen(to) >= sizeof made->bytes) {
        abort();
    }
    memmove(at + strlen(to), at + strlen(from), length - (size_t)(at - made->bytes) - strlen(from) + 1);
    memcpy(at, to, strlen(to));
}

/** 1 when the variant is still to be made, its bytes then the library's own text. */
static int begin(variant *made) {
    const char *text = described_text();
    if (made->bytes[0] != '\0' || strlen(text) >= sizeof made->bytes) {
        return 0;
    }
    strcpy(made->bytes, text);
    return 1;
}

const char *described_contracts(void) {
    return described_text();
}

const char *described_without_halve_contracts(void) {
    static variant made;
    if (begin(&made)) {
        replace(&made, "answered-by described_mirror_definition", "answered-by described_mirror_without_halve_definition");
    }
    return made.bytes;
}

const char *described_broken_count_contracts(void) {
    static variant made;
    if (begin(&made)) {
        replace(&made, "member steps array u64 - step_count -", "member steps array u64 - step_total -");
    }
    return made.bytes;
}

/** Makes every line from `line` on one a reader passes over, up to `end`, so the last line still counts right. */
static void pass_over(char *line, const char *end) {
    while (line < end) {
        char *next = strchr(line, '\n') + 1;
        memset(line, 'x', (size_t)(next - line - 1));
        memcpy(line, "? ", 2);
        line = next;
    }
}

const char *described_broken_definition_contracts(void) {
    static variant made;
    if (begin(&made)) {
        char *counter = strstr(made.bytes, "definition described_counter");
        pass_over(counter, strstr(counter, "\ncontract ") + 1);
    }
    return made.bytes;
}

const char *described_published_contracts(void) {
    static variant made;
    if (begin(&made)) {
        pass_over(strstr(made.bytes, "contract described-mirror"), strstr(made.bytes, "contract described.mirroring"));
    }
    return made.bytes;
}

const char *described_both_published_contracts(void) {
    static variant made;
    if (begin(&made)) {
        pass_over(strstr(made.bytes, "contract described-mirror"), strstr(made.bytes, "contract described-walker"));
        replace(&made, "contract described-walker", "contract described.walking");
        replace(&made, "answered-by described_walker_definition", "provided-by-plugins");
    }
    return made.bytes;
}

const char *described_swapped_contracts(void) {
    static variant made;
    if (begin(&made)) {
        replace(&made, "answered-by described_mirror_definition", "answered-by to_be_swapped");
        replace(&made, "answered-by described_walker_definition", "answered-by described_mirror_definition");
        replace(&made, "answered-by to_be_swapped", "answered-by described_walker_definition");
    }
    return made.bytes;
}

const char *described_misnamed_contracts(void) {
    static variant made;
    if (begin(&made)) {
        replace(&made, "answered-by described_walker_definition", "answered-by described_walker_defintion");
    }
    return made.bytes;
}

const char *described_one_address_contracts(void) {
    static variant made;
    if (begin(&made)) {
        replace(&made, "provided-by-plugins", "answered-by described_mirror_again");
    }
    return made.bytes;
}

const char *described_cut_off_contracts(void) {
    static variant made;
    if (begin(&made)) {
        *strstr(made.bytes, "contract described.mirroring") = '\0';
    }
    return made.bytes;
}

const char *described_newer_contracts(void) {
    static variant made;
    if (begin(&made)) {
        replace(&made, "weivel-contracts 1", "weivel-contracts 2");
    }
    return made.bytes;
}
