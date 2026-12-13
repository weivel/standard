#include "closures_internal.h"
#include "weivel/calls.h"

#include "allocation.h"

#include <stdint.h>
#include <string.h>

#define GATHERED_ON_STACK 64

struct weivel_standard_calls {
    const weivel_standard_description *description;
    weivel_standard_signature *signatures;
    size_t context_offset;
};

static int definition_holds(const void *definition, size_t offset, size_t length) {
    uint32_t size;
    memcpy(&size, definition, sizeof size);
    return offset <= size && length <= size - offset;
}

const void *weivel_standard_offered_function(const weivel_standard_description *description, const void *definition,
                                             size_t operation) {
    const void *function = NULL;
    size_t offset;
    if (definition == NULL || operation >= description->operation_count) {
        return NULL;
    }
    offset = description->operations[operation].offset;
    if (definition_holds(definition, offset, sizeof(void (*)(void)))) {
        memcpy(&function, (const char *)definition + offset, sizeof function);
    }
    return function;
}

size_t weivel_standard_context_offset(const weivel_standard_description *description) {
    size_t type;
    size_t member;
    for (type = 0; type < description->type_count; type++) {
        const weivel_standard_described_type *described = &description->types[type];
        if (strcmp(described->name, description->definition) != 0) {
            continue;
        }
        for (member = 0; member < described->member_count; member++) {
            if (described->members[member].kind == (uint32_t)WEIVEL_STANDARD_DESCRIBED_CONTEXT) {
                return described->members[member].offset;
            }
        }
    }
    return SIZE_MAX;
}

void *weivel_standard_context_of(const void *definition, size_t context_offset) {
    void *context = NULL;
    if (context_offset != SIZE_MAX && definition_holds(definition, context_offset, sizeof context)) {
        memcpy(&context, (const char *)definition + context_offset, sizeof context);
    }
    return context;
}

weivel_status weivel_standard_signature_call(const weivel_standard_signature *signature, const void *function,
                                             void *context, void **arguments, weivel_status *answered) {
    void *on_stack[GATHERED_ON_STACK];
    void **gathered = on_stack;
    ffi_arg result = 0;
    size_t at;
    if (signature->argument_count > GATHERED_ON_STACK) {
        gathered = weivel_standard_memory_allocate(signature->argument_count * sizeof(void *));
        if (gathered == NULL) {
            return WEIVEL_STATUS_OUT_OF_MEMORY;
        }
    }
    gathered[0] = &context;
    for (at = 1; at < signature->argument_count; at++) {
        gathered[at] = arguments[at - 1];
    }
    ffi_call((ffi_cif *)&signature->cif, (void (*)(void))(uintptr_t)function, &result, gathered);
    if (gathered != on_stack) {
        weivel_standard_memory_release(gathered);
    }
    *answered = (weivel_status)(int)result;
    return WEIVEL_STATUS_OK;
}

weivel_status weivel_standard_calls_make(const weivel_standard_description *description,
                                         weivel_standard_refusal *refusal, weivel_standard_calls **made) {
    weivel_standard_calls *making;
    weivel_status status;
    int refused = 0;
    if (made != NULL) {
        *made = NULL;
    }
    if (description == NULL || made == NULL) {
        return WEIVEL_STATUS_MALFORMED;
    }
    status = weivel_standard_description_check(description, refusal);
    if (status != WEIVEL_STATUS_OK) {
        return status;
    }
    making = weivel_standard_memory_allocate_zeroed(1, sizeof *making);
    if (making == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    making->signatures = weivel_standard_signatures_prepare(description, &refused);
    if (making->signatures == NULL) {
        weivel_standard_memory_release(making);
        return refused ? weivel_standard_signature_refuse(refusal) : WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    making->description = description;
    making->context_offset = weivel_standard_context_offset(description);
    *made = making;
    return WEIVEL_STATUS_OK;
}

static int holds_every_argument(const weivel_standard_signature *signature, void **arguments) {
    size_t at;
    if (signature->argument_count <= 1) {
        return 1;
    }
    if (arguments == NULL) {
        return 0;
    }
    for (at = 0; at + 1 < signature->argument_count; at++) {
        if (arguments[at] == NULL) {
            return 0;
        }
    }
    return 1;
}

static weivel_status invoke_offered(const weivel_standard_calls *calls, const void *definition, size_t operation,
                                    void **arguments, weivel_status *answered) {
    const weivel_standard_signature *signature;
    const void *function;
    if (operation >= calls->description->operation_count) {
        return WEIVEL_STATUS_MALFORMED;
    }
    signature = &calls->signatures[operation];
    if (!holds_every_argument(signature, arguments)) {
        return WEIVEL_STATUS_MALFORMED;
    }
    function = weivel_standard_offered_function(calls->description, definition, operation);
    if (function == NULL) {
        return WEIVEL_STATUS_REFUSED;
    }
    return weivel_standard_signature_call(signature, function,
                                          weivel_standard_context_of(definition, calls->context_offset), arguments,
                                          answered);
}

weivel_status weivel_standard_calls_invoke(const weivel_standard_calls *calls, const void *definition,
                                           size_t operation, void **arguments, weivel_status *answered) {
    weivel_status status;
    if (answered == NULL) {
        return WEIVEL_STATUS_MALFORMED;
    }
    if (calls == NULL || definition == NULL) {
        *answered = WEIVEL_STATUS_MALFORMED;
        return WEIVEL_STATUS_MALFORMED;
    }
    status = invoke_offered(calls, definition, operation, arguments, answered);
    if (status != WEIVEL_STATUS_OK) {
        *answered = status;
    }
    return status;
}

void weivel_standard_calls_release(weivel_standard_calls *calls) {
    if (calls == NULL) {
        return;
    }
    weivel_standard_signatures_free(calls->signatures, calls->description->operation_count);
    weivel_standard_memory_release(calls);
}
