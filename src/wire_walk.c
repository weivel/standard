#include "wire_walk.h"

#include "allocation.h"
#include "utf8.h"

#include <stdlib.h>
#include <string.h>

int weivel_standard_wire_fail(wire_failure *failure, const weivel_standard_field_path *path, const char *reason) {
    if (failure->failed) {
        return 0;
    }
    failure->failed = 1;
    failure->reason = reason;
    failure->path = weivel_standard_path_text(path);
    if (failure->path == NULL) {
        failure->out_of_memory = 1;
    }
    return 0;
}

int weivel_standard_wire_fail_at(wire_failure *failure, const char *path, const char *reason) {
    if (failure->failed) {
        return 0;
    }
    failure->failed = 1;
    failure->reason = reason;
    failure->path = weivel_standard_format_text("%s", path);
    if (failure->path == NULL) {
        failure->out_of_memory = 1;
    }
    return 0;
}

int weivel_standard_wire_fail_memory(wire_failure *failure) {
    if (!failure->failed) {
        failure->failed = 1;
        failure->out_of_memory = 1;
    }
    return 0;
}

weivel_status weivel_standard_wire_report(wire_failure *failure, weivel_standard_refusal *refusal) {
    weivel_standard_refusal_texts texts;
    if (failure->out_of_memory) {
        weivel_standard_memory_release(failure->path);
        failure->path = NULL;
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    if (refusal == NULL) {
        weivel_standard_memory_release(failure->path);
        failure->path = NULL;
        return WEIVEL_STATUS_MALFORMED;
    }
    texts.path = failure->path;
    failure->path = NULL;
    texts.detail = weivel_standard_format_text("%s", failure->reason);
    texts.fix = weivel_standard_format_text("send what the operation's description describes, within the wire's "
                                            "limits");
    return weivel_standard_fill_refusal(refusal, WEIVEL_STANDARD_REFUSAL_INVALID_VALUE, texts)
               ? WEIVEL_STATUS_MALFORMED
               : WEIVEL_STATUS_OUT_OF_MEMORY;
}

static int compare_keys(const void *left, const void *right) {
    const weivel_standard_entry *first = *(const weivel_standard_entry *const *)left;
    const weivel_standard_entry *second = *(const weivel_standard_entry *const *)right;
    if (first->key_length != second->key_length) {
        return first->key_length < second->key_length ? -1 : 1;
    }
    return first->key_length == 0 ? 0 : memcmp(first->key, second->key, first->key_length);
}

int weivel_standard_wire_keys_repeat(const weivel_standard_entry *entries, size_t count, int *out_of_memory) {
    const weivel_standard_entry **order;
    size_t at;
    int repeats = 0;
    if (count < 2) {
        return 0;
    }
    order = weivel_standard_memory_allocate(count * sizeof *order);
    if (order == NULL) {
        *out_of_memory = 1;
        return 0;
    }
    for (at = 0; at < count; at++) {
        order[at] = &entries[at];
    }
    qsort(order, count, sizeof *order, compare_keys);
    for (at = 1; at < count && !repeats; at++) {
        repeats = compare_keys(&order[at - 1], &order[at]) == 0;
    }
    weivel_standard_memory_release(order);
    return repeats;
}

const void *weivel_standard_wire_handles_function(const weivel_standard_wire_handles *handles, size_t offset) {
    const void *function;
    if (handles == NULL || handles->size < offset + sizeof function) {
        return NULL;
    }
    memcpy(&function, (const unsigned char *)handles + offset, sizeof function);
    return function;
}

int weivel_standard_wire_text_is_clean(const char *text, size_t length) {
    return length == 0 ||
           (memchr(text, 0, length) == NULL && weivel_standard_first_invalid_utf8(text, length) == length);
}

static int part_is_published(weivel_standard_wire_part part) {
    return part == WEIVEL_STANDARD_WIRE_INPUTS || part == WEIVEL_STANDARD_WIRE_ANSWERS ||
           part == WEIVEL_STANDARD_WIRE_REFUSAL;
}

weivel_status weivel_standard_wire_check_call(const weivel_standard_wire_contract *contract, size_t operation,
                                              weivel_standard_wire_part part, void *const *arguments,
                                              weivel_standard_refusal *refusal) {
    if (refusal != NULL && weivel_standard_refusal_is_unusable(refusal)) {
        return WEIVEL_STATUS_MALFORMED;
    }
    if (contract == NULL) {
        return weivel_standard_refuse_call(refusal, "the contract is NULL", "pass a contract made for the operation");
    }
    if (!weivel_standard_wire_operation_crosses(contract, operation)) {
        return weivel_standard_refuse_call(refusal, "the operation does not cross between processes",
                                           "pass the index of an operation that answers a status, or of a handle's "
                                           "release");
    }
    if (!part_is_published(part)) {
        return weivel_standard_refuse_call(refusal, "the part is not one the wire publishes",
                                           "pass the inputs, the answers or the refusal");
    }
    if (contract->operations[operation].parameter_count > 0 && arguments == NULL) {
        return weivel_standard_refuse_call(refusal, "the arguments are NULL",
                                           "pass one pointer per parameter after the context");
    }
    return WEIVEL_STATUS_OK;
}
