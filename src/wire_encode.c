#include "wire_bytes.h"
#include "wire_canonical.h"
#include "wire_contract.h"
#include "wire_staged_codec.h"
#include "wire_walk.h"

#include "allocation.h"
#include "report.h"
#include "sized.h"

#include "weivel/value.h"
#include "weivel/wire_staged.h"

#include <math.h>
#include <string.h>

typedef struct wire_writer {
    const weivel_standard_wire_contract *contract;
    weivel_standard_wire_buffer *buffer;
    const weivel_standard_wire_handles *handles;
    weivel_standard_wire_limits limits;
    size_t nodes;
    /** How many definitions and descriptions, not NULL, the parameter being written holds so far. */
    size_t holdings;
    /** How many descriptions, not NULL, the part holds so far. */
    size_t descriptions;
    /** 1 while the part is walked to be measured, naming nothing and keeping nothing. */
    int measuring;
    wire_failure failure;
    /** The staged form's references, when it writes the staged form rather than the wire's; NULL for the wire. */
    const wire_staged *staged;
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
        return writer->staged != NULL ? write_u32(writer, WEIVEL_STANDARD_WIRE_STAGED_NULL, path)
                                      : write_u8(writer, 0, path);
    }
    length = strlen(text);
    if (!weivel_standard_wire_text_is_clean(text, length)) {
        return weivel_standard_wire_fail(&writer->failure, path, "a text holds ill-formed UTF-8");
    }
    return count_nodes(writer, 1, path) && (writer->staged != NULL || write_u8(writer, 1, path)) &&
           write_count(writer, length, path) && write_bytes(writer, text, length, path);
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
    if (writer->measuring) {
        return count_nodes(writer, 1, path) && write_u64(writer, 1, path);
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

static int puts_canonical(void *context, const void *bytes, size_t length) {
    wire_writer *writer = context;
    return write_bytes(writer, bytes, length, NULL);
}

/** A description the reader would take: checked, and within the description limits. */
static int description_crosses(wire_writer *writer, const weivel_standard_description *description,
                               const weivel_standard_field_path *path) {
    size_t nodes;
    if (weivel_standard_description_check(description, NULL) != WEIVEL_STATUS_OK) {
        return weivel_standard_wire_fail(&writer->failure, path, "a description crossing fails its check");
    }
    nodes = weivel_standard_wire_canonical_nodes(description);
    if (nodes > WEIVEL_STANDARD_WIRE_DESCRIPTION_NODE_LIMIT ||
        weivel_standard_wire_canonical_most_types(description) > WEIVEL_STANDARD_WIRE_DESCRIPTION_TYPE_LIMIT) {
        return weivel_standard_wire_fail(&writer->failure, path, "a description crossing is past the description limits");
    }
    return count_nodes(writer, nodes, path);
}

/** A staged DESCRIPTION: the reference the staged form's references name it by. */
static int write_staged_description(wire_writer *writer, const weivel_standard_description *description,
                                    const weivel_standard_field_path *path) {
    uint64_t reference = 1;
    weivel_status status;
    writer->holdings++;
    if (writer->measuring) {
        return write_u64(writer, reference, path);
    }
    status = writer->staged->identify_description(writer->staged->context, description, &reference);
    if (status == WEIVEL_STATUS_OUT_OF_MEMORY) {
        return weivel_standard_wire_fail_memory(&writer->failure);
    }
    if (status != WEIVEL_STATUS_OK || reference == 0) {
        return weivel_standard_wire_fail(&writer->failure, path, "no reference was named for a description");
    }
    return write_u64(writer, reference, path);
}

static int write_description(wire_writer *writer, const weivel_standard_description *description,
                             const weivel_standard_field_path *path) {
    wire_canonical_sink sink;
    wire_canonical_fault fault;
    if (description == NULL) {
        return writer->staged != NULL ? write_u64(writer, 0, path) : write_u8(writer, 0, path);
    }
    if (++writer->descriptions > WEIVEL_STANDARD_WIRE_DESCRIPTIONS_PER_PART) {
        return weivel_standard_wire_fail(&writer->failure, path, "the part holds more descriptions than the limit");
    }
    if (!description_crosses(writer, description, path)) {
        return 0;
    }
    if (writer->staged != NULL) {
        return write_staged_description(writer, description, path);
    }
    if (!write_u8(writer, 1, path)) {
        return 0;
    }
    sink.context = writer;
    sink.put = puts_canonical;
    fault = weivel_standard_wire_canonical_emit(description, 1, &sink);
    if (fault == WIRE_CANONICAL_SINK) {
        return 0;
    }
    if (fault != WIRE_CANONICAL_DONE) {
        return weivel_standard_wire_fail(&writer->failure, path, "a description's name cannot cross");
    }
    writer->holdings++;
    return 1;
}

/** The sender's own definition: its id and the operations it offers, every release among them. */
/** A definition's offered mask: one bit per operation its description lists, every release among them. */
typedef struct offered_mask {
    uint8_t bytes[WEIVEL_STANDARD_WIRE_DESCRIPTION_NODE_LIMIT / 8];
    size_t length;
    size_t operations;
} offered_mask;

/** Reads what a definition offers and refuses one lacking a release, before anything names it. */
static int offers_what_it_must(wire_writer *writer, const weivel_standard_description *description,
                               const void *definition, offered_mask *mask, const weivel_standard_field_path *path) {
    weivel_standard_description own;
    size_t at;
    weivel_standard_sized_read(&own, sizeof own, description);
    mask->operations = own.operation_count;
    mask->length = own.operation_count / 8 + (own.operation_count % 8 != 0);
    if (mask->length > sizeof mask->bytes) {
        return weivel_standard_wire_fail(&writer->failure, path, "a definition lists more operations than the wire "
                                                                 "carries");
    }
    if (weivel_standard_wire_offered(description, definition, mask->bytes, mask->length) != WEIVEL_STATUS_OK) {
        return weivel_standard_wire_fail(&writer->failure, path, "a definition's size is below its first shape");
    }
    for (at = 0; at < own.operation_count; at++) {
        if (own.operations[at].returns == WEIVEL_STANDARD_DESCRIBED_NOTHING &&
            !((mask->bytes[at / 8] >> (at % 8)) & 1u)) {
            return weivel_standard_wire_fail(&writer->failure, path,
                                             "a definition lacks a release its description lists");
        }
    }
    return 1;
}

/** Whose a definition is and its id: while measuring, the sender's under a stand-in id, naming nothing. */
static int names_definition(wire_writer *writer, const weivel_standard_description *description,
                            const void *definition, uint32_t *whose, uint64_t *id,
                            const weivel_standard_field_path *path) {
    weivel_status (*name)(void *, const weivel_standard_description *, const void *, uint32_t *, uint64_t *);
    const void *function;
    weivel_status status;
    if (writer->measuring) {
        *whose = WEIVEL_STANDARD_WIRE_SENDERS;
        *id = 1;
        return 1;
    }
    function = weivel_standard_wire_handles_function(writer->handles,
                                                     offsetof(weivel_standard_wire_handles, name_definition));
    if (function == NULL) {
        return weivel_standard_wire_fail(&writer->failure, path, "a definition crosses and no handles name it");
    }
    memcpy(&name, &function, sizeof name);
    status = name(writer->handles->context, description, definition, whose, id);
    if (status == WEIVEL_STATUS_OUT_OF_MEMORY) {
        return weivel_standard_wire_fail_memory(&writer->failure);
    }
    if (status != WEIVEL_STATUS_OK || *id == 0 ||
        (*whose != WEIVEL_STANDARD_WIRE_SENDERS && *whose != WEIVEL_STANDARD_WIRE_RECEIVERS)) {
        return weivel_standard_wire_fail(&writer->failure, path, "the handles named no id for a definition");
    }
    return 1;
}

static int write_definition(wire_writer *writer, const weivel_standard_description *description,
                            const void *definition, const weivel_standard_field_path *path) {
    offered_mask mask;
    uint32_t whose = 0;
    uint64_t id = 0;
    if (definition == NULL) {
        return writer->staged != NULL ? write_u64(writer, 0, path) : write_u8(writer, WEIVEL_STANDARD_WIRE_NOBODYS, path);
    }
    if (!offers_what_it_must(writer, description, definition, &mask, path) || !count_nodes(writer, 1, path) ||
        !names_definition(writer, description, definition, &whose, &id, path)) {
        return 0;
    }
    writer->holdings++;
    if (writer->staged != NULL) {
        return write_u64(writer, id, path) && write_count(writer, mask.operations, path) &&
               write_bytes(writer, mask.bytes, mask.length, path);
    }
    if (whose == WEIVEL_STANDARD_WIRE_RECEIVERS) {
        return write_u8(writer, WEIVEL_STANDARD_WIRE_RECEIVERS, path) && write_u64(writer, id, path);
    }
    return write_u8(writer, WEIVEL_STANDARD_WIRE_SENDERS, path) && write_u64(writer, id, path) &&
           write_count(writer, mask.operations, path) && write_bytes(writer, mask.bytes, mask.length, path);
}

/** A described definition, described by the DESCRIPTION member beside it, which must be there when it is. */
static int write_described_definition(wire_writer *writer, const wire_type *type, const wire_field *field,
                                      const unsigned char *base, const weivel_standard_field_path *path) {
    const weivel_standard_description *description;
    const void *definition;
    memcpy(&definition, base + field->offset, sizeof definition);
    memcpy(&description, base + type->fields[field->description_member].offset, sizeof description);
    if (definition == NULL) {
        return writer->staged != NULL ? write_u64(writer, 0, path) : write_u8(writer, WEIVEL_STANDARD_WIRE_NOBODYS, path);
    }
    if (description == NULL) {
        return weivel_standard_wire_fail(&writer->failure, path, "a described definition has no description beside it");
    }
    if (weivel_standard_description_check(description, NULL) != WEIVEL_STATUS_OK) {
        return weivel_standard_wire_fail(&writer->failure, path, "a description crossing fails its check");
    }
    return write_definition(writer, description, definition, path);
}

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
    if (texts == NULL) {
        return writer->staged != NULL ? write_u32(writer, WEIVEL_STANDARD_WIRE_STAGED_NULL, path)
                                      : write_u8(writer, 0, path);
    }
    if ((writer->staged == NULL && !write_u8(writer, 1, path)) || !write_count(writer, count, path)) {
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
    if (bytes == NULL) {
        return count_nodes(writer, 1, path) && (writer->staged != NULL
                                                    ? write_u32(writer, WEIVEL_STANDARD_WIRE_STAGED_NULL, path)
                                                    : write_u8(writer, 0, path));
    }
    return count_nodes(writer, 1, path) && (writer->staged != NULL || write_u8(writer, 1, path)) &&
           write_count(writer, count, path) && write_bytes(writer, bytes, count, path);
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
    case WEIVEL_STANDARD_DESCRIBED_DEFINITION:
        memcpy(&handle, slot, sizeof handle);
        return write_definition(writer, field->nested, handle, path);
    case WEIVEL_STANDARD_DESCRIBED_DESCRIPTION:
        memcpy(&handle, slot, sizeof handle);
        return write_description(writer, handle, path);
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
        if (field->kind == WEIVEL_STANDARD_DESCRIBED_DESCRIBED_DEFINITION) {
            if (!write_described_definition(writer, type, field, base, &step)) {
                return 0;
            }
        } else if (!write_slot(writer, field, base + field->offset, count, depth, &step)) {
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

/**
 * An answer that may hold a definition: the id it is kept under, 0 when it holds none, then the answer, the id
 * written in its place once the answer is known.
 */
static int write_held_answer(wire_writer *writer, size_t at, const wire_field *field, const void *answer,
                             const weivel_standard_field_path *path) {
    weivel_status (*hold)(void *, size_t, const void *, uint64_t *);
    const void *function;
    size_t place = writer->buffer->length;
    uint64_t id = 0;
    weivel_status status;
    writer->holdings = 0;
    if (!write_u64(writer, 0, path) || !write_answer(writer, field, answer, path)) {
        return 0;
    }
    if (writer->holdings == 0 || writer->measuring) {
        return 1;
    }
    function = weivel_standard_wire_handles_function(writer->handles, offsetof(weivel_standard_wire_handles, hold_answer));
    if (function == NULL) {
        return weivel_standard_wire_fail(&writer->failure, path, "an answer holding a definition crosses and no "
                                                                 "handles keep it");
    }
    memcpy(&hold, &function, sizeof hold);
    status = hold(writer->handles->context, at, answer, &id);
    if (status == WEIVEL_STATUS_OUT_OF_MEMORY) {
        return weivel_standard_wire_fail_memory(&writer->failure);
    }
    if (status != WEIVEL_STATUS_OK || id == 0) {
        return weivel_standard_wire_fail(&writer->failure, path, "the handles kept no id for an answer");
    }
    wire_put_u64(writer->buffer->bytes + place, id);
    return 1;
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
    if (field->holds_definitions && writer->staged == NULL) {
        return write_held_answer(writer, at, field, answer, &path);
    }
    return write_answer(writer, field, answer, &path);
}

/**
 * Writes every parameter of the part into the buffer. Measuring, it names and keeps nothing, so the walk that follows
 * finds the buffer already grown to what it needs and fails only where the handles refuse.
 */
static int write_part(const weivel_standard_wire_contract *contract, const wire_operation *called,
                      weivel_standard_wire_part part, void *const *arguments,
                      const weivel_standard_wire_handles *handles, const wire_staged *staged,
                      const weivel_standard_wire_limits *limits, weivel_standard_wire_buffer *buffer, int measuring,
                      wire_writer *writer) {
    size_t at;
    memset(writer, 0, sizeof *writer);
    writer->staged = staged;
    writer->contract = contract;
    writer->buffer = buffer;
    writer->handles = handles;
    writer->limits = weivel_standard_wire_limits_read(limits);
    writer->measuring = measuring;
    for (at = 0; at < called->parameter_count; at++) {
        if (weivel_standard_wire_part_holds(called, part, &called->parameters[at]) &&
            !write_parameter(writer, called, at, part, arguments)) {
            return 0;
        }
    }
    return 1;
}

/** A buffer the engine found no memory for earlier says it has room and holds none (wire_engine_write.c). */
static int ran_out_of_memory(const weivel_standard_wire_buffer *buffer) {
    return buffer->bytes == NULL && buffer->capacity > 0;
}

static weivel_status encode(const weivel_standard_wire_contract *contract, size_t operation,
                            weivel_standard_wire_part part, void *const *arguments,
                            const weivel_standard_wire_handles *handles, const wire_staged *staged,
                            const weivel_standard_wire_limits *limits, weivel_standard_wire_buffer *buffer,
                            weivel_standard_refusal *refusal) {
    wire_writer writer;
    const wire_operation *called;
    size_t length_before;
    weivel_status status = weivel_standard_wire_check_call(contract, operation, part, arguments, refusal);
    if (status != WEIVEL_STATUS_OK) {
        return status;
    }
    if (buffer == NULL || buffer->size < WIRE_BUFFER_FIRST_SHAPE || buffer->length > buffer->capacity) {
        return weivel_standard_refuse_call(refusal, "the buffer is NULL or below its first shape",
                                           "pass an empty buffer with its size set");
    }
    if (ran_out_of_memory(buffer)) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    called = &contract->operations[operation];
    length_before = buffer->length;
    if (contract->reaches_definitions &&
        !write_part(contract, called, part, arguments, handles, staged, limits, buffer, 1, &writer)) {
        buffer->length = length_before;
        return weivel_standard_wire_report(&writer.failure, refusal);
    }
    buffer->length = length_before;
    if (!write_part(contract, called, part, arguments, handles, staged, limits, buffer, 0, &writer)) {
        buffer->length = length_before;
        return weivel_standard_wire_report(&writer.failure, refusal);
    }
    return WEIVEL_STATUS_OK;
}

weivel_status weivel_standard_wire_encode(const weivel_standard_wire_contract *contract, size_t operation,
                                          weivel_standard_wire_part part, void *const *arguments,
                                          const weivel_standard_wire_handles *handles,
                                          const weivel_standard_wire_limits *limits,
                                          weivel_standard_wire_buffer *buffer, weivel_standard_refusal *refusal) {
    return encode(contract, operation, part, arguments, handles, NULL, limits, buffer, refusal);
}

weivel_status wire_staged_encode(const weivel_standard_wire_contract *contract, size_t operation,
                                 weivel_standard_wire_part part, void *const *arguments,
                                 const weivel_standard_wire_handles *handles, const wire_staged *staged,
                                 const weivel_standard_wire_limits *limits, weivel_standard_wire_buffer *buffer,
                                 weivel_standard_refusal *refusal) {
    if (staged == NULL || staged->identify_description == NULL) {
        return weivel_standard_refuse_call(refusal, "no staged references were given", "pass the staged references");
    }
    return encode(contract, operation, part, arguments, handles, staged, limits, buffer, refusal);
}
