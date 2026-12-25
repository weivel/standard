#ifndef WEIVEL_CALLS_COMPARE_H
#define WEIVEL_CALLS_COMPARE_H

/**
 * @file
 * Compares what a call left with what its line expects, both laid out by one description. Only what the line names is
 * compared, exactly, and a list by its length too.
 */

#include "field.h"
#include "weivel/json.h"
#include "written.h"

/** Each difference goes into `told`, one after another, with the path of the value. */
typedef struct comparing {
    arena *from;
    written_text *told;
    /** The caller the answer was made for, which says what may be missing in it. */
    caller_age age;
    /** How many values were compared, a struct counting for nothing by itself. */
    size_t compared;
    /** Whether a list held another number of items than expected, so nobody trusts its count. */
    int is_miscounted;
} comparing;

/** `object` is the JSON `expected` was made of, which says what is to be compared. */
void compare_fields(comparing *state, const field_list *answered, const field_list *expected,
                    const weivel_json_value *object, const char *path);

#endif
