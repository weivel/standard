#include "allocation.h"
#include "report.h"
#include "wire_contract.h"
#include "wire_reader.h"
#include "wire_staged_codec.h"

#include <string.h>

/**
 * @file
 * The staged form to and from the wire for one part, through the C memory both codecs read and write: a decode of the
 * one form into variables laid out as C passes the call's parameters, then an encode of the other.
 */

/** One call's variables, each answer pointing at memory of its own as a consumer's empty answer would. */
typedef struct transcoding {
    const wire_operation *called;
    widest_field *variables;
    void **arguments;
    void **answers;
    void **storages;
} transcoding;

static int is_answered(const wire_operation *called, const wire_field *field) {
    return !called->is_release &&
           (field->role == WEIVEL_STANDARD_DESCRIBED_ANSWER || field->role == WEIVEL_STANDARD_DESCRIBED_REFUSAL);
}

static void *empty_answer(const weivel_standard_wire_contract *contract, const wire_field *field) {
    if (field->kind == WEIVEL_STANDARD_DESCRIBED_POINTER) {
        const wire_type *type = &contract->types[field->type];
        void *made = weivel_standard_memory_allocate_zeroed(1, type->size < sizeof(uint64_t) ? sizeof(uint64_t)
                                                                                            : type->size);
        if (made != NULL && type->sized) {
            uint32_t own = (uint32_t)type->size;
            memcpy(made, &own, sizeof own);
        }
        return made;
    }
    if (field->kind == WEIVEL_STANDARD_DESCRIBED_VALUE) {
        weivel_standard_value_tree *tree = weivel_standard_memory_allocate_zeroed(1, sizeof *tree);
        if (tree != NULL) {
            tree->size = (uint32_t)sizeof *tree;
        }
        return tree;
    }
    return weivel_standard_memory_allocate_zeroed(1, sizeof(uint64_t));
}

/** Frees what a decode kept in an answer's STORAGE member or tree, which no consumer's release will free here. */
static void free_answer_storage(const weivel_standard_wire_contract *contract, const wire_field *field, void *answer) {
    void *block = NULL;
    if (field->kind == WEIVEL_STANDARD_DESCRIBED_VALUE) {
        block = ((weivel_standard_value_tree *)answer)->storage;
    } else if (field->kind == WEIVEL_STANDARD_DESCRIBED_POINTER &&
               contract->types[field->type].storage != WIRE_NO_INDEX) {
        const wire_type *type = &contract->types[field->type];
        memcpy(&block, (unsigned char *)answer + type->fields[type->storage].offset, sizeof block);
    }
    weivel_standard_wire_storage_release(block);
}

static void transcoding_free(const weivel_standard_wire_contract *contract, transcoding *call) {
    size_t at;
    for (at = 0; at < call->called->parameter_count; at++) {
        if (call->storages != NULL) {
            weivel_standard_wire_storage_release(call->storages[at]);
        }
        if (call->answers != NULL && call->answers[at] != NULL) {
            free_answer_storage(contract, &call->called->parameters[at], call->answers[at]);
            weivel_standard_memory_release(call->answers[at]);
        }
    }
    weivel_standard_memory_release(call->variables);
    weivel_standard_memory_release(call->arguments);
    weivel_standard_memory_release(call->answers);
    weivel_standard_memory_release(call->storages);
}

static int transcoding_prepare(const weivel_standard_wire_contract *contract, const wire_operation *called,
                               transcoding *call) {
    size_t slots = called->parameter_count == 0 ? 1 : called->parameter_count;
    size_t at;
    memset(call, 0, sizeof *call);
    call->called = called;
    call->variables = weivel_standard_memory_allocate_zeroed(slots, sizeof *call->variables);
    call->arguments = weivel_standard_memory_allocate_zeroed(slots, sizeof *call->arguments);
    call->answers = weivel_standard_memory_allocate_zeroed(slots, sizeof *call->answers);
    call->storages = weivel_standard_memory_allocate_zeroed(slots, sizeof *call->storages);
    if (call->variables == NULL || call->arguments == NULL || call->answers == NULL || call->storages == NULL) {
        return 0;
    }
    for (at = 0; at < called->parameter_count; at++) {
        call->arguments[at] = &call->variables[at];
        if (is_answered(called, &called->parameters[at])) {
            call->answers[at] = empty_answer(contract, &called->parameters[at]);
            if (call->answers[at] == NULL) {
                return 0;
            }
            call->variables[at].pointer = call->answers[at];
        }
    }
    return 1;
}

static weivel_status refuse_unknown_call(const weivel_standard_wire_contract *contract, size_t operation,
                                         weivel_standard_wire_buffer *buffer, weivel_standard_refusal *refusal) {
    if (contract == NULL || operation >= contract->operation_count || buffer == NULL) {
        return weivel_standard_refuse_call(refusal, "the contract or the buffer is NULL, or the operation is not one "
                                                    "of the contract's",
                                           "pass a contract, an operation of it and an empty buffer");
    }
    return WEIVEL_STATUS_OK;
}

static weivel_status refuse_description_reference(void *context, const weivel_standard_description *description,
                                                  uint64_t *reference) {
    (void)context;
    (void)description;
    (void)reference;
    return WEIVEL_STATUS_REFUSED;
}

static weivel_status refuse_description(void *context, uint64_t reference,
                                        const weivel_standard_description **description) {
    (void)context;
    (void)reference;
    (void)description;
    return WEIVEL_STATUS_REFUSED;
}

/** The caller's references in the codec's shape, refusing every description when it gave none. */
static void staged_of(const weivel_standard_wire_staged_references *references, wire_staged *staged,
                      const weivel_standard_wire_handles **handles) {
    weivel_standard_wire_staged_references read;
    memset(&read, 0, sizeof read);
    if (references != NULL) {
        memcpy(&read, references, references->size < sizeof read ? references->size : sizeof read);
    }
    staged->context = read.context;
    staged->identify_description =
        read.identify_description != NULL ? read.identify_description : refuse_description_reference;
    staged->find_description = read.find_description != NULL ? read.find_description : refuse_description;
    *handles = read.handles;
}

weivel_status weivel_standard_wire_stage(const weivel_standard_wire_contract *contract, size_t operation,
                                         weivel_standard_wire_part part, const uint8_t *wire, size_t wire_length,
                                         const weivel_standard_wire_handles *wire_handles,
                                         const weivel_standard_wire_staged_references *staged,
                                         const weivel_standard_wire_limits *limits,
                                         weivel_standard_wire_buffer *buffer, weivel_standard_refusal *refusal) {
    transcoding call;
    wire_staged references;
    const weivel_standard_wire_handles *staged_handles = NULL;
    weivel_status status = refuse_unknown_call(contract, operation, buffer, refusal);
    if (status != WEIVEL_STATUS_OK) {
        return status;
    }
    staged_of(staged, &references, &staged_handles);
    if (!transcoding_prepare(contract, &contract->operations[operation], &call)) {
        transcoding_free(contract, &call);
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    status = weivel_standard_wire_decode(contract, operation, part, wire, wire_length, call.arguments, wire_handles,
                                         limits, call.storages, refusal);
    if (status == WEIVEL_STATUS_OK) {
        status = wire_staged_encode(contract, operation, part, call.arguments, staged_handles, &references, limits,
                                    buffer, refusal);
    }
    transcoding_free(contract, &call);
    return status;
}

weivel_status weivel_standard_wire_unstage(const weivel_standard_wire_contract *contract, size_t operation,
                                           weivel_standard_wire_part part, const uint8_t *staged_bytes,
                                           size_t staged_length, const weivel_standard_wire_staged_references *staged,
                                           const weivel_standard_wire_handles *wire_handles,
                                           const weivel_standard_wire_limits *limits,
                                           weivel_standard_wire_buffer *buffer, weivel_standard_refusal *refusal) {
    transcoding call;
    wire_staged references;
    const weivel_standard_wire_handles *staged_handles = NULL;
    weivel_status status = refuse_unknown_call(contract, operation, buffer, refusal);
    if (status != WEIVEL_STATUS_OK) {
        return status;
    }
    staged_of(staged, &references, &staged_handles);
    if (!transcoding_prepare(contract, &contract->operations[operation], &call)) {
        transcoding_free(contract, &call);
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    status = wire_staged_decode(contract, operation, part, staged_bytes, staged_length, call.arguments, staged_handles,
                                &references, limits, call.storages, refusal);
    if (status == WEIVEL_STATUS_OK) {
        status = weivel_standard_wire_encode(contract, operation, part, call.arguments, wire_handles, limits, buffer,
                                             refusal);
    }
    transcoding_free(contract, &call);
    return status;
}
