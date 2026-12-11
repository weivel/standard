#include "wire_engine_internal.h"

#include "allocation.h"

#include <string.h>

static ffi_type *size_type(void) {
    return sizeof(size_t) == sizeof(uint64_t) ? &ffi_type_uint64 : &ffi_type_uint32;
}

/** The C type a parameter is passed as: a scalar input as itself, everything else as a pointer. */
static ffi_type *parameter_type(const weivel_standard_described_parameter *parameter) {
    if (parameter->role != (uint32_t)WEIVEL_STANDARD_DESCRIBED_INPUT) {
        return &ffi_type_pointer;
    }
    switch (parameter->kind) {
    case WEIVEL_STANDARD_DESCRIBED_U32:
        return &ffi_type_uint32;
    case WEIVEL_STANDARD_DESCRIBED_U64:
        return &ffi_type_uint64;
    case WEIVEL_STANDARD_DESCRIBED_I64:
        return &ffi_type_sint64;
    case WEIVEL_STANDARD_DESCRIBED_F64:
        return &ffi_type_double;
    case WEIVEL_STANDARD_DESCRIBED_SIZE:
        return size_type();
    default:
        return &ffi_type_pointer;
    }
}

static int prepare_signature(const weivel_standard_described_operation *operation, engine_signature *signature) {
    size_t at;
    ffi_type *returns =
        operation->returns == (uint32_t)WEIVEL_STANDARD_DESCRIBED_STATUS ? &ffi_type_sint : &ffi_type_void;
    signature->argument_count = operation->parameter_count;
    signature->arguments = weivel_standard_memory_allocate_zeroed(
        operation->parameter_count == 0 ? 1 : operation->parameter_count, sizeof(ffi_type *));
    if (signature->arguments == NULL) {
        return 0;
    }
    for (at = 0; at < operation->parameter_count; at++) {
        signature->arguments[at] = at == 0 ? &ffi_type_pointer : parameter_type(&operation->parameters[at]);
    }
    signature->prepared = ffi_prep_cif(&signature->cif, FFI_DEFAULT_ABI, (unsigned int)operation->parameter_count,
                                       returns, signature->arguments) == FFI_OK;
    return signature->prepared;
}

static const weivel_standard_described_type *type_named(const weivel_standard_description *description,
                                                        const char *name) {
    size_t at;
    for (at = 0; name != NULL && at < description->type_count; at++) {
        if (strcmp(description->types[at].name, name) == 0) {
            return &description->types[at];
        }
    }
    return NULL;
}

static const weivel_standard_described_member *member_of_kind(const weivel_standard_described_type *type,
                                                              uint32_t kind) {
    size_t at;
    for (at = 0; type != NULL && at < type->member_count; at++) {
        if (type->members[at].kind == kind) {
            return &type->members[at];
        }
    }
    return NULL;
}

static void free_shape(engine_shape *shape) {
    size_t at;
    for (at = 0; shape->signatures != NULL && at < shape->operation_count; at++) {
        weivel_standard_memory_release(shape->signatures[at].arguments);
    }
    weivel_standard_memory_release(shape->signatures);
    weivel_standard_wire_contract_release(shape->owned_wire);
    engine_description_free(shape->owned_description);
    weivel_standard_memory_release(shape);
}

static engine_shape *make_shape(const weivel_standard_description *description,
                                const weivel_standard_wire_contract *wire) {
    engine_shape *shape = weivel_standard_memory_allocate_zeroed(1, sizeof *shape);
    const weivel_standard_described_member *context;
    size_t at;
    if (shape == NULL) {
        return NULL;
    }
    shape->description = description;
    shape->wire = wire;
    shape->definition = type_named(description, description->definition);
    context = member_of_kind(shape->definition, WEIVEL_STANDARD_DESCRIBED_CONTEXT);
    shape->context_offset = context == NULL ? SIZE_MAX : context->offset;
    shape->operation_count = description->operation_count;
    shape->signatures = weivel_standard_memory_allocate_zeroed(
        description->operation_count == 0 ? 1 : description->operation_count, sizeof *shape->signatures);
    if (shape->signatures == NULL || shape->definition == NULL) {
        free_shape(shape);
        return NULL;
    }
    for (at = 0; at < description->operation_count; at++) {
        if (!prepare_signature(&description->operations[at], &shape->signatures[at])) {
            free_shape(shape);
            return NULL;
        }
    }
    return shape;
}

static engine_shape *known_shape(engine *engine, const weivel_standard_description *description) {
    engine_shape *shape;
    for (shape = engine->shapes; shape != NULL; shape = shape->next) {
        if (shape->description == description) {
            return shape;
        }
    }
    return NULL;
}

/** A shape of an equal received description, so the same description crossing again costs nothing more. */
static engine_shape *equal_received_shape(engine *engine, const weivel_standard_description *description) {
    engine_shape *shape;
    for (shape = engine->shapes; shape != NULL; shape = shape->next) {
        int equal = 0;
        if (shape->owned_description != NULL &&
            weivel_standard_wire_descriptions_equal(shape->description, description, &equal) == WEIVEL_STATUS_OK &&
            equal) {
            return shape;
        }
    }
    return NULL;
}

static engine_shape *received_shape(const weivel_standard_description *description) {
    weivel_standard_description *copy;
    weivel_standard_wire_contract *wire = NULL;
    engine_shape *shape;
    copy = engine_description_copy(description);
    if (copy == NULL) {
        return NULL;
    }
    if (weivel_standard_wire_contract_make(copy, &wire, NULL) != WEIVEL_STATUS_OK) {
        engine_description_free(copy);
        return NULL;
    }
    shape = make_shape(copy, wire);
    if (shape == NULL) {
        weivel_standard_wire_contract_release(wire);
        engine_description_free(copy);
        return NULL;
    }
    shape->owned_description = copy;
    shape->owned_wire = wire;
    return shape;
}

engine_shape *engine_received_shape_find(engine *engine, const weivel_standard_description *description) {
    engine_shape *shape;
    weivel_standard_lock_acquire(engine->registry);
    shape = known_shape(engine, description);
    if (shape == NULL) {
        shape = equal_received_shape(engine, description);
    }
    weivel_standard_lock_release(engine->registry);
    return shape;
}

/**
 * Frees a received shape no kept stand-in uses, with the pooled stand-ins made of it, so a new received description
 * finds room; answers 0 when every one is in use. The caller holds the registry lock.
 */
static int evict_unused_received_shape(engine *engine) {
    engine_shape **link;
    for (link = &engine->shapes; *link != NULL; link = &(*link)->next) {
        engine_shape *shape = *link;
        uint32_t users;
        if (shape->owned_description == NULL) {
            continue;
        }
        weivel_standard_lock_acquire(engine->counts);
        users = shape->users;
        weivel_standard_lock_release(engine->counts);
        if (users == 0) {
            *link = shape->next;
            engine_stand_ins_free_pooled(engine, shape);
            free_shape(shape);
            engine->received_shape_count--;
            return 1;
        }
    }
    return 0;
}

engine_shape *engine_shape_of(engine *engine, const weivel_standard_description *description,
                              const weivel_standard_wire_contract *wire, int copy_description) {
    engine_shape *shape;
    weivel_standard_lock_acquire(engine->registry);
    shape = known_shape(engine, description);
    if (shape == NULL && copy_description) {
        shape = equal_received_shape(engine, description);
    }
    if (shape == NULL && copy_description && engine->received_shape_count >= engine->bounds.program_descriptions &&
        !evict_unused_received_shape(engine)) {
        weivel_standard_lock_release(engine->registry);
        return NULL;
    }
    if (shape == NULL) {
        shape = copy_description ? received_shape(description) : make_shape(description, wire);
        if (shape != NULL) {
            shape->next = engine->shapes;
            engine->shapes = shape;
            engine->received_shape_count += (size_t)copy_description;
        }
    }
    weivel_standard_lock_release(engine->registry);
    return shape;
}

engine_shape *engine_nested_shape(engine *engine, engine_shape *parent, const weivel_standard_description *nested) {
    const weivel_standard_wire_contract *wire = weivel_standard_wire_contract_nested(parent->wire, nested->definition);
    if (wire == NULL) {
        return NULL;
    }
    return engine_shape_of(engine, weivel_standard_wire_contract_description(wire), wire, 0);
}

void engine_shapes_free(engine *engine) {
    while (engine->shapes != NULL) {
        engine_shape *shape = engine->shapes;
        engine->shapes = shape->next;
        free_shape(shape);
    }
}

static int holds_within_size(const void *definition, size_t offset, size_t length) {
    uint32_t size;
    memcpy(&size, definition, sizeof size);
    return offset <= size && length <= size - offset;
}

const void *engine_function_of(const engine_shape *shape, const void *definition, size_t operation) {
    const void *function = NULL;
    size_t offset;
    if (definition == NULL || operation >= shape->operation_count) {
        return NULL;
    }
    offset = shape->description->operations[operation].offset;
    if (holds_within_size(definition, offset, sizeof(void (*)(void)))) {
        memcpy(&function, (const char *)definition + offset, sizeof function);
    }
    return function;
}

void *engine_context_of(const engine_shape *shape, const void *definition) {
    void *context = NULL;
    if (shape->context_offset != SIZE_MAX && holds_within_size(definition, shape->context_offset, sizeof context)) {
        memcpy(&context, (const char *)definition + shape->context_offset, sizeof context);
    }
    return context;
}

size_t engine_release_named(const engine_shape *shape, const char *release) {
    size_t at;
    for (at = 0; release != NULL && at < shape->operation_count; at++) {
        if (strcmp(shape->description->operations[at].name, release) == 0) {
            return at;
        }
    }
    return SIZE_MAX;
}

int engine_is_blocking(const engine_shape *shape, size_t operation) {
    const char *name = shape->description->operations[operation].name;
    size_t at;
    for (at = 0; at < shape->description->blocking_count; at++) {
        if (strcmp(shape->description->blocking[at], name) == 0) {
            return 1;
        }
    }
    return 0;
}

int engine_takes_refusal(const engine_shape *shape, size_t operation) {
    const weivel_standard_described_operation *described = &shape->description->operations[operation];
    return described->parameter_count > 1 &&
           described->parameters[described->parameter_count - 1].role == (uint32_t)WEIVEL_STANDARD_DESCRIBED_REFUSAL;
}

weivel_status engine_call_definition(const engine_shape *shape, const void *definition, size_t operation,
                                     void **arguments) {
    const void *function = engine_function_of(shape, definition, operation);
    void *context = engine_context_of(shape, definition);
    const engine_signature *signature = &shape->signatures[operation];
    void *values[64];
    void **all = values;
    ffi_arg result = 0;
    size_t at;
    if (function == NULL) {
        return WEIVEL_STATUS_REFUSED;
    }
    if (signature->argument_count > 64) {
        all = weivel_standard_memory_allocate(signature->argument_count * sizeof(void *));
        if (all == NULL) {
            return WEIVEL_STATUS_OUT_OF_MEMORY;
        }
    }
    all[0] = &context;
    for (at = 1; at < signature->argument_count; at++) {
        all[at] = arguments[at - 1];
    }
    ffi_call((ffi_cif *)&signature->cif, (void (*)(void))(uintptr_t)function, &result, all);
    if (all != values) {
        weivel_standard_memory_release(all);
    }
    return (weivel_status)(int)result;
}

void engine_call_release(const engine_shape *shape, const void *definition, size_t release, void *pointer) {
    void *arguments[1];
    if (release == SIZE_MAX) {
        return;
    }
    arguments[0] = &pointer;
    engine_call_definition(shape, definition, release, arguments);
}

void *engine_empty_answer(const engine_shape *shape, const weivel_standard_described_parameter *parameter) {
    if (parameter->kind == (uint32_t)WEIVEL_STANDARD_DESCRIBED_POINTER) {
        const weivel_standard_described_type *type = type_named(shape->description, parameter->type);
        size_t size = type == NULL || type->size < sizeof(uint64_t) ? sizeof(uint64_t) : type->size;
        void *made = weivel_standard_memory_allocate_zeroed(1, size);
        if (made != NULL && type != NULL && type->member_count > 0 &&
            strcmp(type->members[0].name, "size") == 0 && type->members[0].offset == 0) {
            uint32_t own = (uint32_t)type->size;
            memcpy(made, &own, sizeof own);
        }
        return made;
    }
    if (parameter->kind == (uint32_t)WEIVEL_STANDARD_DESCRIBED_VALUE) {
        weivel_standard_value_tree *tree = weivel_standard_memory_allocate_zeroed(1, sizeof *tree);
        if (tree != NULL) {
            tree->size = (uint32_t)sizeof *tree;
        }
        return tree;
    }
    return weivel_standard_memory_allocate_zeroed(1, sizeof(uint64_t));
}

void engine_free_answers(const engine_shape *shape, size_t operation, void **answers) {
    size_t at;
    for (at = 0; answers != NULL && at + 1 < shape->description->operations[operation].parameter_count; at++) {
        weivel_standard_memory_release(answers[at]);
        answers[at] = NULL;
    }
}

static void set_text_member(const weivel_standard_described_type *type, void *block, const char *name,
                            const char *text) {
    size_t at;
    uint32_t size;
    memcpy(&size, block, sizeof size);
    for (at = 0; at < type->member_count; at++) {
        const weivel_standard_described_member *member = &type->members[at];
        if (member->kind == (uint32_t)WEIVEL_STANDARD_DESCRIBED_TEXT && strcmp(member->name, name) == 0 &&
            member->offset + sizeof text <= size) {
            memcpy((char *)block + member->offset, &text, sizeof text);
        }
    }
}

void engine_fill_refusal(const engine_shape *shape, size_t operation, void *refusal, const char *detail) {
    const weivel_standard_described_operation *described = &shape->description->operations[operation];
    const weivel_standard_described_type *type;
    if (refusal == NULL || !engine_takes_refusal(shape, operation)) {
        return;
    }
    type = type_named(shape->description, described->parameters[described->parameter_count - 1].type);
    if (type == NULL) {
        return;
    }
    set_text_member(type, refusal, "detail", detail);
    set_text_member(type, refusal, "fix", "connect the two programs again; nothing on this side can mend it");
}
