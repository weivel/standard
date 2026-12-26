#ifndef WEIVEL_STANDARD_DESCRIPTION_FAULTS_H
#define WEIVEL_STANDARD_DESCRIPTION_FAULTS_H

/**
 * @file
 * Every fault the check of a description finds, apart from the words it is told in: whoever fills the struct of
 * `include/weivel/description.h` is answered in the struct's words, whoever wrote a text of `include/weivel/contracts.h`
 * in the text's.
 */

#include <stdint.h>

#include "weivel/description.h"

typedef enum description_fault {
    FAULT_NAME_MISSING,
    FAULT_TYPE_MISSING,
    FAULT_COUNT_MISSING,
    FAULT_RELEASE_MISSING,
    FAULT_LIST_MISSING,
    FAULT_NAME_REPEATED,
    FAULT_OPERATION_NAME_MISSING,
    FAULT_OPERATION_LISTED_TWICE,
    FAULT_NESTED_MISSING,
    FAULT_NESTED_TOO_SMALL,
    FAULT_NESTED_REPEATED,
    FAULT_KIND_UNKNOWN,
    FAULT_POINTER_ELEMENT,
    FAULT_ARRAY_ELEMENT,
    FAULT_DESCRIPTION_NOT_BESIDE,
    FAULT_DESCRIPTION_OF_OTHER_KIND,
    FAULT_STRUCT_UNKNOWN,
    FAULT_ENUM_UNKNOWN,
    FAULT_DEFINITION_UNKNOWN,
    FAULT_COUNT_NOT_BESIDE,
    FAULT_COUNT_OF_OTHER_KIND,
    FAULT_RELEASE_UNKNOWN,
    FAULT_MEMBER_SIZE,
    FAULT_MEMBER_PAST_ITS_STRUCT,
    FAULT_DESCRIPTION_NAMED_TWICE,
    FAULT_FIRST_SHAPE_PAST_ITS_STRUCT,
    FAULT_SECOND_FILLING_MEMBER,
    FAULT_STRUCT_IN_ITSELF,
    FAULT_MEMBER_KIND_ON_PARAMETER,
    FAULT_ROLE_UNKNOWN,
    FAULT_VALUE_ON_INPUT,
    FAULT_RETURN_UNKNOWN,
    FAULT_OPERATION_PAST_ITS_DEFINITION,
    FAULT_ELEMENT_UNUSED,
    FAULT_TYPE_UNUSED,
    FAULT_COUNT_UNUSED,
    FAULT_DEFINITION_RELEASED,
    FAULT_RELEASE_UNUSED,
    FAULT_RELEASE_ANSWERS_STATUS,
    FAULT_CONTEXT_OUTSIDE_DEFINITION,
    FAULT_SECOND_CONTEXT,
    FAULT_CONTEXT_PAST_FIRST_SHAPE,
    FAULT_DEFINITION_WITHOUT_SIZE,
    FAULT_SIZE_OF_OTHER_KIND,
    FAULT_OPERATION_NAMED_AS_MEMBER,
    FAULT_OPERATION_OVER_MEMBER,
    FAULT_OPERATION_OVER_OPERATION,
    FAULT_INPUT_KIND,
    FAULT_ANSWER_KIND,
    FAULT_ANSWER_POINTER_ELEMENT,
    FAULT_REFUSAL_FORM,
    FAULT_RELEASE_OF_NOTHING_OWNED,
    FAULT_REFUSAL_WITHOUT_DETAIL,
    FAULT_REFUSAL_WITHOUT_FIX,
    FAULT_CONTEXT_NOT_FIRST,
    FAULT_CONTEXT_ROLE,
    FAULT_NO_PARAMETER,
    FAULT_FIRST_IS_NO_CONTEXT,
    FAULT_CONTEXT_OF_OTHER_KIND,
    FAULT_REFUSAL_NOT_LAST,
    FAULT_RELEASE_PARAMETERS,
    FAULT_RELEASE_TAKES_DEFINITION,
    FAULT_OPERATION_UNKNOWN,
    FAULT_BLOCKING_RELEASE,
    FAULT_BORROWING_RELEASE,
    FAULT_BORROWS_NOTHING,
    FAULT_REFUSAL_REACHES_DEFINITION,
    FAULT_INPUT_NOT_COPIABLE,
    FAULT_INPUT_REACHED_TWICE,
    FAULT_INPUT_TOO_DEEP,
    FAULT_CANCELLING_RELEASE,
    FAULT_CANCELLING_BLOCKS,
    FAULT_CANCELLED_RELEASE,
    FAULT_CANCELS_ITSELF,
    FAULT_CANCELS_TWO,
    FAULT_CANCELLED_TWICE,
    FAULT_FILLS_NOTHING,
    FAULT_FILLED_TWICE,
    FAULT_COPIES_NOTHING,
    FAULT_COPIES_OTHER_KIND,
    FAULT_LEFT_UNCOPIED,
    FAULT_NESTS_ITSELF,
    FAULT_NESTS_TOO_DEEP,
    FAULT_DEFINITION_WITHOUT_STRUCT,
    DESCRIPTION_FAULT_COUNT
} description_fault;

/** What is wrong and how it is put right, each holding at most one %s, which stands for the place of the fault. */
typedef struct fault_words {
    const char *detail;
    const char *fix;
} fault_words;

typedef struct described_fault {
    /** A weivel_standard_refusal_code. */
    uint32_t code;
    fault_words in_the_struct;
    /** Both NULL for a fault a text cannot hold, because its reader finds it first or computes what would be wrong. */
    fault_words in_a_text;
} described_fault;

/** A fault found, and its path in the description (freed). */
typedef struct description_finding {
    description_fault fault;
    char *path;
} description_finding;

const described_fault *description_fault_told(description_fault fault);

/**
 * The first fault of a description that reaches its first shape, into an empty `finding` unless that is NULL.
 *
 * @return as weivel_standard_description_check answers; `finding` holds a path on MALFORMED alone.
 */
weivel_status description_find_fault(const weivel_standard_description *description, description_finding *finding);

#endif
