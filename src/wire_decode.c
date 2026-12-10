#include "wire_bytes.h"
#include "wire_contract.h"
#include "wire_walk.h"

#include "allocation.h"
#include "sized.h"

#include "weivel/value.h"

#include <math.h>
#include <string.h>

/**
 * Reads a part twice over the same bytes: first measuring, with no `base`, which checks every byte and sizes what the
 * part takes, then filling the one block measured, so nothing hostile bytes say is allocated before it was checked.
 */
typedef struct wire_reader {
    const weivel_standard_wire_contract *contract;
    const uint8_t *bytes;
    size_t length;
    size_t position;
    unsigned char *base;
    size_t used;
    size_t capacity;
    size_t nodes;
    const weivel_standard_wire_handles *handles;
    weivel_standard_wire_limits limits;
    wire_failure failure;
} wire_reader;

typedef union widest_field {
    double number;
    void *pointer;
    uint64_t integer;
} widest_field;

static int is_measuring(const wire_reader *reader) {
    return reader->base == NULL;
}

/** Takes `bytes` at the next aligned place in the block, NULL while measuring; 0 past what the part may take. */
static int take(wire_reader *reader, size_t bytes, void **taken, const weivel_standard_field_path *path) {
    size_t alignment = sizeof(widest_field);
    size_t start = (reader->used + alignment - 1) / alignment * alignment;
    *taken = NULL;
    if (start < reader->used || start > reader->capacity || bytes > reader->capacity - start) {
        return weivel_standard_wire_fail(&reader->failure, path, "the part takes more memory than the limit");
    }
    if (!is_measuring(reader)) {
        *taken = reader->base + start;
    }
    reader->used = start + bytes;
    return 1;
}

static int take_array(wire_reader *reader, size_t count, size_t stride, void **taken,
                      const weivel_standard_field_path *path) {
    if (stride != 0 && count > SIZE_MAX / stride) {
        return weivel_standard_wire_fail(&reader->failure, path, "the part takes more memory than the limit");
    }
    return take(reader, count * stride, taken, path);
}

static int count_nodes(wire_reader *reader, size_t nodes, const weivel_standard_field_path *path) {
    if (nodes > reader->limits.nodes - reader->nodes) {
        return weivel_standard_wire_fail(&reader->failure, path, "the part holds more nodes than the limit");
    }
    reader->nodes += nodes;
    return 1;
}

static int read_bytes(wire_reader *reader, size_t length, const uint8_t **at, const weivel_standard_field_path *path) {
    *at = NULL;
    if (length > reader->length - reader->position) {
        return weivel_standard_wire_fail(&reader->failure, path, "the bytes end before what they say follows");
    }
    *at = reader->bytes + reader->position;
    reader->position += length;
    return 1;
}

static int read_u8(wire_reader *reader, uint8_t *value, const weivel_standard_field_path *path) {
    const uint8_t *at = NULL;
    *value = 0;
    if (!read_bytes(reader, 1, &at, path)) {
        return 0;
    }
    *value = at[0];
    return 1;
}

static int read_u32(wire_reader *reader, uint32_t *value, const weivel_standard_field_path *path) {
    const uint8_t *at = NULL;
    *value = 0;
    if (!read_bytes(reader, 4, &at, path)) {
        return 0;
    }
    *value = wire_get_u32(at);
    return 1;
}

static int read_u64(wire_reader *reader, uint64_t *value, const weivel_standard_field_path *path) {
    const uint8_t *at = NULL;
    *value = 0;
    if (!read_bytes(reader, 8, &at, path)) {
        return 0;
    }
    *value = wire_get_u64(at);
    return 1;
}

static int read_presence(wire_reader *reader, int *present, const weivel_standard_field_path *path) {
    uint8_t byte = 0;
    *present = 0;
    if (!read_u8(reader, &byte, path)) {
        return 0;
    }
    if (byte > 1) {
        return weivel_standard_wire_fail(&reader->failure, path, "a presence byte is neither 0 nor 1");
    }
    *present = byte;
    return 1;
}

/** A count the rest of the part must hold at least `smallest` bytes for each of, checked before anything is taken. */
static int read_count(wire_reader *reader, size_t smallest, size_t *count, const weivel_standard_field_path *path) {
    uint32_t read = 0;
    *count = 0;
    if (!read_u32(reader, &read, path)) {
        return 0;
    }
    if (smallest != 0 && read > (reader->length - reader->position) / smallest) {
        return weivel_standard_wire_fail(&reader->failure, path, "a count says more than the bytes left hold");
    }
    *count = read;
    return 1;
}

/** Copies `length` bytes of well-formed UTF-8 holding no NUL into the block, NUL-terminated. */
static int read_text_bytes(wire_reader *reader, size_t length, const char **text,
                           const weivel_standard_field_path *path) {
    const uint8_t *at = NULL;
    void *taken = NULL;
    if (length == SIZE_MAX || !read_bytes(reader, length, &at, path)) {
        return length == SIZE_MAX ? weivel_standard_wire_fail(&reader->failure, path, "a text is too long") : 0;
    }
    if (is_measuring(reader) && !weivel_standard_wire_text_is_clean((const char *)at, length)) {
        return weivel_standard_wire_fail(&reader->failure, path, "a text holds NUL or ill-formed UTF-8");
    }
    if (!take(reader, length + 1, &taken, path)) {
        return 0;
    }
    if (taken != NULL) {
        memcpy(taken, at, length);
        ((char *)taken)[length] = '\0';
    }
    *text = taken;
    return 1;
}

static int read_text(wire_reader *reader, const char **text, const weivel_standard_field_path *path) {
    int present = 0;
    size_t length = 0;
    *text = NULL;
    if (!read_presence(reader, &present, path)) {
        return 0;
    }
    if (!present) {
        return 1;
    }
    return count_nodes(reader, 1, path) && read_count(reader, 1, &length, path) &&
           read_text_bytes(reader, length, text, path);
}

static int read_value(wire_reader *reader, weivel_standard_value *into, uint32_t depth, size_t value_depth,
                      const weivel_standard_field_path *path);

static int read_value_items(wire_reader *reader, weivel_standard_value *made, uint32_t depth, size_t value_depth,
                            const weivel_standard_field_path *path) {
    weivel_standard_value *items;
    void *taken = NULL;
    size_t count = 0;
    size_t at;
    if (!read_count(reader, 1, &count, path) || !take_array(reader, count, sizeof *items, &taken, path)) {
        return 0;
    }
    items = taken;
    for (at = 0; at < count; at++) {
        weivel_standard_field_path item = {path, NULL, at};
        if (!read_value(reader, items == NULL ? NULL : &items[at], depth + 1, value_depth + 1, &item)) {
            return 0;
        }
    }
    made->items = count == 0 ? NULL : items;
    made->count = count;
    return 1;
}

/** Read while filling, once the keys are made: measuring checks the bytes, and filling holds the keys to compare. */
static int record_keys_are_unique(wire_reader *reader, const weivel_standard_entry *entries, size_t count,
                                  const weivel_standard_field_path *path) {
    int out_of_memory = 0;
    if (weivel_standard_wire_keys_repeat(entries, count, &out_of_memory)) {
        return weivel_standard_wire_fail(&reader->failure, path, "a record holds a key twice");
    }
    return !out_of_memory || weivel_standard_wire_fail_memory(&reader->failure);
}

static int read_value_entries(wire_reader *reader, weivel_standard_value *made, uint32_t depth, size_t value_depth,
                              const weivel_standard_field_path *path) {
    weivel_standard_entry *entries;
    void *taken = NULL;
    size_t count = 0;
    size_t at;
    if (!read_count(reader, 5, &count, path) || !take_array(reader, count, sizeof *entries, &taken, path)) {
        return 0;
    }
    entries = taken;
    for (at = 0; at < count; at++) {
        weivel_standard_field_path item = {path, NULL, at};
        weivel_standard_entry entry;
        size_t key_length = 0;
        memset(&entry, 0, sizeof entry);
        if (!read_count(reader, 1, &key_length, &item) || !read_text_bytes(reader, key_length, &entry.key, &item) ||
            !read_value(reader, entries == NULL ? NULL : &entries[at].value, depth + 1, value_depth + 1, &item)) {
            return 0;
        }
        if (entries != NULL) {
            entries[at].key = entry.key;
            entries[at].key_length = key_length;
        }
    }
    made->entries = count == 0 ? NULL : entries;
    made->count = count;
    return entries == NULL || record_keys_are_unique(reader, entries, count, path);
}

static int read_value_body(wire_reader *reader, weivel_standard_value *made, uint32_t depth, size_t value_depth,
                           const weivel_standard_field_path *path) {
    uint8_t boolean = 0;
    uint64_t bits = 0;
    switch (made->kind) {
    case WEIVEL_STANDARD_VALUE_NONE:
        return value_depth == 0 || weivel_standard_wire_fail(&reader->failure, path, "a node below the root is NONE");
    case WEIVEL_STANDARD_VALUE_NULL:
        return 1;
    case WEIVEL_STANDARD_VALUE_BOOLEAN:
        if (!read_u8(reader, &boolean, path)) {
            return 0;
        }
        made->boolean = boolean;
        return boolean <= 1 || weivel_standard_wire_fail(&reader->failure, path, "a boolean is not 0 or 1");
    case WEIVEL_STANDARD_VALUE_NUMBER:
        if (!read_u64(reader, &bits, path)) {
            return 0;
        }
        made->number = wire_bits_double(bits);
        return isfinite(made->number) || weivel_standard_wire_fail(&reader->failure, path, "a number is not finite");
    case WEIVEL_STANDARD_VALUE_TEXT:
        return read_count(reader, 1, &made->length, path) &&
               read_text_bytes(reader, made->length, &made->text, path);
    case WEIVEL_STANDARD_VALUE_LIST:
        return read_value_items(reader, made, depth, value_depth, path);
    case WEIVEL_STANDARD_VALUE_RECORD:
        return read_value_entries(reader, made, depth, value_depth, path);
    default:
        return weivel_standard_wire_fail(&reader->failure, path, "a node's kind is not one value.h publishes");
    }
}

static int read_value(wire_reader *reader, weivel_standard_value *into, uint32_t depth, size_t value_depth,
                      const weivel_standard_field_path *path) {
    weivel_standard_value made;
    uint8_t kind = 0;
    if (depth > reader->limits.depth || value_depth > WEIVEL_STANDARD_VALUE_DEPTH_LIMIT) {
        return weivel_standard_wire_fail(&reader->failure, path, "the part nests deeper than the limit");
    }
    if (!count_nodes(reader, 1, path) || !read_u8(reader, &kind, path)) {
        return 0;
    }
    memset(&made, 0, sizeof made);
    made.kind = kind;
    if (!read_value_body(reader, &made, depth, value_depth, path)) {
        return 0;
    }
    if (into != NULL) {
        *into = made;
    }
    return 1;
}

static int read_handle(wire_reader *reader, const wire_field *field, void **handle,
                       const weivel_standard_field_path *path) {
    const weivel_standard_wire_handles *handles = reader->handles;
    uint64_t id = 0;
    weivel_status status;
    *handle = NULL;
    if (!read_u64(reader, &id, path)) {
        return 0;
    }
    if (id == 0) {
        return 1;
    }
    if (handles == NULL || handles->size < WIRE_HANDLES_FIRST_SHAPE || handles->find == NULL) {
        return weivel_standard_wire_fail(&reader->failure, path, "a handle crosses and no handles were given");
    }
    if (!count_nodes(reader, 1, path) || is_measuring(reader)) {
        return !reader->failure.failed;
    }
    status = handles->find(handles->context, field->handle_type, id, handle);
    if (status == WEIVEL_STATUS_OUT_OF_MEMORY) {
        return weivel_standard_wire_fail_memory(&reader->failure);
    }
    if (status != WEIVEL_STATUS_OK || *handle == NULL) {
        return weivel_standard_wire_fail(&reader->failure, path, "the handles found nothing for a handle's id");
    }
    return 1;
}

static int read_scalar(wire_reader *reader, uint32_t kind, void *slot, const weivel_standard_field_path *path) {
    uint32_t u32 = 0;
    uint64_t u64 = 0;
    size_t size;
    switch (kind) {
    case WEIVEL_STANDARD_DESCRIBED_U32:
        if (!read_u32(reader, &u32, path)) {
            return 0;
        }
        if (slot != NULL) {
            memcpy(slot, &u32, sizeof u32);
        }
        return 1;
    case WEIVEL_STANDARD_DESCRIBED_U64:
    case WEIVEL_STANDARD_DESCRIBED_I64:
    case WEIVEL_STANDARD_DESCRIBED_F64:
        if (!read_u64(reader, &u64, path)) {
            return 0;
        }
        if (slot != NULL) {
            memcpy(slot, &u64, sizeof u64);
        }
        return 1;
    case WEIVEL_STANDARD_DESCRIBED_SIZE:
        if (!read_u64(reader, &u64, path)) {
            return 0;
        }
        if (u64 > SIZE_MAX) {
            return weivel_standard_wire_fail(&reader->failure, path, "a size is past what size_t holds here");
        }
        size = (size_t)u64;
        if (slot != NULL) {
            memcpy(slot, &size, sizeof size);
        }
        return 1;
    default:
        return weivel_standard_wire_fail(&reader->failure, path, "a kind the wire does not carry");
    }
}

/** The fewest wire bytes one element of the kind takes, so a count can be checked against what is left. */
static size_t smallest_element(uint32_t element) {
    switch (element) {
    case WEIVEL_STANDARD_DESCRIBED_U32:
        return 4;
    case WEIVEL_STANDARD_DESCRIBED_U64:
    case WEIVEL_STANDARD_DESCRIBED_I64:
    case WEIVEL_STANDARD_DESCRIBED_F64:
    case WEIVEL_STANDARD_DESCRIBED_SIZE:
        return 8;
    case WEIVEL_STANDARD_DESCRIBED_VALUE:
        return 1;
    default:
        return 0;
    }
}

static int read_struct(wire_reader *reader, size_t type_at, unsigned char *base, uint32_t depth,
                       const weivel_standard_field_path *path);

static int read_element(wire_reader *reader, const wire_field *field, unsigned char *element, uint32_t depth,
                        const weivel_standard_field_path *path) {
    if (field->element == WEIVEL_STANDARD_DESCRIBED_STRUCT) {
        return read_struct(reader, field->type, element, depth + 1, path);
    }
    if (field->element == WEIVEL_STANDARD_DESCRIBED_VALUE) {
        return read_value(reader, (weivel_standard_value *)element, depth + 1, 0, path);
    }
    return count_nodes(reader, 1, path) && read_scalar(reader, field->element, element, path);
}

static int read_array(wire_reader *reader, const wire_field *field, void *slot, size_t *count, uint32_t depth,
                      const weivel_standard_field_path *path) {
    size_t stride = weivel_standard_wire_element_size(reader->contract, field->element, field->type);
    unsigned char *items;
    void *taken = NULL;
    size_t at;
    if (!read_count(reader, smallest_element(field->element), count, path) ||
        !count_nodes(reader, *count, path) || !take_array(reader, *count, stride, &taken, path)) {
        return 0;
    }
    reader->nodes -= *count;
    items = taken;
    for (at = 0; at < *count; at++) {
        weivel_standard_field_path item = {path, NULL, at};
        if (!read_element(reader, field, items == NULL ? NULL : items + at * stride, depth, &item)) {
            return 0;
        }
    }
    if (slot != NULL) {
        void *pointer = *count == 0 ? NULL : items;
        memcpy(slot, &pointer, sizeof pointer);
    }
    return 1;
}

static int read_texts(wire_reader *reader, void *slot, size_t *count, const weivel_standard_field_path *path) {
    const char **texts;
    void *taken = NULL;
    size_t at;
    if (!read_count(reader, 1, count, path) || !take_array(reader, *count, sizeof *texts, &taken, path)) {
        return 0;
    }
    texts = taken;
    for (at = 0; at < *count; at++) {
        weivel_standard_field_path item = {path, NULL, at};
        const char *text = NULL;
        if (!read_text(reader, &text, &item)) {
            return 0;
        }
        if (texts != NULL) {
            texts[at] = text;
        }
    }
    if (slot != NULL) {
        void *pointer = *count == 0 ? NULL : (void *)texts;
        memcpy(slot, &pointer, sizeof pointer);
    }
    return 1;
}

static int read_raw_bytes(wire_reader *reader, void *slot, size_t *count, const weivel_standard_field_path *path) {
    const uint8_t *at = NULL;
    void *taken = NULL;
    if (!count_nodes(reader, 1, path) || !read_count(reader, 1, count, path) ||
        !read_bytes(reader, *count, &at, path) || (*count > 0 && !take(reader, *count, &taken, path))) {
        return 0;
    }
    if (taken != NULL) {
        memcpy(taken, at, *count);
    }
    if (slot != NULL) {
        memcpy(slot, &taken, sizeof taken);
    }
    return 1;
}

static int read_pointer(wire_reader *reader, const wire_field *field, void *slot, uint32_t depth,
                        const weivel_standard_field_path *path) {
    int present = 0;
    void *taken = NULL;
    if (!read_presence(reader, &present, path)) {
        return 0;
    }
    if (present) {
        int is_value = field->element == WEIVEL_STANDARD_DESCRIBED_VALUE;
        size_t size = is_value ? sizeof(weivel_standard_value) : reader->contract->types[field->type].size;
        if (!take(reader, size, &taken, path)) {
            return 0;
        }
        if (is_value ? !read_value(reader, taken, depth + 1, 0, path)
                     : !read_struct(reader, field->type, taken, depth + 1, path)) {
            return 0;
        }
    }
    if (slot != NULL) {
        memcpy(slot, &taken, sizeof taken);
    }
    return 1;
}

/**
 * Reads one member or input of the field's kind into `slot`, as C holds it, or into nothing while measuring; a
 * counted kind leaves its count in `count`.
 */
static int read_slot(wire_reader *reader, const wire_field *field, void *slot, size_t *count, uint32_t depth,
                     const weivel_standard_field_path *path) {
    const char *text = NULL;
    void *handle = NULL;
    switch (field->kind) {
    case WEIVEL_STANDARD_DESCRIBED_TEXT:
        if (!read_text(reader, &text, path)) {
            return 0;
        }
        if (slot != NULL) {
            memcpy(slot, &text, sizeof text);
        }
        return 1;
    case WEIVEL_STANDARD_DESCRIBED_TEXTS:
        return read_texts(reader, slot, count, path);
    case WEIVEL_STANDARD_DESCRIBED_BYTES:
        return read_raw_bytes(reader, slot, count, path);
    case WEIVEL_STANDARD_DESCRIBED_STRUCT:
        return read_struct(reader, field->type, slot, depth, path);
    case WEIVEL_STANDARD_DESCRIBED_POINTER:
        return read_pointer(reader, field, slot, depth, path);
    case WEIVEL_STANDARD_DESCRIBED_ARRAY:
        return read_array(reader, field, slot, count, depth, path);
    case WEIVEL_STANDARD_DESCRIBED_VALUE:
        return read_value(reader, slot, depth + 1, 0, path);
    case WEIVEL_STANDARD_DESCRIBED_HANDLE:
        if (!read_handle(reader, field, &handle, path)) {
            return 0;
        }
        if (slot != NULL) {
            memcpy(slot, &handle, sizeof handle);
        }
        return 1;
    default:
        return count_nodes(reader, 1, path) && read_scalar(reader, field->kind, slot, path);
    }
}

static int read_struct(wire_reader *reader, size_t type_at, unsigned char *base, uint32_t depth,
                       const weivel_standard_field_path *path) {
    const wire_type *type = &reader->contract->types[type_at];
    size_t member;
    if (depth > reader->limits.depth) {
        return weivel_standard_wire_fail(&reader->failure, path, "the part nests deeper than the limit");
    }
    if (!count_nodes(reader, 1, path)) {
        return 0;
    }
    if (base != NULL) {
        memset(base, 0, type->size);
        if (type->sized) {
            uint32_t size = (uint32_t)type->size;
            memcpy(base, &size, sizeof size);
        }
    }
    for (member = 0; member < type->field_count; member++) {
        const wire_field *field = &type->fields[member];
        weivel_standard_field_path step = {path, field->name, 0};
        size_t count = 0;
        if (field->treatment != WIRE_CROSSES) {
            continue;
        }
        if (!read_slot(reader, field, base == NULL ? NULL : base + field->offset, &count, depth, &step)) {
            return 0;
        }
        if (base != NULL && field->count != WIRE_NO_INDEX) {
            memcpy(base + type->fields[field->count].offset, &count, sizeof count);
        }
    }
    return 1;
}

/** Where one parameter's decoded value waits until every parameter of the part has been read. */
typedef struct staged_parameter {
    size_t start;
    size_t bytes;
    unsigned char *block;
    widest_field scalar;
    weivel_standard_value root;
    unsigned char *copy;
} staged_parameter;

static size_t answer_slot_size(uint32_t kind) {
    switch (kind) {
    case WEIVEL_STANDARD_DESCRIBED_U32:
        return sizeof(uint32_t);
    case WEIVEL_STANDARD_DESCRIBED_SIZE:
        return sizeof(size_t);
    case WEIVEL_STANDARD_DESCRIBED_U64:
    case WEIVEL_STANDARD_DESCRIBED_I64:
    case WEIVEL_STANDARD_DESCRIBED_F64:
        return sizeof(uint64_t);
    default:
        return sizeof(void *);
    }
}

static void *answer_target(void *const *arguments, size_t at) {
    void *target;
    memcpy(&target, arguments[at], sizeof target);
    return target;
}

/** Reads one answer or the refusal into its staging, or measures it. */
static int read_answer(wire_reader *reader, const wire_field *field, staged_parameter *staged, int writes,
                       const weivel_standard_field_path *path) {
    size_t count = 0;
    void *copy = NULL;
    switch (field->kind) {
    case WEIVEL_STANDARD_DESCRIBED_POINTER:
        if (!take(reader, reader->contract->types[field->type].size, &copy, path)) {
            return 0;
        }
        staged->copy = copy;
        return read_struct(reader, field->type, writes ? copy : NULL, 1, path);
    case WEIVEL_STANDARD_DESCRIBED_VALUE:
        return read_value(reader, writes ? &staged->root : NULL, 1, 0, path);
    default:
        return read_slot(reader, field, writes ? &staged->scalar : NULL, &count, 0, path);
    }
}

static int read_input(wire_reader *reader, const wire_operation *operation, size_t at, void *const *arguments,
                      int writes, const weivel_standard_field_path *path) {
    const wire_field *field = &operation->parameters[at];
    size_t count = 0;
    if (!read_slot(reader, field, writes ? arguments[at] : NULL, &count, 0, path)) {
        return 0;
    }
    if (writes && field->count != WIRE_NO_INDEX) {
        memcpy(arguments[field->count], &count, sizeof count);
    }
    return 1;
}

static int target_is_usable(wire_reader *reader, const wire_operation *operation, size_t at,
                            weivel_standard_wire_part part, void *const *arguments) {
    const wire_field *field = &operation->parameters[at];
    weivel_standard_field_path path = {NULL, field->name, 0};
    void *target;
    if (arguments[at] == NULL || (field->count != WIRE_NO_INDEX && arguments[field->count] == NULL)) {
        return weivel_standard_wire_fail(&reader->failure, &path, "an argument's pointer is NULL");
    }
    if (part == WEIVEL_STANDARD_WIRE_INPUTS) {
        return 1;
    }
    target = answer_target(arguments, at);
    if (target == NULL) {
        return part == WEIVEL_STANDARD_WIRE_REFUSAL ||
               weivel_standard_wire_fail(&reader->failure, &path, "an answer is NULL");
    }
    if (field->kind == WEIVEL_STANDARD_DESCRIBED_VALUE && weivel_standard_sized_size(target) < WIRE_TREE_FIRST_SHAPE) {
        return weivel_standard_wire_fail(&reader->failure, &path, "a tree's size is below its first shape");
    }
    if (field->kind == WEIVEL_STANDARD_DESCRIBED_POINTER && reader->contract->types[field->type].sized &&
        weivel_standard_sized_size(target) < reader->contract->types[field->type].first_shape) {
        return weivel_standard_wire_fail(&reader->failure, &path, "an answer's size is below its first shape");
    }
    return 1;
}

typedef struct part_call {
    const wire_operation *operation;
    weivel_standard_wire_part part;
    void *const *arguments;
    staged_parameter *staged;
} part_call;

static int walks(const part_call *call, size_t at) {
    return weivel_standard_wire_part_holds(call->operation, call->part, &call->operation->parameters[at]);
}

/** Fills only parameters the caller will receive: a refusal the consumer passed as NULL is read and dropped. */
static int writes_parameter(const part_call *call, size_t at) {
    return call->part == WEIVEL_STANDARD_WIRE_INPUTS || answer_target(call->arguments, at) != NULL;
}

static int read_parameter(wire_reader *reader, const part_call *call, size_t at, int writes) {
    weivel_standard_field_path path = {NULL, call->operation->parameters[at].name, 0};
    if (call->part == WEIVEL_STANDARD_WIRE_INPUTS) {
        return read_input(reader, call->operation, at, call->arguments, writes, &path);
    }
    return read_answer(reader, &call->operation->parameters[at], &call->staged[at], writes, &path);
}

static int measure_part(wire_reader *reader, const part_call *call) {
    size_t total = 0;
    size_t at;
    for (at = 0; at < call->operation->parameter_count; at++) {
        if (!walks(call, at)) {
            continue;
        }
        reader->base = NULL;
        reader->used = 0;
        reader->capacity = reader->limits.memory_bytes - total;
        call->staged[at].start = reader->position;
        if (!read_parameter(reader, call, at, 0)) {
            return 0;
        }
        call->staged[at].bytes = writes_parameter(call, at) ? reader->used : 0;
        total += reader->used;
    }
    if (reader->position != reader->length) {
        return weivel_standard_wire_fail(&reader->failure, NULL, "bytes follow the end of the part");
    }
    return 1;
}

static void release_blocks(const part_call *call) {
    size_t at;
    for (at = 0; at < call->operation->parameter_count; at++) {
        weivel_standard_memory_release(call->staged[at].block);
        call->staged[at].block = NULL;
    }
}

static int allocate_blocks(wire_reader *reader, const part_call *call) {
    size_t at;
    for (at = 0; at < call->operation->parameter_count; at++) {
        if (call->staged[at].bytes == 0) {
            continue;
        }
        call->staged[at].block = weivel_standard_memory_allocate(call->staged[at].bytes);
        if (call->staged[at].block == NULL) {
            release_blocks(call);
            return weivel_standard_wire_fail_memory(&reader->failure);
        }
    }
    return 1;
}

static int fill_part(wire_reader *reader, const part_call *call) {
    size_t at;
    reader->nodes = 0;
    for (at = 0; at < call->operation->parameter_count; at++) {
        if (!walks(call, at) || !writes_parameter(call, at)) {
            continue;
        }
        reader->position = call->staged[at].start;
        reader->base = call->staged[at].block;
        reader->used = 0;
        reader->capacity = call->staged[at].bytes;
        if (reader->base == NULL) {
            static unsigned char nothing[sizeof(widest_field)];
            reader->base = nothing;
        }
        if (!read_parameter(reader, call, at, 1)) {
            release_blocks(call);
            return 0;
        }
    }
    return 1;
}

static void commit_struct(const weivel_standard_wire_contract *contract, const wire_field *field, void *target,
                          staged_parameter *staged, void **storage) {
    const wire_type *type = &contract->types[field->type];
    const wire_field *storage_field = type->storage == WIRE_NO_INDEX ? NULL : &type->fields[type->storage];
    size_t covered = type->size;
    if (type->sized) {
        weivel_standard_sized_write(target, staged->copy, type->size);
        covered = weivel_standard_sized_size(target);
    } else {
        memcpy(target, staged->copy, type->size);
    }
    if (storage_field != NULL && storage_field->offset + sizeof(void *) <= covered) {
        memcpy((unsigned char *)target + storage_field->offset, &staged->block, sizeof(void *));
        return;
    }
    *storage = staged->block;
}

static void commit_answer(const weivel_standard_wire_contract *contract, const wire_field *field, void *target,
                          staged_parameter *staged, void **storage) {
    weivel_standard_value_tree *tree;
    switch (field->kind) {
    case WEIVEL_STANDARD_DESCRIBED_POINTER:
        commit_struct(contract, field, target, staged, storage);
        return;
    case WEIVEL_STANDARD_DESCRIBED_VALUE:
        tree = target;
        tree->root = staged->root;
        tree->storage = staged->block;
        return;
    default:
        memcpy(target, &staged->scalar, answer_slot_size(field->kind));
        *storage = staged->block;
        return;
    }
}

static void commit_part(const wire_reader *reader, const part_call *call, void **storages) {
    size_t at;
    for (at = 0; at < call->operation->parameter_count; at++) {
        if (!walks(call, at) || !writes_parameter(call, at)) {
            continue;
        }
        if (call->part == WEIVEL_STANDARD_WIRE_INPUTS) {
            storages[at] = call->staged[at].block;
        } else {
            commit_answer(reader->contract, &call->operation->parameters[at], answer_target(call->arguments, at),
                          &call->staged[at], &storages[at]);
        }
    }
}

/** After a refused decode of the inputs, so no variable is left pointing into a block that was freed. */
static void clear_inputs(const part_call *call) {
    size_t at;
    for (at = 0; at < call->operation->parameter_count; at++) {
        const wire_field *field = &call->operation->parameters[at];
        if (!walks(call, at) || call->arguments[at] == NULL) {
            continue;
        }
        memset(call->arguments[at], 0, answer_slot_size(field->kind));
        if (field->count != WIRE_NO_INDEX && call->arguments[field->count] != NULL) {
            memset(call->arguments[field->count], 0, sizeof(size_t));
        }
    }
}

static int decode_part(wire_reader *reader, const part_call *call, void **storages) {
    size_t at;
    for (at = 0; at < call->operation->parameter_count; at++) {
        if (walks(call, at) && !target_is_usable(reader, call->operation, at, call->part, call->arguments)) {
            return 0;
        }
    }
    if (!measure_part(reader, call) || !allocate_blocks(reader, call) || !fill_part(reader, call)) {
        if (call->part == WEIVEL_STANDARD_WIRE_INPUTS) {
            clear_inputs(call);
        }
        return 0;
    }
    commit_part(reader, call, storages);
    return 1;
}

weivel_status weivel_standard_wire_decode(const weivel_standard_wire_contract *contract, size_t operation,
                                          weivel_standard_wire_part part, const uint8_t *payload,
                                          size_t payload_length, void *const *arguments,
                                          const weivel_standard_wire_handles *handles,
                                          const weivel_standard_wire_limits *limits, void **storages,
                                          weivel_standard_refusal *refusal) {
    wire_reader reader;
    part_call call;
    size_t count = 0;
    weivel_status status = weivel_standard_wire_check_call(contract, operation, part, arguments, refusal);
    if (status != WEIVEL_STATUS_OK) {
        return status;
    }
    count = contract->operations[operation].parameter_count;
    if ((count > 0 && storages == NULL) || (payload == NULL && payload_length > 0)) {
        return weivel_standard_refuse_call(refusal, "the storages or the payload are NULL",
                                           "pass one storage per parameter after the context, and the payload");
    }
    memset(storages, 0, count * sizeof *storages);
    memset(&reader, 0, sizeof reader);
    reader.contract = contract;
    reader.bytes = payload;
    reader.length = payload_length;
    reader.handles = handles;
    reader.limits = weivel_standard_wire_limits_read(limits);
    call.operation = &contract->operations[operation];
    call.part = part;
    call.arguments = arguments;
    call.staged = weivel_standard_memory_allocate_zeroed(count == 0 ? 1 : count, sizeof *call.staged);
    if (call.staged == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    status = decode_part(&reader, &call, storages) ? WEIVEL_STATUS_OK : weivel_standard_wire_report(&reader.failure,
                                                                                                    refusal);
    weivel_standard_memory_release(call.staged);
    return status;
}

void weivel_standard_wire_storage_release(void *storage) {
    weivel_standard_memory_release(storage);
}
