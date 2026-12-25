#include "apart.h"

#include <stdlib.h>
#include <string.h>

static void end_line(apart_watch *watch) {
    watch->line[watch->length] = '\0';
    if (strncmp(watch->line, "line ", 5) == 0) {
        memcpy(watch->last, watch->line, watch->length + 1);
    }
    watch->length = 0;
}

static void hear_lines(apart_watch *watch, const char *bytes, size_t length) {
    size_t at;
    for (at = 0; at < length; at++) {
        if (bytes[at] == '\n') {
            end_line(watch);
        } else if (watch->length < sizeof watch->line - 1 && bytes[at] != '\r') {
            watch->line[watch->length++] = bytes[at];
        }
    }
}

static void keep_the_last(apart_watch *watch, const char *bytes, size_t length) {
    size_t taken = length < APART_KEPT ? length : APART_KEPT;
    size_t kept = watch->printed_length + taken > APART_KEPT ? APART_KEPT - taken : watch->printed_length;
    memmove(watch->printed, watch->printed + watch->printed_length - kept, kept);
    memcpy(watch->printed + kept, bytes + length - taken, taken);
    watch->printed_length = kept + taken;
    watch->printed_in_all += length;
}

static void pass_on(FILE *to, const char *bytes, size_t length) {
    fwrite(bytes, 1, length, to);
    fflush(to);
}

int apart_hear(apart_watch *watch, apart_channel channel, const char *bytes, size_t length) {
    switch (channel) {
    case APART_TOLD:
        pass_on(stdout, bytes, length);
        hear_lines(watch, bytes, length);
        return length > 0;
    case APART_FAULTS:
        pass_on(stderr, bytes, length);
        return length > 0;
    case APART_LIBRARY:
        keep_the_last(watch, bytes, length);
        return 0;
    default:
        watch->answered = length > 0 ? (int)(unsigned char)bytes[length - 1] : watch->answered;
        return length > 0;
    }
}

void apart_work_here(apart_work work, void *context, FILE *const *channels) {
    const apart_streams streams = {channels[APART_TOLD], channels[APART_FAULTS]};
    int answered;
    setvbuf(channels[APART_FAULTS], NULL, _IONBF, 0);
    answered = work(context, &streams);
    fflush(NULL);
    fputc(answered, channels[APART_ANSWER]);
    fflush(channels[APART_ANSWER]);
    exit(0);
}

static void tell_the_cause(void) {
    fprintf(stderr, "Most often the library lays a struct out otherwise than its text says: compare its layout with "
                    "`weivel-library layout` first. Else the fault is inside that operation or a release after it.\n");
}

static void tell_where(const apart_watch *watch) {
    fprintf(stderr, "%s", watch->last[0] == '\0' ? "weivel-library: before the first call" : watch->last);
}

static void show_what_the_library_printed(const apart_watch *watch) {
    if (watch->printed_length == 0) {
        return;
    }
    if (watch->printed_in_all > watch->printed_length) {
        fprintf(stderr, "The library printed %llu bytes, which end with:\n", watch->printed_in_all);
    } else {
        fprintf(stderr, "The library printed:\n");
    }
    fwrite(watch->printed, 1, watch->printed_length, stderr);
    fprintf(stderr, "%s", watch->printed[watch->printed_length - 1] == '\n' ? "" : "\n");
}

int run_apart(apart_work work, void *context, unsigned seconds, int failed) {
    apart_watch watch;
    unsigned long code = 0;
    int answered = failed;
    memset(&watch, 0, sizeof watch);
    watch.answered = APART_NO_ANSWER;
    switch (apart_run(work, context, seconds, &watch, &code)) {
    case APART_ENDED:
        if (watch.answered != APART_NO_ANSWER && code == 0) {
            answered = watch.answered;
            break;
        }
        tell_where(&watch);
        fprintf(stderr, ": the library ended the program, with the code %lu (0x%lx).\n", code, code);
        tell_the_cause();
        break;
    case APART_HUNG:
        tell_where(&watch);
        fprintf(stderr, ": nothing came back for %u seconds, so the program was ended. An operation that may take longer "
                        "needs `--wait <seconds>`.\n",
                seconds);
        tell_the_cause();
        break;
    default:
        fprintf(stderr, "weivel-library: the library cannot be run in a process of its own\n");
        break;
    }
    if (answered != 0) {
        show_what_the_library_printed(&watch);
    }
    return answered;
}
