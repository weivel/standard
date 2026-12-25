#ifndef WEIVEL_CALLS_APART_H
#define WEIVEL_CALLS_APART_H

/**
 * @file
 * Runs a library in a process of its own, since one laid out otherwise than its text says may end the program that
 * calls it, or never come back. What the library prints is kept apart from what the program tells. One implementation
 * per platform of what stands below the first function.
 */

#include <stddef.h>
#include <stdio.h>

/** Where the work tells what it does and what it finds wrong. Everything else the process prints is the library's. */
typedef struct apart_streams {
    FILE *told;
    FILE *faults;
} apart_streams;

typedef int (*apart_work)(void *context, const apart_streams *streams);

/**
 * Runs `work` in a process of its own and answers what it answered, from 0 to 99. What it tells is passed on to the
 * output and the error stream. When it tells nothing for `seconds` it is ended, with every process it started; that, and
 * an end of its own before it answered, is told on the error stream with the last line it told, and answered as `failed`.
 * What the library printed is shown on the error stream when the answer is not 0, its last part when it was much.
 */
int run_apart(apart_work work, void *context, unsigned seconds, int failed);

/** What the process is heard on, a pipe each. */
typedef enum apart_channel {
    APART_TOLD = 0,
    APART_FAULTS = 1,
    /** Its output and error stream, which the library prints to. */
    APART_LIBRARY = 2,
    /** One byte, what the work answered, so no end the library makes itself is taken for an answer. */
    APART_ANSWER = 3,
    APART_CHANNELS = 4
} apart_channel;

#define APART_KEPT 4096
#define APART_NO_ANSWER (-1)

typedef struct apart_watch {
    /** The line being told, and the last one that named a call. */
    char line[256];
    size_t length;
    char last[256];
    /** The last of what the library printed, and how much it was in all. */
    char printed[APART_KEPT];
    size_t printed_length;
    unsigned long long printed_in_all;
    int answered;
} apart_watch;

/** Takes what came over a channel; 1 when it shows that the work goes on, which what a library prints does not. */
int apart_hear(apart_watch *watch, apart_channel channel, const char *bytes, size_t length);

/** What the process does: runs the work, sends its answer and exits. The files stand for the channels, the library's NULL. */
void apart_work_here(apart_work work, void *context, FILE *const *channels);

typedef enum apart_end { APART_ENDED, APART_HUNG, APART_FAILED } apart_end;

/** Runs `work` apart, handing what it hears to the watch: ENDED with its `code`, HUNG once ended for its silence, or FAILED. */
apart_end apart_run(apart_work work, void *context, unsigned seconds, apart_watch *watch, unsigned long *code);

#endif
