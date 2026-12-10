#include "wire_walk.h"

#include "allocation.h"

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
