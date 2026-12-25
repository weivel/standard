#include "apart.h"

#include <stdio.h>
#include <string.h>

static void end_line(apart_watch *watch) {
    watch->line[watch->length] = '\0';
    if (strncmp(watch->line, "line ", 5) == 0) {
        memcpy(watch->last, watch->line, watch->length + 1);
    }
    watch->length = 0;
}

void apart_pass_on(apart_watch *watch, const char *bytes, size_t length) {
    size_t at;
    fwrite(bytes, 1, length, stdout);
    fflush(stdout);
    for (at = 0; at < length; at++) {
        if (bytes[at] == '\n') {
            end_line(watch);
        } else if (watch->length < sizeof watch->line - 1 && bytes[at] != '\r') {
            watch->line[watch->length++] = bytes[at];
        }
    }
}

static void tell_the_cause(void) {
    fprintf(stderr, "Most often the library lays a struct out otherwise than its text says: compare its layout with "
                    "`weivel-library layout` first. Else the fault is inside that operation or a release after it.\n");
}

static void tell_where(const apart_watch *watch) {
    fprintf(stderr, "%s", watch->last[0] == '\0' ? "weivel-library: before the first call" : watch->last);
}

int run_apart(apart_work work, void *context, unsigned seconds, int failed) {
    apart_watch watch = {{0}, 0, {0}};
    unsigned long code = 0;
    switch (apart_run(work, context, seconds, &watch, &code)) {
    case APART_ENDED:
        if (code >= APART_EXIT(0) && code < APART_EXIT(APART_ANSWERS)) {
            return (int)(code - APART_EXIT(0));
        }
        tell_where(&watch);
        fprintf(stderr, ": the library ended the program, with the code %lu (0x%lx).\n", code, code);
        tell_the_cause();
        return failed;
    case APART_HUNG:
        tell_where(&watch);
        fprintf(stderr, ": nothing came back for %u seconds, so the program was ended. An operation that may take longer "
                        "needs `--wait <seconds>`.\n",
                seconds);
        tell_the_cause();
        return failed;
    default:
        fprintf(stderr, "weivel-library: the library cannot be run in a process of its own\n");
        return failed;
    }
}
