#ifndef WEIVEL_CALLS_APART_H
#define WEIVEL_CALLS_APART_H

/**
 * @file
 * Runs a library in a process of its own, since one laid out otherwise than its text says may end the program that
 * calls it, or never come back. One implementation per platform of what stands below the first function.
 */

#include <stddef.h>

typedef int (*apart_work)(void *context);

/**
 * Runs `work` in a process of its own and answers what it answered, from 0 to 99. What it prints is passed on. When it
 * prints nothing for `seconds` it is ended; that, and an end of its own, is told on the error stream with the last line
 * it printed, and answered as `failed`.
 */
int run_apart(apart_work work, void *context, unsigned seconds, int failed);

/** What a process that ran apart answers for `answered`, so an exit the library made itself is not taken for it. */
#define APART_EXIT(answered) (100 + (answered))
#define APART_ANSWERS 100

typedef struct apart_watch {
    /** The line being printed, and the last one that named a call. */
    char line[256];
    size_t length;
    char last[256];
} apart_watch;

/** Passes on what the process printed, and remembers the last line that begins with `line `. */
void apart_pass_on(apart_watch *watch, const char *bytes, size_t length);

typedef enum apart_end { APART_ENDED, APART_HUNG, APART_FAILED } apart_end;

/** Runs `work` apart, passing on what it prints: ENDED with its `code`, HUNG once ended for its silence, or FAILED. */
apart_end apart_run(apart_work work, void *context, unsigned seconds, apart_watch *watch, unsigned long *code);

#endif
