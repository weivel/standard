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
} comparing;

/** `object` is the JSON `expected` was made of, which says what is to be compared. */
void compare_fields(comparing *state, const field_list *answered, const field_list *expected,
                    const weivel_json_value *object, const char *path);

#endif
