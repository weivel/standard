#include "wire_contract.h"

#include "allocation.h"
#include "report.h"

#include "weivel/value.h"

#include <string.h>

/** The first fault a contract cannot cross with, kept until the refusal is filled. */
typedef struct contract_fault {
    weivel_status status;
    char *path;
    char *detail;
} contract_fault;

static size_t type_index(const weivel_standard_description *description, const char *name) {
    size_t index;
    if (name == NULL) {
        return WIRE_NO_INDEX;
    }
    for (index = 0; index < description->type_count; index++) {
        if (strcmp(description->types[index].name, name) == 0) {
            return index;
        }
    }
    return WIRE_NO_INDEX;
}

static int holds_struct(uint32_t kind, uint32_t element) {
    return kind == WEIVEL_STANDARD_DESCRIBED_STRUCT ||
           ((kind == WEIVEL_STANDARD_DESCRIBED_POINTER || kind == WEIVEL_STANDARD_DESCRIBED_ARRAY) &&
            element == WEIVEL_STANDARD_DESCRIBED_STRUCT);
}

static int is_counted(uint32_t kind) {
    return kind == WEIVEL_STANDARD_DESCRIBED_TEXTS || kind == WEIVEL_STANDARD_DESCRIBED_BYTES ||
           kind == WEIVEL_STANDARD_DESCRIBED_ARRAY;
}

static int is_size_prefix(const weivel_standard_described_member *member, size_t index) {
    return index == 0 && member->offset == 0 && member->kind == WEIVEL_STANDARD_DESCRIBED_U32 &&
           strcmp(member->name, "size") == 0;
}

static size_t member_index(const weivel_standard_described_type *type, const char *name) {
    size_t index;
    for (index = 0; index < type->member_count; index++) {
        if (strcmp(type->members[index].name, name) == 0) {
            return index;
        }
    }
    return WIRE_NO_INDEX;
}

/** Index among the parameters after the context, so it indexes `arguments`. */
static size_t parameter_index(const weivel_standard_described_operation *operation, const char *name) {
    size_t index;
    for (index = 1; index < operation->parameter_count; index++) {
        if (strcmp(operation->parameters[index].name, name) == 0) {
            return index - 1;
        }
    }
    return WIRE_NO_INDEX;
}

/** Marks `fields[count]` as the count of another; 0 when another already named it. */
static int claim_count(wire_field *fields, size_t count) {
    if (count == WIRE_NO_INDEX) {
        return 1;
    }
    if (fields[count].treatment == WIRE_COUNT) {
        return 0;
    }
    fields[count].treatment = WIRE_COUNT;
    return 1;
}

static void resolve_member(const weivel_standard_description *description, const weivel_standard_described_type *type,
                           size_t index, wire_field *field) {
    const weivel_standard_described_member *member = &type->members[index];
    field->name = member->name;
    field->offset = member->offset;
    field->kind = member->kind;
    field->element = member->element;
    field->role = 0;
    field->treatment = WIRE_CROSSES;
    field->type = holds_struct(member->kind, member->element) ? type_index(description, member->type) : WIRE_NO_INDEX;
    field->count = is_counted(member->kind) ? member_index(type, member->count) : WIRE_NO_INDEX;
    field->handle_type = member->kind == WEIVEL_STANDARD_DESCRIBED_HANDLE ? member->type : NULL;
    if (is_size_prefix(member, index)) {
        field->treatment = WIRE_SIZE_PREFIX;
    } else if (member->kind == WEIVEL_STANDARD_DESCRIBED_STORAGE) {
        field->treatment = WIRE_STORAGE;
    }
}

static weivel_status resolve_type(const weivel_standard_description *description, size_t index, wire_type *type) {
    const weivel_standard_described_type *described = &description->types[index];
    size_t member;
    type->name = described->name;
    type->size = described->size;
    type->first_shape = described->first_shape;
    type->storage = WIRE_NO_INDEX;
    type->shared_count = WIRE_NO_INDEX;
    type->field_count = described->member_count;
    type->fields = weivel_standard_memory_allocate_zeroed(described->member_count == 0 ? 1 : described->member_count,
                                                          sizeof *type->fields);
    if (type->fields == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    for (member = 0; member < described->member_count; member++) {
        resolve_member(description, described, member, &type->fields[member]);
    }
    type->sized = described->member_count > 0 && type->fields[0].treatment == WIRE_SIZE_PREFIX;
    for (member = 0; member < described->member_count; member++) {
        if (type->fields[member].treatment == WIRE_STORAGE && type->storage == WIRE_NO_INDEX) {
            type->storage = member;
        }
        if (!claim_count(type->fields, type->fields[member].count) && type->shared_count == WIRE_NO_INDEX) {
            type->shared_count = member;
        }
    }
    return WEIVEL_STATUS_OK;
}

static int is_handle_release(const weivel_standard_described_operation *operation) {
    return operation->returns == WEIVEL_STANDARD_DESCRIBED_NOTHING && operation->parameter_count == 2 &&
           operation->parameters[1].kind == WEIVEL_STANDARD_DESCRIBED_HANDLE;
}

static void resolve_parameter(const weivel_standard_description *description,
                              const weivel_standard_described_operation *operation, size_t index, wire_field *field) {
    const weivel_standard_described_parameter *parameter = &operation->parameters[index + 1];
    field->name = parameter->name;
    field->offset = 0;
    field->kind = parameter->kind;
    field->element = parameter->element;
    field->role = parameter->role;
    field->treatment = WIRE_CROSSES;
    field->type =
        holds_struct(parameter->kind, parameter->element) ? type_index(description, parameter->type) : WIRE_NO_INDEX;
    field->count = is_counted(parameter->kind) ? parameter_index(operation, parameter->count) : WIRE_NO_INDEX;
    field->handle_type = parameter->kind == WEIVEL_STANDARD_DESCRIBED_HANDLE ? parameter->type : NULL;
}

static weivel_status resolve_operation(const weivel_standard_description *description, size_t index,
                                       wire_operation *operation) {
    const weivel_standard_described_operation *described = &description->operations[index];
    size_t count = described->parameter_count == 0 ? 0 : described->parameter_count - 1;
    size_t parameter;
    operation->name = described->name;
    operation->is_release = described->returns == WEIVEL_STANDARD_DESCRIBED_NOTHING;
    operation->crosses = described->returns == WEIVEL_STANDARD_DESCRIBED_STATUS || is_handle_release(described);
    operation->parameter_count = count;
    operation->shared_count = WIRE_NO_INDEX;
    operation->parameters = weivel_standard_memory_allocate_zeroed(count == 0 ? 1 : count, sizeof(wire_field));
    if (operation->parameters == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    for (parameter = 0; parameter < count; parameter++) {
        resolve_parameter(description, described, parameter, &operation->parameters[parameter]);
    }
    for (parameter = 0; parameter < count; parameter++) {
        if (!claim_count(operation->parameters, operation->parameters[parameter].count) &&
            operation->shared_count == WIRE_NO_INDEX) {
            operation->shared_count = parameter;
        }
        if (operation->is_release && operation->parameters[parameter].kind != WEIVEL_STANDARD_DESCRIBED_HANDLE) {
            operation->parameters[parameter].treatment = WIRE_UNUSED;
        }
    }
    return WEIVEL_STATUS_OK;
}

void weivel_standard_wire_contract_release(weivel_standard_wire_contract *contract) {
    size_t index;
    if (contract == NULL) {
        return;
    }
    for (index = 0; contract->types != NULL && index < contract->type_count; index++) {
        weivel_standard_memory_release(contract->types[index].fields);
    }
    for (index = 0; contract->operations != NULL && index < contract->operation_count; index++) {
        weivel_standard_memory_release(contract->operations[index].parameters);
    }
    weivel_standard_memory_release(contract->types);
    weivel_standard_memory_release(contract->operations);
    weivel_standard_memory_release(contract);
}

static weivel_status resolve_contract(const weivel_standard_description *description,
                                      weivel_standard_wire_contract *contract) {
    size_t index;
    contract->types = weivel_standard_memory_allocate_zeroed(
        description->type_count == 0 ? 1 : description->type_count, sizeof(wire_type));
    if (contract->types == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    contract->type_count = description->type_count;
    contract->operations = weivel_standard_memory_allocate_zeroed(
        description->operation_count == 0 ? 1 : description->operation_count, sizeof(wire_operation));
    if (contract->operations == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    contract->operation_count = description->operation_count;
    for (index = 0; index < description->type_count; index++) {
        if (resolve_type(description, index, &contract->types[index]) != WEIVEL_STATUS_OK) {
            return WEIVEL_STATUS_OUT_OF_MEMORY;
        }
    }
    for (index = 0; index < description->operation_count; index++) {
        if (resolve_operation(description, index, &contract->operations[index]) != WEIVEL_STATUS_OK) {
            return WEIVEL_STATUS_OUT_OF_MEMORY;
        }
    }
    return WEIVEL_STATUS_OK;
}

static const char *never_crossing_kind(uint32_t kind) {
    switch (kind) {
    case WEIVEL_STANDARD_DESCRIBED_CONTEXT:
        return "a CONTEXT";
    case WEIVEL_STANDARD_DESCRIBED_DEFINITION:
        return "a DEFINITION";
    case WEIVEL_STANDARD_DESCRIBED_DESCRIPTION:
        return "a DESCRIPTION";
    case WEIVEL_STANDARD_DESCRIBED_DESCRIBED_DEFINITION:
        return "a DESCRIBED_DEFINITION";
    default:
        return NULL;
    }
}

static weivel_status fault_with(contract_fault *fault, char *path, char *detail) {
    if (path == NULL || detail == NULL) {
        weivel_standard_memory_release(path);
        weivel_standard_memory_release(detail);
        fault->status = WEIVEL_STATUS_OUT_OF_MEMORY;
        return fault->status;
    }
    fault->path = path;
    fault->detail = detail;
    fault->status = WEIVEL_STATUS_REFUSED;
    return fault->status;
}

static weivel_status refuse_member(contract_fault *fault, size_t type_at, const wire_type *type, size_t member_at,
                                   const char *operation, const char *why) {
    return fault_with(fault, weivel_standard_format_text("types[%zu].members[%zu]", type_at, member_at),
                      weivel_standard_format_text("%s.%s, which %s reaches, is %s, which does not cross between "
                                                  "processes",
                                                  type->name, type->fields[member_at].name, operation, why));
}

static weivel_status refuse_shared_member_count(contract_fault *fault, size_t type_at, const wire_type *type,
                                                const char *operation) {
    return refuse_member(fault, type_at, type, type->shared_count, operation,
                         "counted by a SIZE another member already counts by");
}

static weivel_status check_type(const weivel_standard_wire_contract *contract, size_t type_at,
                                unsigned char *visited, const char *operation, contract_fault *fault);

static weivel_status check_member(const weivel_standard_wire_contract *contract, size_t type_at, size_t member_at,
                                  unsigned char *visited, const char *operation, contract_fault *fault) {
    const wire_type *type = &contract->types[type_at];
    const wire_field *field = &type->fields[member_at];
    const char *why = never_crossing_kind(field->kind);
    if (why != NULL) {
        return refuse_member(fault, type_at, type, member_at, operation, why);
    }
    if (field->type != WIRE_NO_INDEX) {
        return check_type(contract, field->type, visited, operation, fault);
    }
    return WEIVEL_STATUS_OK;
}

static weivel_status check_type(const weivel_standard_wire_contract *contract, size_t type_at,
                                unsigned char *visited, const char *operation, contract_fault *fault) {
    const wire_type *type = &contract->types[type_at];
    size_t member;
    if (visited[type_at]) {
        return WEIVEL_STATUS_OK;
    }
    visited[type_at] = 1;
    if (type->shared_count != WIRE_NO_INDEX) {
        return refuse_shared_member_count(fault, type_at, type, operation);
    }
    for (member = 0; member < type->field_count; member++) {
        weivel_status status = check_member(contract, type_at, member, visited, operation, fault);
        if (status != WEIVEL_STATUS_OK) {
            return status;
        }
    }
    return WEIVEL_STATUS_OK;
}

static weivel_status refuse_parameter(contract_fault *fault, size_t operation_at, const wire_operation *operation,
                                      size_t parameter_at, const char *why) {
    return fault_with(fault,
                      weivel_standard_format_text("operations[%zu].parameters[%zu]", operation_at, parameter_at + 1),
                      weivel_standard_format_text("%s's %s is %s, which does not cross between processes",
                                                  operation->name, operation->parameters[parameter_at].name, why));
}

static weivel_status check_operation(const weivel_standard_wire_contract *contract, size_t operation_at,
                                     unsigned char *visited, contract_fault *fault) {
    const wire_operation *operation = &contract->operations[operation_at];
    size_t parameter;
    if (!operation->crosses) {
        return WEIVEL_STATUS_OK;
    }
    if (operation->shared_count != WIRE_NO_INDEX) {
        return refuse_parameter(fault, operation_at, operation, operation->shared_count,
                                "counted by a SIZE another parameter already counts by");
    }
    for (parameter = 0; parameter < operation->parameter_count; parameter++) {
        const wire_field *field = &operation->parameters[parameter];
        const char *why = never_crossing_kind(field->kind);
        weivel_status status;
        if (field->treatment == WIRE_UNUSED) {
            continue;
        }
        if (why != NULL) {
            return refuse_parameter(fault, operation_at, operation, parameter, why);
        }
        if (field->type == WIRE_NO_INDEX) {
            continue;
        }
        memset(visited, 0, contract->type_count == 0 ? 1 : contract->type_count);
        status = check_type(contract, field->type, visited, operation->name, fault);
        if (status != WEIVEL_STATUS_OK) {
            return status;
        }
    }
    return WEIVEL_STATUS_OK;
}

static weivel_status check_contract(const weivel_standard_wire_contract *contract, contract_fault *fault) {
    unsigned char *visited =
        weivel_standard_memory_allocate_zeroed(contract->type_count == 0 ? 1 : contract->type_count, 1);
    weivel_status status = WEIVEL_STATUS_OK;
    size_t operation;
    if (visited == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    for (operation = 0; operation < contract->operation_count && status == WEIVEL_STATUS_OK; operation++) {
        status = check_operation(contract, operation, visited, fault);
    }
    weivel_standard_memory_release(visited);
    return status;
}

static weivel_status refuse_contract(weivel_standard_refusal *refusal, contract_fault *fault) {
    weivel_standard_refusal_texts texts;
    if (refusal == NULL) {
        weivel_standard_memory_release(fault->path);
        weivel_standard_memory_release(fault->detail);
        return WEIVEL_STATUS_REFUSED;
    }
    texts.path = fault->path;
    texts.detail = fault->detail;
    texts.fix = weivel_standard_format_text("export only contracts whose operations reach scalars, texts, bytes, "
                                            "structs, arrays, value trees and handles");
    return weivel_standard_fill_refusal(refusal, WEIVEL_STANDARD_REFUSAL_INVALID_VALUE, texts)
               ? WEIVEL_STATUS_REFUSED
               : WEIVEL_STATUS_OUT_OF_MEMORY;
}

weivel_status weivel_standard_wire_contract_make(const weivel_standard_description *description,
                                                 weivel_standard_wire_contract **contract,
                                                 weivel_standard_refusal *refusal) {
    weivel_standard_wire_contract *made;
    contract_fault fault = {WEIVEL_STATUS_OK, NULL, NULL};
    weivel_status status;
    if (refusal != NULL && weivel_standard_refusal_is_unusable(refusal)) {
        return WEIVEL_STATUS_MALFORMED;
    }
    if (contract == NULL) {
        return weivel_standard_refuse_call(refusal, "the contract to set is NULL", "pass where to set the contract");
    }
    *contract = NULL;
    status = weivel_standard_description_check(description, refusal);
    if (status != WEIVEL_STATUS_OK) {
        return status;
    }
    made = weivel_standard_memory_allocate_zeroed(1, sizeof *made);
    if (made == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    status = resolve_contract(description, made);
    if (status == WEIVEL_STATUS_OK) {
        status = check_contract(made, &fault);
    }
    if (status == WEIVEL_STATUS_REFUSED) {
        status = refuse_contract(refusal, &fault);
    }
    if (status != WEIVEL_STATUS_OK) {
        weivel_standard_wire_contract_release(made);
        return status;
    }
    *contract = made;
    return WEIVEL_STATUS_OK;
}

int weivel_standard_wire_operation_crosses(const weivel_standard_wire_contract *contract, size_t operation) {
    return contract != NULL && operation < contract->operation_count && contract->operations[operation].crosses;
}

int weivel_standard_wire_part_holds(const wire_operation *operation, weivel_standard_wire_part part,
                                    const wire_field *parameter) {
    if (parameter->treatment != WIRE_CROSSES) {
        return 0;
    }
    switch (part) {
    case WEIVEL_STANDARD_WIRE_INPUTS:
        return operation->is_release ? parameter->kind == WEIVEL_STANDARD_DESCRIBED_HANDLE
                                     : parameter->role == WEIVEL_STANDARD_DESCRIBED_INPUT;
    case WEIVEL_STANDARD_WIRE_ANSWERS:
        return !operation->is_release && parameter->role == WEIVEL_STANDARD_DESCRIBED_ANSWER;
    case WEIVEL_STANDARD_WIRE_REFUSAL:
        return !operation->is_release && parameter->role == WEIVEL_STANDARD_DESCRIBED_REFUSAL;
    default:
        return 0;
    }
}

size_t weivel_standard_wire_element_size(const weivel_standard_wire_contract *contract, uint32_t kind, size_t type) {
    switch (kind) {
    case WEIVEL_STANDARD_DESCRIBED_U32:
        return sizeof(uint32_t);
    case WEIVEL_STANDARD_DESCRIBED_U64:
        return sizeof(uint64_t);
    case WEIVEL_STANDARD_DESCRIBED_I64:
        return sizeof(int64_t);
    case WEIVEL_STANDARD_DESCRIBED_F64:
        return sizeof(double);
    case WEIVEL_STANDARD_DESCRIBED_SIZE:
        return sizeof(size_t);
    case WEIVEL_STANDARD_DESCRIBED_VALUE:
        return sizeof(weivel_standard_value);
    case WEIVEL_STANDARD_DESCRIBED_STRUCT:
        return type == WIRE_NO_INDEX ? 0 : contract->types[type].size;
    default:
        return 0;
    }
}
