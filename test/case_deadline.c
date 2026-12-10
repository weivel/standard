#include "case_deadline.h"

#include "test_threads.h"

#include <stdio.h>
#include <stdlib.h>

#define WATCH_STEP_MILLISECONDS 10u

typedef struct case_watch {
    const char *name;
    unsigned deadline_milliseconds;
    guarded_flag finished;
} case_watch;

static void stop_when_overdue(void *argument) {
    case_watch *watch = argument;
    unsigned waited;
    for (waited = 0; waited < watch->deadline_milliseconds; waited += WATCH_STEP_MILLISECONDS) {
        if (flag_read(&watch->finished)) {
            return;
        }
        sleep_milliseconds(WATCH_STEP_MILLISECONDS);
    }
    if (flag_read(&watch->finished)) {
        return;
    }
    fprintf(stderr, "case %s ran past its deadline of %u ms\n", watch->name, watch->deadline_milliseconds);
    fflush(stderr);
    _Exit(3);
}

void run_case(const char *name, case_body body, unsigned deadline_milliseconds) {
    case_watch watch;
    started_thread watchdog;
    int watching;
    watch.name = name;
    watch.deadline_milliseconds = deadline_milliseconds;
    flag_initialise(&watch.finished);
    printf("case %s\n", name);
    fflush(stdout);
    watching = thread_start(&watchdog, stop_when_overdue, &watch);
    body();
    flag_set(&watch.finished);
    if (watching) {
        thread_join(&watchdog);
    }
    flag_destroy(&watch.finished);
}
