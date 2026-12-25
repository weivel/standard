#ifndef WEIVEL_CALLS_FRAME_H
#define WEIVEL_CALLS_FRAME_H

/**
 * @file
 * The arguments of one call, laid out as weivel_standard_calls_invoke takes them: each input's value, and for each
 * answer and refusal an empty place of the caller's.
 */

#include "field.h"

typedef struct call_frame {
    const weivel_standard_description *description;
    const weivel_standard_described_operation *operation;
    /** The parameters after the context, an answer's place holding what the operation answers. */
    field_list fields;
    void **arguments;
    /** What an answer or a refusal is handed as; NULL at an input. */
    void **handed;
    caller_age age;
} call_frame;

int call_frame_make(arena *from, const weivel_standard_description *description, size_t operation, caller_age age,
                    call_frame *frame);

/** The struct the answer or refusal `at` is, a value's tree included, or NULL for one that is a plain value. */
const weivel_standard_described_type *call_frame_struct(const call_frame *frame, size_t at);

/** Whether the answer or refusal `at` is as empty as it was handed in. */
int call_frame_is_untouched(const call_frame *frame, size_t at);

#endif
