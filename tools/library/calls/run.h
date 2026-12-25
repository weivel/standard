#ifndef WEIVEL_CALLS_RUN_H
#define WEIVEL_CALLS_RUN_H

/**
 * @file
 * `weivel-library call`: calls a library through its own text, line by line, and compares what it answers. It knows
 * nothing of the language the library was written in.
 *
 * For every answer it also holds the library to the rules of a struct that grows, which no line has to ask for: nothing
 * is written past the caller's `size`, an answer is filled on ok alone, and a release empties a struct, keeps its
 * `size`, and does nothing for an empty one and for NULL.
 */

#include <stdio.h>

#include "carried.h"
#include "field.h"

typedef enum calls_outcome {
    CALLS_AGREE = 0,
    /** The library answered otherwise, or the file leaves an operation out; told on the error stream. */
    CALLS_DIFFER = 1,
    /** The file is wrong, `why` saying where, and nothing was called; or memory ran out. */
    CALLS_UNREADABLE = 2
} calls_outcome;

/** Runs the calls file at `path` against an opened library, as a caller of the age. What it does goes to `out`. */
calls_outcome library_call(const carried_library *carried, const char *path, caller_age age, FILE *out,
                           written_text *why);

#endif
