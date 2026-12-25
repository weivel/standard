#if defined(_MSC_VER)
#define _CRT_SECURE_NO_WARNINGS
#endif

/**
 * Running a file of calls with each allocation failing in turn: out of memory is said, and nothing is kept.
 */
#include <stdio.h>

#include "allocation.h"
#include "check.h"
#include "run.h"

#if defined(_WIN32)
#define NOWHERE "NUL"
#else
#define NOWHERE "/dev/null"
#endif

static void says_when_memory_runs_out(const carried_library *carried, FILE *nowhere) {
    const apart_streams streams = {nowhere, nowhere};
    int64_t before = weivel_standard_memory_live_blocks();
    uint64_t nth;
    int failed = 1;
    for (nth = 1; failed; nth++) {
        written_text why = {NULL, 0, 0, 0};
        calls_outcome outcome;
        weivel_standard_memory_fail_at(nth);
        outcome = library_call(carried, CALLED_FILE, CALLER_TODAY, &streams, &why);
        failed = weivel_standard_memory_failed();
        weivel_standard_memory_fail_at(0);
        CHECK(!failed || (outcome == CALLS_UNREADABLE && why.failed));
        CHECK(failed || outcome != CALLS_UNREADABLE);
        written_release(&why);
        if (weivel_standard_memory_live_blocks() != before) {
            fprintf(stderr, "failing allocation %u: %d blocks kept\n", (unsigned)nth,
                    (int)(weivel_standard_memory_live_blocks() - before));
            check_failures++;
            return;
        }
    }
    CHECK(nth > 100);
}

int main(int argument_count, char **arguments) {
    carried_library carried = {0};
    written_text why = {NULL, 0, 0, 0};
    FILE *nowhere = fopen(NOWHERE, "w");
    CHECK(argument_count == 2 && nowhere != NULL);
    CHECK(argument_count == 2 && carried_open(CALLED_DECLARATION, arguments[1], &carried, &why));
    if (carried.contracts != NULL && nowhere != NULL) {
        says_when_memory_runs_out(&carried, nowhere);
        fclose(nowhere);
    }
    carried_close(&carried);
    written_release(&why);
    return check_summary("library_call_memory_test");
}
