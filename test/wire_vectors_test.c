/**
 * @file
 * Sits the wire's byte vectors in `test/wire/vectors/`, written in the conformance kit's shape so they can move there
 * whole: `wire.encode` builds the given value from JSON by walking the contract's description, encodes it, compares
 * the bytes, then decodes those bytes and encodes what arrived, which must give the same bytes again; `wire.decode`
 * refuses the given bytes at the given path; `wire.contract` refuses the contract at the given path.
 *
 * The JSON for a value: an integer kind as a number or a decimal string, an F64 as a number or {"bits": "<hex>"}, a
 * TEXT as a string or null, TEXTS as a list, BYTES as hex, a struct as an object by member name (an absent member
 * zero, a counting SIZE never written), a POINTER as null or its element, an ARRAY as a list, a VALUE as the JSON it
 * is (absent for NONE), and a HANDLE as its id, a handle standing for the address equal to its id.
 */

#include "allocation.h"
#include "check.h"
#include "files.h"
#include "wire/probe.h"
#include "wire/refused.h"

#include "weivel/json.h"
#include "weivel/wire.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>

#define MOST_PARAMETERS 16

/** Every block a vector's build took, freed together. */
typedef struct built_blocks {
    void **items;
    size_t count;
    size_t capacity;
} built_blocks;

static built_blocks blocks;

static void *take_zeroed(size_t size) {
    void *block = calloc(1, size == 0 ? 1 : size);
    if (block == NULL || (blocks.count == blocks.capacity &&
                          (blocks.items = realloc(blocks.items, (blocks.capacity = blocks.capacity * 2 + 16) *
                                                                    sizeof *blocks.items)) == NULL)) {
        fprintf(stderr, "wire_vectors_test: out of memory\n");
        exit(2);
    }
    blocks.items[blocks.count++] = block;
    return block;
}

static void free_blocks(void) {
    size_t at;
    for (at = 0; at < blocks.count; at++) {
        free(blocks.items[at]);
    }
    blocks.count = 0;
}

static const weivel_standard_description *contract_named(const char *name) {
    if (strcmp(name, "probe") == 0) {
        return wire_probe_description();
    }
    if (strcmp(name, "takes_definition") == 0) {
        return wire_takes_definition_description();
    }
    if (strcmp(name, "answers_definition") == 0) {
        return wire_answers_definition_description();
    }
    return NULL;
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

static size_t operation_named(const weivel_standard_description *description, const char *name) {
    size_t at;
    for (at = 0; at < description->operation_count; at++) {
        if (strcmp(description->operations[at].name, name) == 0) {
            return at;
        }
    }
    return SIZE_MAX;
}

static weivel_standard_wire_part part_named(const char *name) {
    if (strcmp(name, "inputs") == 0) {
        return WEIVEL_STANDARD_WIRE_INPUTS;
    }
    return strcmp(name, "answers") == 0 ? WEIVEL_STANDARD_WIRE_ANSWERS : WEIVEL_STANDARD_WIRE_REFUSAL;
}

static int hex_digit(char character) {
    if (character >= '0' && character <= '9') {
        return character - '0';
    }
    if (character >= 'a' && character <= 'f') {
        return character - 'a' + 10;
    }
    return -1;
}

/** Hex, spaces between bytes allowed, into a block; its length in `*length`. */
static uint8_t *bytes_of_hex(const char *hex, size_t *length) {
    uint8_t *bytes = take_zeroed(strlen(hex) / 2 + 1);
    int high = -1;
    *length = 0;
    for (; *hex != '\0'; hex++) {
        int digit = hex_digit(*hex);
        if (digit < 0) {
            continue;
        }
        if (high < 0) {
            high = digit;
        } else {
            bytes[(*length)++] = (uint8_t)(high * 16 + digit);
            high = -1;
        }
    }
    return bytes;
}

static uint64_t unsigned_of(const weivel_json_value *json) {
    int64_t whole = 0;
    if (weivel_json_kind_of(json) == WEIVEL_JSON_STRING) {
        return (uint64_t)strtoull(weivel_json_as_string(json), NULL, 10);
    }
    weivel_json_as_int64(json, &whole);
    return (uint64_t)whole;
}

static int64_t signed_of(const weivel_json_value *json) {
    int64_t whole = 0;
    if (weivel_json_kind_of(json) == WEIVEL_JSON_STRING) {
        return (int64_t)strtoll(weivel_json_as_string(json), NULL, 10);
    }
    weivel_json_as_int64(json, &whole);
    return whole;
}

static double double_of(const weivel_json_value *json) {
    const weivel_json_value *bits = weivel_json_object_get(json, "bits");
    double number = 0;
    if (bits != NULL) {
        uint64_t raw = (uint64_t)strtoull(weivel_json_as_string(bits), NULL, 16);
        memcpy(&number, &raw, sizeof number);
        return number;
    }
    weivel_json_as_double(json, &number);
    return number;
}

static const char *text_of(const weivel_json_value *json) {
    const char *text = weivel_json_as_string(json);
    char *copy;
    if (text == NULL) {
        return NULL;
    }
    copy = take_zeroed(strlen(text) + 1);
    memcpy(copy, text, strlen(text));
    return copy;
}

static void build_value(const weivel_json_value *json, weivel_standard_value *value);

static void build_list(const weivel_json_value *json, weivel_standard_value *value) {
    size_t count = weivel_json_array_length(json);
    weivel_standard_value *items = take_zeroed(count * sizeof *items);
    size_t at;
    for (at = 0; at < count; at++) {
        build_value(weivel_json_array_at(json, at), &items[at]);
    }
    value->kind = WEIVEL_STANDARD_VALUE_LIST;
    value->items = count == 0 ? NULL : items;
    value->count = count;
}

static void build_record(const weivel_json_value *json, weivel_standard_value *value) {
    size_t count = weivel_json_object_size(json);
    weivel_standard_entry *entries = take_zeroed(count * sizeof *entries);
    size_t at;
    for (at = 0; at < count; at++) {
        entries[at].key = weivel_json_object_key_at(json, at);
        entries[at].key_length = strlen(entries[at].key);
        build_value(weivel_json_object_value_at(json, at), &entries[at].value);
    }
    value->kind = WEIVEL_STANDARD_VALUE_RECORD;
    value->entries = count == 0 ? NULL : entries;
    value->count = count;
}

static void build_value(const weivel_json_value *json, weivel_standard_value *value) {
    int boolean = 0;
    memset(value, 0, sizeof *value);
    switch (weivel_json_kind_of(json)) {
    case WEIVEL_JSON_NULL:
        value->kind = json == NULL ? WEIVEL_STANDARD_VALUE_NONE : WEIVEL_STANDARD_VALUE_NULL;
        return;
    case WEIVEL_JSON_BOOL:
        weivel_json_as_bool(json, &boolean);
        value->kind = WEIVEL_STANDARD_VALUE_BOOLEAN;
        value->boolean = (uint32_t)boolean;
        return;
    case WEIVEL_JSON_NUMBER:
        value->kind = WEIVEL_STANDARD_VALUE_NUMBER;
        weivel_json_as_double(json, &value->number);
        return;
    case WEIVEL_JSON_STRING:
        value->kind = WEIVEL_STANDARD_VALUE_TEXT;
        value->text = text_of(json);
        value->length = weivel_json_string_length(json);
        return;
    case WEIVEL_JSON_ARRAY:
        build_list(json, value);
        return;
    default:
        build_record(json, value);
        return;
    }
}

/** What a member or a parameter is, as far as building it needs. */
typedef struct built_kind {
    uint32_t kind;
    uint32_t element;
    const char *type;
} built_kind;

static size_t element_size(const weivel_standard_description *description, const built_kind *kind) {
    switch (kind->element) {
    case WEIVEL_STANDARD_DESCRIBED_U32:
        return sizeof(uint32_t);
    case WEIVEL_STANDARD_DESCRIBED_SIZE:
        return sizeof(size_t);
    case WEIVEL_STANDARD_DESCRIBED_VALUE:
        return sizeof(weivel_standard_value);
    case WEIVEL_STANDARD_DESCRIBED_STRUCT:
        return type_named(description, kind->type)->size;
    default:
        return sizeof(uint64_t);
    }
}

static void build_struct(const weivel_standard_description *description, const weivel_standard_described_type *type,
                         const weivel_json_value *json, unsigned char *at);

static void build_scalar(uint32_t kind, const weivel_json_value *json, void *at) {
    uint32_t u32 = (uint32_t)unsigned_of(json);
    uint64_t u64 = unsigned_of(json);
    int64_t i64 = signed_of(json);
    double f64 = double_of(json);
    size_t size = (size_t)unsigned_of(json);
    switch (kind) {
    case WEIVEL_STANDARD_DESCRIBED_U32:
        memcpy(at, &u32, sizeof u32);
        return;
    case WEIVEL_STANDARD_DESCRIBED_U64:
        memcpy(at, &u64, sizeof u64);
        return;
    case WEIVEL_STANDARD_DESCRIBED_I64:
        memcpy(at, &i64, sizeof i64);
        return;
    case WEIVEL_STANDARD_DESCRIBED_F64:
        memcpy(at, &f64, sizeof f64);
        return;
    default:
        memcpy(at, &size, sizeof size);
        return;
    }
}

static void build_element(const weivel_standard_description *description, const built_kind *kind,
                          const weivel_json_value *json, unsigned char *at) {
    if (kind->element == WEIVEL_STANDARD_DESCRIBED_STRUCT) {
        build_struct(description, type_named(description, kind->type), json, at);
    } else if (kind->element == WEIVEL_STANDARD_DESCRIBED_VALUE) {
        build_value(json, (weivel_standard_value *)at);
    } else {
        build_scalar(kind->element, json, at);
    }
}

/** Builds one member or input at `at`, as C holds it; a counted kind answers its count. */
static size_t build_slot(const weivel_standard_description *description, const built_kind *kind,
                         const weivel_json_value *json, void *at) {
    size_t count = weivel_json_kind_of(json) == WEIVEL_JSON_ARRAY ? weivel_json_array_length(json) : 0;
    const void *pointer = NULL;
    size_t index;
    switch (kind->kind) {
    case WEIVEL_STANDARD_DESCRIBED_TEXT:
        pointer = text_of(json);
        break;
    case WEIVEL_STANDARD_DESCRIBED_TEXTS: {
        const char **texts = take_zeroed(count * sizeof *texts);
        for (index = 0; index < count; index++) {
            texts[index] = text_of(weivel_json_array_at(json, index));
        }
        pointer = count == 0 ? NULL : texts;
        break;
    }
    case WEIVEL_STANDARD_DESCRIBED_BYTES:
        pointer = bytes_of_hex(weivel_json_as_string(json), &count);
        pointer = count == 0 ? NULL : pointer;
        break;
    case WEIVEL_STANDARD_DESCRIBED_ARRAY: {
        size_t stride = element_size(description, kind);
        unsigned char *items = take_zeroed(count * stride);
        for (index = 0; index < count; index++) {
            build_element(description, kind, weivel_json_array_at(json, index), items + index * stride);
        }
        pointer = count == 0 ? NULL : items;
        break;
    }
    case WEIVEL_STANDARD_DESCRIBED_POINTER:
        if (weivel_json_kind_of(json) != WEIVEL_JSON_NULL) {
            built_kind element = {kind->element, kind->element, kind->type};
            void *pointed = take_zeroed(element_size(description, &element));
            build_element(description, &element, json, pointed);
            pointer = pointed;
        }
        break;
    case WEIVEL_STANDARD_DESCRIBED_STRUCT:
        build_struct(description, type_named(description, kind->type), json, at);
        return 0;
    case WEIVEL_STANDARD_DESCRIBED_VALUE:
        build_value(json, at);
        return 0;
    case WEIVEL_STANDARD_DESCRIBED_HANDLE:
        pointer = (const void *)(uintptr_t)unsigned_of(json);
        break;
    default:
        build_scalar(kind->kind, json, at);
        return 0;
    }
    memcpy(at, &pointer, sizeof pointer);
    return count;
}

static void build_struct(const weivel_standard_description *description, const weivel_standard_described_type *type,
                         const weivel_json_value *json, unsigned char *at) {
    size_t member;
    for (member = 0; member < type->member_count; member++) {
        const weivel_standard_described_member *described = &type->members[member];
        built_kind kind = {described->kind, described->element, described->type};
        const weivel_json_value *given = weivel_json_object_get(json, described->name);
        size_t count;
        size_t counter;
        if (member == 0 && strcmp(described->name, "size") == 0) {
            uint32_t size = (uint32_t)type->size;
            memcpy(at, &size, sizeof size);
            continue;
        }
        if (given == NULL && described->kind != WEIVEL_STANDARD_DESCRIBED_VALUE) {
            continue;
        }
        count = build_slot(description, &kind, given, at + described->offset);
        for (counter = 0; described->count != NULL && counter < type->member_count; counter++) {
            if (strcmp(type->members[counter].name, described->count) == 0) {
                memcpy(at + type->members[counter].offset, &count, sizeof count);
            }
        }
    }
}

/** One parameter's variable as C passes it, and what an answer points at. */
typedef union argument_slot {
    uint64_t word;
    double number;
    void *pointer;
} argument_slot;

typedef struct built_call {
    const weivel_standard_described_operation *operation;
    argument_slot slots[MOST_PARAMETERS];
    void *arguments[MOST_PARAMETERS];
} built_call;

static int in_part(const weivel_standard_described_operation *operation, size_t at, weivel_standard_wire_part part) {
    const weivel_standard_described_parameter *parameter = &operation->parameters[at + 1];
    uint32_t role = WEIVEL_STANDARD_DESCRIBED_REFUSAL;
    if (part == WEIVEL_STANDARD_WIRE_INPUTS) {
        return operation->returns == WEIVEL_STANDARD_DESCRIBED_NOTHING ||
               parameter->role == WEIVEL_STANDARD_DESCRIBED_INPUT;
    }
    if (part == WEIVEL_STANDARD_WIRE_ANSWERS) {
        role = WEIVEL_STANDARD_DESCRIBED_ANSWER;
    }
    return parameter->role == role;
}

/** An empty answer for the consumer to receive into: a struct with its size, a tree, or a scalar's room. */
static void *empty_answer(const weivel_standard_description *description,
                          const weivel_standard_described_parameter *parameter) {
    const weivel_standard_described_type *type = type_named(description, parameter->type);
    void *answer;
    if (parameter->kind == WEIVEL_STANDARD_DESCRIBED_POINTER && type != NULL) {
        uint32_t size = (uint32_t)type->size;
        answer = take_zeroed(type->size);
        memcpy(answer, &size, sizeof size);
        return answer;
    }
    if (parameter->kind == WEIVEL_STANDARD_DESCRIBED_VALUE) {
        weivel_standard_value_tree *tree = take_zeroed(sizeof *tree);
        tree->size = (uint32_t)sizeof *tree;
        return tree;
    }
    return take_zeroed(sizeof(argument_slot));
}

static void prepare_call(const weivel_standard_description *description, size_t operation, built_call *call) {
    size_t at;
    memset(call, 0, sizeof *call);
    call->operation = &description->operations[operation];
    for (at = 0; at + 1 < call->operation->parameter_count && at < MOST_PARAMETERS; at++) {
        const weivel_standard_described_parameter *parameter = &call->operation->parameters[at + 1];
        call->arguments[at] = &call->slots[at];
        if (parameter->role != WEIVEL_STANDARD_DESCRIBED_INPUT &&
            call->operation->returns == WEIVEL_STANDARD_DESCRIBED_STATUS) {
            call->slots[at].pointer = empty_answer(description, parameter);
        }
    }
}

static size_t parameter_named(const weivel_standard_described_operation *operation, const char *name) {
    size_t at;
    for (at = 1; name != NULL && at < operation->parameter_count; at++) {
        if (strcmp(operation->parameters[at].name, name) == 0) {
            return at - 1;
        }
    }
    return SIZE_MAX;
}

static void build_call(const weivel_standard_description *description, built_call *call,
                       weivel_standard_wire_part part, const weivel_json_value *value) {
    size_t at;
    for (at = 0; at + 1 < call->operation->parameter_count; at++) {
        const weivel_standard_described_parameter *parameter = &call->operation->parameters[at + 1];
        built_kind kind = {parameter->kind, parameter->element, parameter->type};
        const weivel_json_value *given = weivel_json_object_get(value, parameter->name);
        size_t counter = parameter_named(call->operation, parameter->count);
        size_t count;
        if (!in_part(call->operation, at, part) || given == NULL) {
            continue;
        }
        if (part == WEIVEL_STANDARD_WIRE_INPUTS) {
            count = build_slot(description, &kind, given, &call->slots[at]);
            if (counter != SIZE_MAX) {
                memcpy(&call->slots[counter], &count, sizeof count);
            }
        } else if (parameter->kind == WEIVEL_STANDARD_DESCRIBED_POINTER) {
            build_struct(description, type_named(description, parameter->type), given, call->slots[at].pointer);
        } else if (parameter->kind == WEIVEL_STANDARD_DESCRIBED_VALUE) {
            build_value(given, &((weivel_standard_value_tree *)call->slots[at].pointer)->root);
        } else {
            build_slot(description, &kind, given, call->slots[at].pointer);
        }
    }
}

static weivel_status identify_address(void *context, const char *type, void *handle, uint64_t *id) {
    (void)context;
    (void)type;
    *id = (uint64_t)(uintptr_t)handle;
    return WEIVEL_STATUS_OK;
}

static weivel_status find_address(void *context, const char *type, uint64_t id, void **handle) {
    (void)context;
    (void)type;
    *handle = (void *)(uintptr_t)id;
    return WEIVEL_STATUS_OK;
}

static const weivel_standard_wire_handles HANDLES = {sizeof(weivel_standard_wire_handles), NULL, identify_address,
                                                     find_address};

static char *hex_of(const uint8_t *bytes, size_t length) {
    char *hex = take_zeroed(length * 2 + 1);
    size_t at;
    for (at = 0; at < length; at++) {
        snprintf(hex + at * 2, 3, "%02x", bytes[at]);
    }
    return hex;
}

/** Frees what a decode answered into the call: its storages, and each answered struct's or tree's storage. */
static void release_arrived(const weivel_standard_description *description, built_call *call, void **storages) {
    size_t at;
    for (at = 0; at + 1 < call->operation->parameter_count; at++) {
        const weivel_standard_described_parameter *parameter = &call->operation->parameters[at + 1];
        const weivel_standard_described_type *type = type_named(description, parameter->type);
        size_t member;
        weivel_standard_wire_storage_release(storages[at]);
        if (parameter->role == WEIVEL_STANDARD_DESCRIBED_INPUT) {
            continue;
        }
        if (parameter->kind == WEIVEL_STANDARD_DESCRIBED_VALUE) {
            weivel_standard_wire_storage_release(((weivel_standard_value_tree *)call->slots[at].pointer)->storage);
        }
        for (member = 0; type != NULL && member < type->member_count; member++) {
            if (type->members[member].kind == WEIVEL_STANDARD_DESCRIBED_STORAGE) {
                void *storage;
                memcpy(&storage, (unsigned char *)call->slots[at].pointer + type->members[member].offset,
                       sizeof storage);
                weivel_standard_wire_storage_release(storage);
            }
        }
    }
}

static int encoded_as(const weivel_standard_wire_contract *contract, size_t operation, weivel_standard_wire_part part,
                      built_call *call, const char *expected, const char *id) {
    weivel_standard_wire_buffer buffer;
    weivel_standard_refusal refusal;
    int matched;
    memset(&buffer, 0, sizeof buffer);
    buffer.size = (uint32_t)sizeof buffer;
    memset(&refusal, 0, sizeof refusal);
    refusal.size = (uint32_t)sizeof refusal;
    if (weivel_standard_wire_encode(contract, operation, part, call->arguments, &HANDLES, NULL, &buffer, &refusal) !=
        WEIVEL_STATUS_OK) {
        fprintf(stderr, "%s: refused at %s: %s\n", id, refusal.path, refusal.detail);
        weivel_standard_refusal_release(&refusal);
        return 0;
    }
    matched = strcmp(hex_of(buffer.bytes, buffer.length), expected) == 0;
    if (!matched) {
        fprintf(stderr, "%s:\n  expected %s\n  encoded  %s\n", id, expected, hex_of(buffer.bytes, buffer.length));
    }
    weivel_standard_wire_buffer_release(&buffer);
    return matched;
}

static void sit_encode(const weivel_standard_description *description, const weivel_json_value *given,
                       const weivel_json_value *then, const char *id) {
    weivel_standard_wire_contract *contract = NULL;
    size_t operation = operation_named(description, weivel_json_as_string(weivel_json_object_get(given, "operation")));
    weivel_standard_wire_part part = part_named(weivel_json_as_string(weivel_json_object_get(given, "part")));
    size_t length = 0;
    const uint8_t *bytes = bytes_of_hex(weivel_json_as_string(weivel_json_object_get(then, "bytes")), &length);
    const char *expected = hex_of(bytes, length);
    void *storages[MOST_PARAMETERS] = {0};
    built_call sent;
    built_call arrived;
    CHECK(weivel_standard_wire_contract_make(description, &contract, NULL) == WEIVEL_STATUS_OK);
    prepare_call(description, operation, &sent);
    build_call(description, &sent, part, weivel_json_object_get(given, "value"));
    CHECK(encoded_as(contract, operation, part, &sent, expected, id));
    prepare_call(description, operation, &arrived);
    CHECK(weivel_standard_wire_decode(contract, operation, part, length == 0 ? NULL : bytes, length,
                                      arrived.arguments, &HANDLES, NULL, storages, NULL) == WEIVEL_STATUS_OK);
    CHECK(encoded_as(contract, operation, part, &arrived, expected, id));
    release_arrived(description, &arrived, storages);
    weivel_standard_wire_contract_release(contract);
}

static void sit_decode(const weivel_standard_description *description, const weivel_json_value *given,
                       const weivel_json_value *then, const char *id) {
    weivel_standard_wire_contract *contract = NULL;
    size_t operation = operation_named(description, weivel_json_as_string(weivel_json_object_get(given, "operation")));
    weivel_standard_wire_part part = part_named(weivel_json_as_string(weivel_json_object_get(given, "part")));
    size_t length = 0;
    const uint8_t *bytes = bytes_of_hex(weivel_json_as_string(weivel_json_object_get(given, "bytes")), &length);
    void *storages[MOST_PARAMETERS] = {0};
    weivel_standard_refusal refusal;
    built_call arrived;
    memset(&refusal, 0, sizeof refusal);
    refusal.size = (uint32_t)sizeof refusal;
    CHECK(weivel_standard_wire_contract_make(description, &contract, NULL) == WEIVEL_STATUS_OK);
    prepare_call(description, operation, &arrived);
    CHECK(weivel_standard_wire_decode(contract, operation, part, length == 0 ? NULL : bytes, length,
                                      arrived.arguments, &HANDLES, NULL, storages,
                                      &refusal) == WEIVEL_STATUS_MALFORMED);
    check_text(refusal.path, weivel_json_as_string(weivel_json_object_get(then, "path")), id);
    weivel_standard_refusal_release(&refusal);
    weivel_standard_wire_contract_release(contract);
}

static void sit_contract(const weivel_standard_description *description, const weivel_json_value *then,
                         const char *id) {
    weivel_standard_wire_contract *contract = NULL;
    weivel_standard_refusal refusal;
    memset(&refusal, 0, sizeof refusal);
    refusal.size = (uint32_t)sizeof refusal;
    CHECK(weivel_standard_wire_contract_make(description, &contract, &refusal) == WEIVEL_STATUS_REFUSED);
    check_text(refusal.path, weivel_json_as_string(weivel_json_object_get(then, "path")), id);
    weivel_standard_refusal_release(&refusal);
}

static void sit_vector(const char *path) {
    char *text = NULL;
    size_t length = 0;
    weivel_json_value *vector;
    const weivel_json_value *given;
    const weivel_json_value *then;
    const char *op;
    const char *id;
    const weivel_standard_description *description;
    if (weivel_standard_files_read(path, &text, &length) != WEIVEL_STANDARD_FILES_DONE) {
        CHECK(!"a vector could not be read");
        return;
    }
    vector = weivel_json_parse(text, length, NULL);
    weivel_standard_memory_release(text);
    given = weivel_json_object_get(vector, "given");
    then = weivel_json_object_get(vector, "then");
    op = weivel_json_as_string(weivel_json_object_get(vector, "op"));
    id = weivel_json_as_string(weivel_json_object_get(vector, "id"));
    description = contract_named(weivel_json_as_string(weivel_json_object_get(given, "contract")));
    CHECK(vector != NULL && op != NULL && id != NULL && description != NULL);
    if (vector != NULL && op != NULL && id != NULL && description != NULL) {
        if (strcmp(op, "wire.encode") == 0) {
            sit_encode(description, given, then, id);
        } else if (strcmp(op, "wire.decode") == 0) {
            sit_decode(description, given, then, id);
        } else {
            sit_contract(description, then, id);
        }
    }
    free_blocks();
    weivel_json_free(vector);
}

int main(void) {
    weivel_standard_file_names names;
    size_t at;
    memset(&names, 0, sizeof names);
    CHECK(weivel_standard_files_list(WEIVEL_WIRE_VECTORS, &names) == WEIVEL_STANDARD_FILES_DONE);
    CHECK(names.count >= 27);
    for (at = 0; at < names.count; at++) {
        char path[1024];
        snprintf(path, sizeof path, "%s/%s", WEIVEL_WIRE_VECTORS, names.items[at]);
        sit_vector(path);
    }
    printf("wire_vectors_test: sat %zu vectors\n", names.count);
    weivel_standard_file_names_release(&names);
    free(blocks.items);
    return check_summary("wire_vectors_test");
}
