#include "wire_bytes.h"
#include "wire_contract.h"
#include "wire_walk.h"

#include "allocation.h"
#include "report.h"
#include "sized.h"

#include "weivel/value.h"

#include <math.h>
#include <string.h>

typedef struct wire_writer {
    const weivel_standard_wire_contract *contract;
    weivel_standard_wire_buffer *buffer;
    const weivel_standard_wire_handles *handles;
    weivel_standard_wire_limits limits;
    size_t nodes;
    wire_failure failure;
} wire_writer;

static int write_bytes(wire_writer *writer, const void *bytes, size_t length, const weivel_standard_field_path *path) {
    int out_of_memory = 0;
    if (!weivel_standard_wire_buffer_reserve(writer->buffer, length, writer->limits.frame_bytes, &out_of_memory)) {
        return out_of_memory ? weivel_standard_wire_fail_memory(&writer->failure)
                             : weivel_standard_wire_fail(&writer->failure, path, "the frame would pass its limit");
    }
    if (length > 0) {
        memcpy(writer->buffer->bytes + writer->buffer->length, bytes, length);
        writer->buffer->length += length;
    }
    return 1;
}

static int write_u8(wire_writer *writer, uint8_t value, const weivel_standard_field_path *path) {
    return write_bytes(writer, &value, 1, path);
}

static int write_u32(wire_writer *writer, uint32_t value, const weivel_standard_field_path *path) {
    uint8_t encoded[4];
    wire_put_u32(encoded, value);
    return write_bytes(writer, encoded, sizeof encoded, path);
}

static int write_u64(wire_writer *writer, uint64_t value, const weivel_standard_field_path *path) {
    uint8_t encoded[8];
    wire_put_u64(encoded, value);
    return write_bytes(writer, encoded, sizeof encoded, path);
}

static int write_count(wire_writer *writer, size_t count, const weivel_standard_field_path *path) {
    if (count > UINT32_MAX) {
        return weivel_standard_wire_fail(&writer->failure, path, "the count is past what the wire holds");
    }
    return write_u32(writer, (uint32_t)count, path);
}

static int count_nodes(wire_writer *writer, size_t nodes, const weivel_standard_field_path *path) {
    if (nodes > writer->limits.nodes - writer->nodes) {
        return weivel_standard_wire_fail(&writer->failure, path, "the part holds more nodes than the limit");
    }
    writer->nodes += nodes;
    return 1;
}

static int write_text(wire_writer *writer, const char *text, const weivel_standard_field_path *path) {
    size_t length;
    if (text == NULL) {
        return write_u8(writer, 0, path);
    }
    length = strlen(text);
    if (!weivel_standard_wire_text_is_clean(text, length)) {
        return weivel_standard_wire_fail(&writer->failure, path, "a text holds ill-formed UTF-8");
    }
    return count_nodes(writer, 1, path) && write_u8(writer, 1, path) && write_count(writer, length, path) &&
           write_bytes(writer, text, length, path);
}

static int write_value(wire_writer *writer, const weivel_standard_value *value, uint32_t depth, size_t value_depth,
                       const weivel_standard_field_path *path);

static int write_value_items(wire_writer *writer, const weivel_standard_value *value, uint32_t depth,
                             size_t value_depth, const weivel_standard_field_path *path) {
    size_t at;
    if (value->count > 0 && value->items == NULL) {
        return weivel_standard_wire_fail(&writer->failure, path, "a list is NULL beside a count above zero");
    }
    if (!write_count(writer, value->count, path)) {
        return 0;
    }
    for (at = 0; at < value->count; at++) {
        weivel_standard_field_path item = {path, NULL, at};
        if (!write_value(writer, &value->items[at], depth + 1, value_depth + 1, &item)) {
            return 0;
        }
    }
    return 1;
}

static int write_value_entries(wire_writer *writer, const weivel_standard_value *value, uint32_t depth,
                               size_t value_depth, const weivel_standard_field_path *path) {
    int out_of_memory = 0;
    size_t at;
    if (value->count > 0 && value->entries == NULL) {
        return weivel_standard_wire_fail(&writer->failure, path, "a record is NULL beside a count above zero");
    }
    if (!write_count(writer, value->count, path)) {
        return 0;
    }
    for (at = 0; at < value->count; at++) {
        const weivel_standard_entry *entry = &value->entries[at];
        weivel_standard_field_path item = {path, NULL, at};
        if (entry->key == NULL || !weivel_standard_wire_text_is_clean(entry->key, entry->key_length)) {
            return weivel_standard_wire_fail(&writer->failure, &item,
                                             "a record's key is NULL, or holds NUL or ill-formed UTF-8");
        }
        if (!write_count(writer, entry->key_length, &item) ||
            !write_bytes(writer, entry->key, entry->key_length, &item) ||
            !write_value(writer, &entry->value, depth + 1, value_depth + 1, &item)) {
            return 0;
        }
    }
    if (weivel_standard_wire_keys_repeat(value->entries, value->count, &out_of_memory)) {
        return weivel_standard_wire_fail(&writer->failure, path, "a record holds a key twice");
    }
    if (out_of_memory) {
        return weivel_standard_wire_fail_memory(&writer->failure);
    }
    return 1;
}

static int write_value_body(wire_writer *writer, const weivel_standard_value *value, uint32_t depth,
                            size_t value_depth, const weivel_standard_field_path *path) {
    switch (value->kind) {
    case WEIVEL_STANDARD_VALUE_NONE:
        return value_depth == 0 || weivel_standard_wire_fail(&writer->failure, path, "a node below the root is NONE");
    case WEIVEL_STANDARD_VALUE_NULL:
        return 1;
    case WEIVEL_STANDARD_VALUE_BOOLEAN:
        return value->boolean <= 1 ? write_u8(writer, (uint8_t)value->boolean, path)
                                   : weivel_standard_wire_fail(&writer->failure, path, "a boolean is not 0 or 1");
    case WEIVEL_STANDARD_VALUE_NUMBER:
        return isfinite(value->number) ? write_u64(writer, wire_double_bits(value->number), path)
                                       : weivel_standard_wire_fail(&writer->failure, path, "a number is not finite");
    case WEIVEL_STANDARD_VALUE_TEXT:
        if (value->text == NULL || !weivel_standard_wire_text_is_clean(value->text, value->length)) {
            return weivel_standard_wire_fail(&writer->failure, path,
                                             "a text node is NULL, or holds NUL or ill-formed UTF-8");
        }
        return write_count(writer, value->length, path) && write_bytes(writer, value->text, value->length, path);
    case WEIVEL_STANDARD_VALUE_LIST:
        return write_value_items(writer, value, depth, value_depth, path);
    case WEIVEL_STANDARD_VALUE_RECORD:
        return write_value_entries(writer, value, depth, value_depth, path);
    default:
        return weivel_standard_wire_fail(&writer->failure, path, "a node's kind is not one value.h publishes");
    }
}

static int write_value(wire_writer *writer, const weivel_standard_value *value, uint32_t depth, size_t value_depth,
                       const weivel_standard_field_path *path) {
    if (depth > writer->limits.depth || value_depth > WEIVEL_STANDARD_VALUE_DEPTH_LIMIT) {
        return weivel_standard_wire_fail(&writer->failure, path, "the part nests deeper than the limit");
    }
    return count_nodes(writer, 1, path) && write_u8(writer, (uint8_t)value->kind, path) &&
           write_value_body(writer, value, depth, value_depth, path);
}

static int write_handle(wire_writer *writer, const wire_field *field, void *handle,
                        const weivel_standard_field_path *path) {
    const weivel_standard_wire_handles *handles = writer->handles;
    uint64_t id = 0;
    weivel_status status;
    if (handle == NULL) {
        return write_u64(writer, 0, path);
    }
    if (handles == NULL || handles->size < WIRE_HANDLES_FIRST_SHAPE || handles->identify == NULL) {
        return weivel_standard_wire_fail(&writer->failure, path, "a handle crosses and no handles were given");
    }
    status = handles->identify(handles->context, field->handle_type, handle, &id);
    if (status == WEIVEL_STATUS_OUT_OF_MEMORY) {
        return weivel_standard_wire_fail_memory(&writer->failure);
    }
    if (status != WEIVEL_STATUS_OK || id == 0) {
        return weivel_standard_wire_fail(&writer->failure, path, "the handles named no id for a handle");
    }
    return count_nodes(writer, 1, path) && write_u64(writer, id, path);
}

static int write_struct(wire_writer *writer, size_t type_at, const unsigned char *base, uint32_t depth,
                        const weivel_standard_field_path *path);

static int write_scalar(wire_writer *writer, uint32_t kind, const void *slot, const weivel_standard_field_path *path) {
    uint32_t u32;
    uint64_t u64;
    size_t size;
    double f64;
    switch (kind) {
    case WEIVEL_STANDARD_DESCRIBED_U32:
        memcpy(&u32, slot, sizeof u32);
        return write_u32(writer, u32, path);
    case WEIVEL_STANDARD_DESCRIBED_U64:
    case WEIVEL_STANDARD_DESCRIBED_I64:
        memcpy(&u64, slot, sizeof u64);
        return write_u64(writer, u64, path);
    case WEIVEL_STANDARD_DESCRIBED_F64:
        memcpy(&f64, slot, sizeof f64);
        return write_u64(writer, wire_double_bits(f64), path);
    case WEIVEL_STANDARD_DESCRIBED_SIZE:
        memcpy(&size, slot, sizeof size);
        return write_u64(writer, (uint64_t)size, path);
    default:
        return weivel_standard_wire_fail(&writer->failure, path, "a kind the wire does not carry");
    }
}

static int write_element(wire_writer *writer, const wire_field *field, const unsigned char *element, uint32_t depth,
                         const weivel_standard_field_path *path) {
    if (field->element == WEIVEL_STANDARD_DESCRIBED_STRUCT) {
        return write_struct(writer, field->type, element, depth + 1, path);
    }
    if (field->element == WEIVEL_STANDARD_DESCRIBED_VALUE) {
        return write_value(writer, (const weivel_standard_value *)element, depth + 1, 0, path);
    }
    return count_nodes(writer, 1, path) && write_scalar(writer, field->element, element, path);
}

static int write_array(wire_writer *writer, const wire_field *field, const void *slot, size_t count, uint32_t depth,
                       const weivel_standard_field_path *path) {
    const unsigned char *items;
    size_t stride = weivel_standard_wire_element_size(writer->contract, field->element, field->type);
    size_t at;
    memcpy(&items, slot, sizeof items);
    if (count > 0 && items == NULL) {
        return weivel_standard_wire_fail(&writer->failure, path, "an array is NULL beside a count above zero");
    }
    if (!write_count(writer, count, path)) {
        return 0;
    }
    for (at = 0; at < count; at++) {
        weivel_standard_field_path item = {path, NULL, at};
        if (!write_element(writer, field, items + at * stride, depth, &item)) {
            return 0;
        }
    }
    return 1;
}

static int write_texts(wire_writer *writer, const void *slot, size_t count, const weivel_standard_field_path *path) {
    const char *const *texts;
    size_t at;
    memcpy(&texts, slot, sizeof texts);
    if (count > 0 && texts == NULL) {
        return weivel_standard_wire_fail(&writer->failure, path, "texts are NULL beside a count above zero");
    }
    if (!write_count(writer, count, path)) {
        return 0;
    }
    for (at = 0; at < count; at++) {
        weivel_standard_field_path item = {path, NULL, at};
        if (!write_text(writer, texts[at], &item)) {
            return 0;
        }
    }
    return 1;
}

static int write_raw_bytes(wire_writer *writer, const void *slot, size_t count,
                           const weivel_standard_field_path *path) {
    const uint8_t *bytes;
    memcpy(&bytes, slot, sizeof bytes);
    if (count > 0 && bytes == NULL) {
        return weivel_standard_wire_fail(&writer->failure, path, "bytes are NULL beside a count above zero");
    }
    return count_nodes(writer, 1, path) && write_count(writer, count, path) &&
           write_bytes(writer, bytes, count, path);
}

/** A struct reached through a pointer, read within the `size` it declares when it begins with one. */
static int write_pointed_struct(wire_writer *writer, size_t type_at, const unsigned char *pointed, uint32_t depth,
                                const weivel_standard_field_path *path) {
    const wire_type *type = &writer->contract->types[type_at];
    unsigned char *own;
    uint32_t declared;
    int written;
    if (!type->sized || (declared = weivel_standard_sized_size(pointed)) >= type->size) {
        return write_struct(writer, type_at, pointed, depth, path);
    }
    if (declared < type->first_shape) {
        return weivel_standard_wire_fail(&writer->failure, path, "a struct's size is below its first shape");
    }
    own = weivel_standard_memory_allocate(type->size);
    if (own == NULL) {
        return weivel_standard_wire_fail_memory(&writer->failure);
    }
    weivel_standard_sized_read(own, type->size, pointed);
    written = write_struct(writer, type_at, own, depth, path);
    weivel_standard_memory_release(own);
    return written;
}

static int write_pointer(wire_writer *writer, const wire_field *field, const void *slot, uint32_t depth,
                         const weivel_standard_field_path *path) {
    const unsigned char *pointed;
    memcpy(&pointed, slot, sizeof pointed);
    if (pointed == NULL) {
        return write_u8(writer, 0, path);
    }
    if (!write_u8(writer, 1, path)) {
        return 0;
    }
    if (field->element == WEIVEL_STANDARD_DESCRIBED_VALUE) {
        return write_value(writer, (const weivel_standard_value *)pointed, depth + 1, 0, path);
    }
    return write_pointed_struct(writer, field->type, pointed, depth + 1, path);
}

/** Writes what `slot` holds as C holds a member or an input of the field's kind; `count` is its SIZE's value. */
static int write_slot(wire_writer *writer, const wire_field *field, const void *slot, size_t count, uint32_t depth,
                      const weivel_standard_field_path *path) {
    const char *text;
    void *handle;
    switch (field->kind) {
    case WEIVEL_STANDARD_DESCRIBED_TEXT:
        memcpy(&text, slot, sizeof text);
        return write_text(writer, text, path);
    case WEIVEL_STANDARD_DESCRIBED_TEXTS:
        return write_texts(writer, slot, count, path);
    case WEIVEL_STANDARD_DESCRIBED_BYTES:
        return write_raw_bytes(writer, slot, count, path);
    case WEIVEL_STANDARD_DESCRIBED_STRUCT:
        return write_struct(writer, field->type, slot, depth, path);
    case WEIVEL_STANDARD_DESCRIBED_POINTER:
        return write_pointer(writer, field, slot, depth, path);
    case WEIVEL_STANDARD_DESCRIBED_ARRAY:
        return write_array(writer, field, slot, count, depth, path);
    case WEIVEL_STANDARD_DESCRIBED_VALUE:
        return write_value(writer, slot, depth + 1, 0, path);
    case WEIVEL_STANDARD_DESCRIBED_HANDLE:
        memcpy(&handle, slot, sizeof handle);
        return write_handle(writer, field, handle, path);
    default:
        return count_nodes(writer, 1, path) && write_scalar(writer, field->kind, slot, path);
    }
}

static int write_struct(wire_writer *writer, size_t type_at, const unsigned char *base, uint32_t depth,
                        const weivel_standard_field_path *path) {
    const wire_type *type = &writer->contract->types[type_at];
    size_t member;
    if (depth > writer->limits.depth) {
        return weivel_standard_wire_fail(&writer->failure, path, "the part nests deeper than the limit");
    }
    if (!count_nodes(writer, 1, path)) {
        return 0;
    }
    for (member = 0; member < type->field_count; member++) {
        const wire_field *field = &type->fields[member];
        weivel_standard_field_path step = {path, field->name, 0};
        size_t count = 0;
        if (field->treatment != WIRE_CROSSES) {
            continue;
        }
        if (field->count != WIRE_NO_INDEX) {
            memcpy(&count, base + type->fields[field->count].offset, sizeof count);
        }
        if (!write_slot(writer, field, base + field->offset, count, depth, &step)) {
            return 0;
        }
    }
    return 1;
}

static int write_answer(wire_writer *writer, const wire_field *field, const void *answer,
                        const weivel_standard_field_path *path) {
    const weivel_standard_value_tree *tree;
    if (answer == NULL) {
        return weivel_standard_wire_fail(&writer->failure, path, "an answer is NULL");
    }
    switch (field->kind) {
    case WEIVEL_STANDARD_DESCRIBED_POINTER:
        return write_pointed_struct(writer, field->type, answer, 1, path);
    case WEIVEL_STANDARD_DESCRIBED_VALUE:
        tree = answer;
        if (tree->size < WIRE_TREE_FIRST_SHAPE) {
            return weivel_standard_wire_fail(&writer->failure, path, "a tree's size is below its first shape");
        }
        return write_value(writer, &tree->root, 1, 0, path);
    default:
        return write_slot(writer, field, answer, 0, 0, path);
    }
}

static int write_parameter(wire_writer *writer, const wire_operation *operation, size_t at,
                           weivel_standard_wire_part part, void *const *arguments) {
    const wire_field *field = &operation->parameters[at];
    weivel_standard_field_path path = {NULL, field->name, 0};
    const void *answer;
    size_t count = 0;
    if (arguments[at] == NULL) {
        return weivel_standard_wire_fail(&writer->failure, &path, "an argument's pointer is NULL");
    }
    if (part == WEIVEL_STANDARD_WIRE_INPUTS) {
        if (field->count != WIRE_NO_INDEX) {
            if (arguments[field->count] == NULL) {
                return weivel_standard_wire_fail(&writer->failure, &path, "the pointer to its count is NULL");
            }
            memcpy(&count, arguments[field->count], sizeof count);
        }
        return write_slot(writer, field, arguments[at], count, 0, &path);
    }
    memcpy(&answer, arguments[at], sizeof answer);
    return write_answer(writer, field, answer, &path);
}

weivel_status weivel_standard_wire_encode(const weivel_standard_wire_contract *contract, size_t operation,
                                          weivel_standard_wire_part part, void *const *arguments,
                                          const weivel_standard_wire_handles *handles,
                                          const weivel_standard_wire_limits *limits,
                                          weivel_standard_wire_buffer *buffer, weivel_standard_refusal *refusal) {
    wire_writer writer;
    const wire_operation *called;
    size_t length_before;
    size_t at;
    weivel_status status = weivel_standard_wire_check_call(contract, operation, part, arguments, refusal);
    if (status != WEIVEL_STATUS_OK) {
        return status;
    }
    if (buffer == NULL || buffer->size < WIRE_BUFFER_FIRST_SHAPE || buffer->length > buffer->capacity) {
        return weivel_standard_refuse_call(refusal, "the buffer is NULL or below its first shape",
                                           "pass an empty buffer with its size set");
    }
    memset(&writer, 0, sizeof writer);
    writer.contract = contract;
    writer.buffer = buffer;
    writer.handles = handles;
    writer.limits = weivel_standard_wire_limits_read(limits);
    called = &contract->operations[operation];
    length_before = buffer->length;
    for (at = 0; at < called->parameter_count; at++) {
        if (weivel_standard_wire_part_holds(called, part, &called->parameters[at]) &&
            !write_parameter(&writer, called, at, part, arguments)) {
            buffer->length = length_before;
            return weivel_standard_wire_report(&writer.failure, refusal);
        }
    }
    return WEIVEL_STATUS_OK;
}
