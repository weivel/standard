#include "wire_bytes.h"
#include "wire_contract.h"
#include "wire_described.h"
#include "wire_reader.h"
#include "wire_walk.h"

#include "allocation.h"
#include "sized.h"

#include "weivel/value.h"

#include <math.h>
#include <string.h>

static int read_value(wire_reader *reader, weivel_standard_value *into, uint32_t depth, size_t value_depth,
                      const weivel_standard_field_path *path);

static int read_value_items(wire_reader *reader, weivel_standard_value *made, uint32_t depth, size_t value_depth,
                            const weivel_standard_field_path *path) {
    weivel_standard_value *items;
    void *taken = NULL;
    size_t count = 0;
    size_t at;
    if (!wire_read_count(reader, 1, &count, path) || !wire_take_array(reader, count, sizeof *items, &taken, path)) {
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
    if (!wire_read_count(reader, 5, &count, path) || !wire_take_array(reader, count, sizeof *entries, &taken, path)) {
        return 0;
    }
    entries = taken;
    for (at = 0; at < count; at++) {
        weivel_standard_field_path item = {path, NULL, at};
        weivel_standard_entry entry;
        size_t key_length = 0;
        memset(&entry, 0, sizeof entry);
        if (!wire_read_count(reader, 1, &key_length, &item) || !wire_read_text_bytes(reader, key_length, &entry.key, &item) ||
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
        if (!wire_read_u8(reader, &boolean, path)) {
            return 0;
        }
        made->boolean = boolean;
        return boolean <= 1 || weivel_standard_wire_fail(&reader->failure, path, "a boolean is not 0 or 1");
    case WEIVEL_STANDARD_VALUE_NUMBER:
        if (!wire_read_u64(reader, &bits, path)) {
            return 0;
        }
        made->number = wire_bits_double(bits);
        return isfinite(made->number) || weivel_standard_wire_fail(&reader->failure, path, "a number is not finite");
    case WEIVEL_STANDARD_VALUE_TEXT:
        return wire_read_count(reader, 1, &made->length, path) &&
               wire_read_text_bytes(reader, made->length, &made->text, path);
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
    if (!wire_count_nodes(reader, 1, path) || !wire_read_u8(reader, &kind, path)) {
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
    if (!wire_read_u64(reader, &id, path)) {
        return 0;
    }
    if (id == 0) {
        return 1;
    }
    if (handles == NULL || handles->size < WIRE_HANDLES_FIRST_SHAPE || handles->find == NULL) {
        return weivel_standard_wire_fail(&reader->failure, path, "a handle crosses and no handles were given");
    }
    if (!wire_count_nodes(reader, 1, path) || wire_is_measuring(reader)) {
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

/** The bytes of an offered mask of `operations` operations, which cannot wrap whatever the width of `size_t`. */
static size_t mask_bytes(uint32_t operations) {
    return (size_t)(operations / 8u) + (operations % 8u != 0u);
}

/** While a refusal's path is being found, keeps the path of the definition read at `at` when it is the one wanted. */
static int is_located(wire_reader *reader, const uint8_t *at, const weivel_standard_field_path *path) {
    if (reader->locating != (size_t)(at - reader->bytes) || reader->located != NULL) {
        return 1;
    }
    reader->located = weivel_standard_path_text(path);
    return reader->located != NULL || weivel_standard_wire_fail_memory(&reader->failure);
}

/**
 * Reads a definition's whose byte, id and, for the sender's, its offered operations; resolving it waits until the part
 * is filled. `description` describes a DEFINITION; a DESCRIBED_DEFINITION's lies at `description_slot`.
 */
static int read_definition(wire_reader *reader, const weivel_standard_description *description, void *slot,
                           void *description_slot, const weivel_standard_field_path *path) {
    const uint8_t *at = reader->bytes + reader->position;
    const uint8_t *mask = NULL;
    uint8_t whose = WEIVEL_STANDARD_WIRE_SENDERS;
    uint64_t id = 0;
    uint32_t operations = 0;
    if (reader->staged != NULL) {
        if (!wire_read_u64(reader, &id, path)) {
            return 0;
        }
        whose = id == 0 ? WEIVEL_STANDARD_WIRE_NOBODYS : WEIVEL_STANDARD_WIRE_SENDERS;
    } else if (!wire_read_u8(reader, &whose, path)) {
        return 0;
    }
    if (whose == WEIVEL_STANDARD_WIRE_NOBODYS) {
        void *none = NULL;
        if (slot != NULL) {
            memcpy(slot, &none, sizeof none);
        }
        return 1;
    }
    if (whose > WEIVEL_STANDARD_WIRE_RECEIVERS) {
        return weivel_standard_wire_fail(&reader->failure, path, "a whose byte is neither 0, 1 nor 2");
    }
    if (reader->staged == NULL && !wire_read_u64(reader, &id, path)) {
        return 0;
    }
    if (id == 0) {
        return weivel_standard_wire_fail(&reader->failure, path, "a definition's id is 0");
    }
    if (whose == WEIVEL_STANDARD_WIRE_SENDERS &&
        (!wire_read_u32(reader, &operations, path) || !wire_read_bytes(reader, mask_bytes(operations), &mask, path))) {
        return 0;
    }
    if (operations % 8 != 0 && (mask[operations / 8] >> (operations % 8)) != 0) {
        return weivel_standard_wire_fail(&reader->failure, path, "an offered mask sets a bit past its operations");
    }
    if (!wire_count_nodes(reader, 1, path)) {
        return 0;
    }
    reader->holdings++;
    if (wire_is_measuring(reader)) {
        reader->deferred_capacity++;
        return is_located(reader, at, path);
    }
    reader->deferred[reader->deferred_count].at = at;
    reader->deferred[reader->deferred_count].slot = slot;
    reader->deferred[reader->deferred_count].description = description;
    reader->deferred[reader->deferred_count].description_slot = description_slot;
    reader->deferred[reader->deferred_count].whose = whose;
    reader->deferred[reader->deferred_count].id = id;
    reader->deferred[reader->deferred_count].operations = operations;
    reader->deferred[reader->deferred_count].mask = mask;
    reader->deferred_count++;
    return 1;
}

static int read_scalar(wire_reader *reader, uint32_t kind, void *slot, const weivel_standard_field_path *path) {
    uint32_t u32 = 0;
    uint64_t u64 = 0;
    size_t size;
    switch (kind) {
    case WEIVEL_STANDARD_DESCRIBED_U32:
        if (!wire_read_u32(reader, &u32, path)) {
            return 0;
        }
        if (slot != NULL) {
            memcpy(slot, &u32, sizeof u32);
        }
        return 1;
    case WEIVEL_STANDARD_DESCRIBED_U64:
    case WEIVEL_STANDARD_DESCRIBED_I64:
    case WEIVEL_STANDARD_DESCRIBED_F64:
        if (!wire_read_u64(reader, &u64, path)) {
            return 0;
        }
        if (slot != NULL) {
            memcpy(slot, &u64, sizeof u64);
        }
        return 1;
    case WEIVEL_STANDARD_DESCRIBED_SIZE:
        if (!wire_read_u64(reader, &u64, path)) {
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
    return wire_count_nodes(reader, 1, path) && read_scalar(reader, field->element, element, path);
}

static int read_array(wire_reader *reader, const wire_field *field, void *slot, size_t *count, uint32_t depth,
                      const weivel_standard_field_path *path) {
    size_t stride = weivel_standard_wire_element_size(reader->contract, field->element, field->type);
    unsigned char *items;
    void *taken = NULL;
    size_t at;
    if (!wire_read_count(reader, smallest_element(field->element), count, path) ||
        !wire_count_nodes(reader, *count, path) || !wire_take_array(reader, *count, stride, &taken, path)) {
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

/** A TEXTS' or BYTES' presence and count, in whichever form the reader reads. */
static int read_present_count(wire_reader *reader, size_t smallest, int *present, size_t *count,
                              const weivel_standard_field_path *path) {
    *count = 0;
    if (reader->staged != NULL) {
        return wire_read_staged_count(reader, smallest, present, count, path);
    }
    return wire_read_presence(reader, present, path) && (!*present || wire_read_count(reader, smallest, count, path));
}

/**
 * Memory for `count` items of `stride` bytes, at least one byte when present, so a present empty TEXTS or BYTES
 * arrives as a pointer that is not NULL, as a consumer in one process can hand one.
 */
static int take_present(wire_reader *reader, int present, size_t count, size_t stride, void **taken,
                        const weivel_standard_field_path *path) {
    *taken = NULL;
    if (!present) {
        return 1;
    }
    return count == 0 ? wire_take(reader, 1, taken, path) : wire_take_array(reader, count, stride, taken, path);
}

static int read_texts(wire_reader *reader, void *slot, size_t *count, const weivel_standard_field_path *path) {
    const char **texts;
    void *taken = NULL;
    size_t at;
    int present = 0;
    if (!read_present_count(reader, 1, &present, count, path) ||
        !take_present(reader, present, *count, sizeof *texts, &taken, path)) {
        return 0;
    }
    texts = taken;
    for (at = 0; at < *count; at++) {
        weivel_standard_field_path item = {path, NULL, at};
        const char *text = NULL;
        if (!wire_read_text(reader, &text, &item)) {
            return 0;
        }
        if (texts != NULL) {
            texts[at] = text;
        }
    }
    if (slot != NULL) {
        memcpy(slot, &taken, sizeof taken);
    }
    return 1;
}

static int read_raw_bytes(wire_reader *reader, void *slot, size_t *count, const weivel_standard_field_path *path) {
    const uint8_t *at = NULL;
    void *taken = NULL;
    int present = 0;
    if (!wire_count_nodes(reader, 1, path) || !read_present_count(reader, 1, &present, count, path) ||
        !wire_read_bytes(reader, *count, &at, path) || !take_present(reader, present, *count, 1, &taken, path)) {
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
    if (!wire_read_presence(reader, &present, path)) {
        return 0;
    }
    if (present) {
        int is_value = field->element == WEIVEL_STANDARD_DESCRIBED_VALUE;
        size_t size = is_value ? sizeof(weivel_standard_value) : reader->contract->types[field->type].size;
        if (!wire_take(reader, size, &taken, path)) {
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
/** A staged DESCRIPTION: the reference of a description the staged form's references find. */
static int read_staged_description(wire_reader *reader, void *slot, const weivel_standard_field_path *path) {
    const weivel_standard_description *found = NULL;
    uint64_t reference = 0;
    weivel_status status;
    if (!wire_read_u64(reader, &reference, path)) {
        return 0;
    }
    if (reference != 0) {
        if (++reader->descriptions > WEIVEL_STANDARD_WIRE_DESCRIPTIONS_PER_PART) {
            return weivel_standard_wire_fail(&reader->failure, path, "the part holds more descriptions than the limit");
        }
        reader->holdings++;
        if (!wire_is_measuring(reader)) {
            status = reader->staged->find_description(reader->staged->context, reference, &found);
            if (status == WEIVEL_STATUS_OUT_OF_MEMORY) {
                return weivel_standard_wire_fail_memory(&reader->failure);
            }
            if (status != WEIVEL_STATUS_OK || found == NULL) {
                return weivel_standard_wire_fail(&reader->failure, path, "no description is held under its reference");
            }
        }
    }
    if (slot != NULL) {
        memcpy(slot, &found, sizeof found);
    }
    return 1;
}

static int read_slot(wire_reader *reader, const wire_field *field, void *slot, size_t *count, uint32_t depth,
                     const weivel_standard_field_path *path) {
    const char *text = NULL;
    void *handle = NULL;
    switch (field->kind) {
    case WEIVEL_STANDARD_DESCRIBED_TEXT:
        if (!wire_read_text(reader, &text, path)) {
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
    case WEIVEL_STANDARD_DESCRIBED_DEFINITION:
        return read_definition(reader, field->nested, slot, NULL, path);
    case WEIVEL_STANDARD_DESCRIBED_DESCRIPTION:
        return reader->staged != NULL ? read_staged_description(reader, slot, path)
                                      : weivel_standard_wire_read_description(reader, slot, path);
    default:
        return wire_count_nodes(reader, 1, path) && read_scalar(reader, field->kind, slot, path);
    }
}

static int read_struct(wire_reader *reader, size_t type_at, unsigned char *base, uint32_t depth,
                       const weivel_standard_field_path *path) {
    const wire_type *type = &reader->contract->types[type_at];
    size_t member;
    if (depth > reader->limits.depth) {
        return weivel_standard_wire_fail(&reader->failure, path, "the part nests deeper than the limit");
    }
    if (!wire_count_nodes(reader, 1, path)) {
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
        if (field->kind == WEIVEL_STANDARD_DESCRIBED_DESCRIBED_DEFINITION) {
            if (!read_definition(reader, NULL, base == NULL ? NULL : base + field->offset,
                                 base == NULL ? NULL : base + type->fields[field->description_member].offset,
                                 &step)) {
                return 0;
            }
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
    /** The id the other side keeps a held answer under, 0 for none. */
    uint64_t held;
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

static int read_answer_value(wire_reader *reader, const wire_field *field, staged_parameter *staged, int writes,
                             const weivel_standard_field_path *path);

/** Reads one answer or the refusal into its staging, or measures it; a held answer's id first. */
static int read_answer(wire_reader *reader, const wire_field *field, staged_parameter *staged, int writes,
                       const weivel_standard_field_path *path) {
    uint64_t held = 0;
    if (!field->holds_definitions || reader->staged != NULL) {
        return read_answer_value(reader, field, staged, writes, path);
    }
    reader->holdings = 0;
    if (!wire_read_u64(reader, &held, path) || !read_answer_value(reader, field, staged, writes, path)) {
        return 0;
    }
    if ((held == 0) != (reader->holdings == 0)) {
        return weivel_standard_wire_fail(&reader->failure, path,
                                         held == 0 ? "a held answer's id is 0 beside a definition"
                                                   : "a held answer's id is not 0 beside no definition");
    }
    staged->held = held;
    return 1;
}

static int read_answer_value(wire_reader *reader, const wire_field *field, staged_parameter *staged, int writes,
                             const weivel_standard_field_path *path) {
    size_t count = 0;
    void *copy = NULL;
    switch (field->kind) {
    case WEIVEL_STANDARD_DESCRIBED_POINTER:
        if (!wire_take(reader, reader->contract->types[field->type].size, &copy, path)) {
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
    if (reader->deferred_capacity > (reader->limits.memory_bytes - total) / sizeof(wire_deferred)) {
        return weivel_standard_wire_fail(&reader->failure, NULL, "the part takes more memory than the limit");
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
    if (reader->deferred_capacity > 0) {
        reader->deferred = weivel_standard_memory_allocate(reader->deferred_capacity * sizeof *reader->deferred);
        if (reader->deferred == NULL) {
            return weivel_standard_wire_fail_memory(&reader->failure);
        }
    }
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
    reader->descriptions = 0;
    reader->deferred_count = 0;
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

static void *storage_of_struct(const wire_type *type, void *answer) {
    size_t covered;
    size_t offset;
    if (type->storage == WIRE_NO_INDEX) {
        return NULL;
    }
    covered = type->sized ? weivel_standard_sized_size(answer) : type->size;
    offset = type->fields[type->storage].offset;
    return offset + sizeof(void *) <= covered ? (unsigned char *)answer + offset : NULL;
}

void *weivel_standard_wire_storage_of(const weivel_standard_wire_contract *contract, const wire_field *field,
                                      void *answer) {
    if (field->kind == WEIVEL_STANDARD_DESCRIBED_VALUE) {
        return &((weivel_standard_value_tree *)answer)->storage;
    }
    if (field->kind == WEIVEL_STANDARD_DESCRIBED_POINTER && field->type != WIRE_NO_INDEX) {
        return storage_of_struct(&contract->types[field->type], answer);
    }
    return NULL;
}

void weivel_standard_wire_free_storage_of(const weivel_standard_wire_contract *contract, const wire_field *field,
                                          void *answer) {
    void *storage = weivel_standard_wire_storage_of(contract, field, answer);
    void *block = NULL;
    if (storage != NULL) {
        memcpy(&block, storage, sizeof block);
        memset(storage, 0, sizeof block);
        weivel_standard_wire_storage_release(block);
    }
}

static void commit_struct(const weivel_standard_wire_contract *contract, const wire_field *field, void *target,
                          staged_parameter *staged, void **storage) {
    const wire_type *type = &contract->types[field->type];
    void *kept;
    if (type->sized) {
        weivel_standard_sized_write(target, staged->copy, type->size);
    } else {
        memcpy(target, staged->copy, type->size);
    }
    kept = weivel_standard_wire_storage_of(contract, field, target);
    memcpy(kept != NULL ? kept : (void *)storage, &staged->block, sizeof staged->block);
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

static void release_deferred(wire_reader *reader) {
    weivel_standard_memory_release(reader->deferred);
    reader->deferred = NULL;
    reader->deferred_count = 0;
}

typedef weivel_status (*finds_definition)(void *, const weivel_standard_description *, uint32_t, uint64_t,
                                          const uint8_t *, size_t, const weivel_standard_description **,
                                          const void **);
typedef weivel_status (*keeps_held_answer)(void *, size_t, const void *, uint64_t);

/**
 * Refuses the part at the path of the deferred definition, found by walking the bytes again as the measure walked
 * them, so a path is made only for the one refusal that names it.
 */
static int refuse_definition(wire_reader *reader, const part_call *call, const wire_deferred *deferred,
                             const char *reason) {
    wire_reader walk;
    memset(&walk, 0, sizeof walk);
    walk.contract = reader->contract;
    walk.bytes = reader->bytes;
    walk.length = reader->length;
    walk.handles = reader->handles;
    walk.limits = reader->limits;
    walk.staged = reader->staged;
    walk.locating = (size_t)(deferred->at - reader->bytes);
    measure_part(&walk, call);
    weivel_standard_memory_release(walk.failure.path);
    if (walk.located == NULL) {
        return weivel_standard_wire_fail_memory(&reader->failure);
    }
    weivel_standard_wire_fail_at(&reader->failure, walk.located, reason);
    weivel_standard_memory_release(walk.located);
    return 0;
}

/** The description a deferred definition is read by: its nested one, or the one its DESCRIPTION member holds. */
static const weivel_standard_description *deferred_description(const wire_deferred *deferred) {
    const weivel_standard_description *description = deferred->description;
    if (description == NULL && deferred->description_slot != NULL) {
        memcpy(&description, deferred->description_slot, sizeof description);
    }
    return description;
}

/** A definition the sender offers: one offered bit per operation its description lists, every release among them. */
static int offers_what_it_must(const weivel_standard_description *description, const wire_deferred *deferred) {
    weivel_standard_description own;
    uint32_t operations = deferred->operations;
    const uint8_t *mask = deferred->mask;
    size_t operation;
    weivel_standard_sized_read(&own, sizeof own, description);
    if (operations != own.operation_count) {
        return 0;
    }
    for (operation = 0; operation < own.operation_count; operation++) {
        if (own.operations[operation].returns == WEIVEL_STANDARD_DESCRIBED_NOTHING &&
            !((mask[operation / 8] >> (operation % 8)) & 1u)) {
            return 0;
        }
    }
    return 1;
}

/** Checks every deferred definition before any is handed to the handles, so a refusal here calls none. */
static int deferred_are_whole(wire_reader *reader, const part_call *call) {
    size_t at;
    for (at = 0; at < reader->deferred_count; at++) {
        const wire_deferred *deferred = &reader->deferred[at];
        const weivel_standard_description *description = deferred_description(deferred);
        if (description == NULL) {
            return refuse_definition(reader, call, deferred, "a described definition has no description beside it");
        }
        if (deferred->whose == WEIVEL_STANDARD_WIRE_SENDERS && !offers_what_it_must(description, deferred)) {
            return refuse_definition(reader, call, deferred,
                                     "a definition's offered mask does not fit its description, or leaves a release "
                                     "out");
        }
    }
    return 1;
}

static int resolve_definition(wire_reader *reader, const part_call *call, finds_definition find,
                              const wire_deferred *deferred) {
    const weivel_standard_description *described = deferred_description(deferred);
    const weivel_standard_description *recorded = NULL;
    uint32_t whose = deferred->whose;
    int senders = whose == WEIVEL_STANDARD_WIRE_SENDERS;
    const void *definition = NULL;
    int equal = 1;
    weivel_status status =
        find(reader->handles->context, described, whose, deferred->id, senders ? deferred->mask : NULL,
             senders ? mask_bytes(deferred->operations) : 0, &recorded, &definition);
    if (status == WEIVEL_STATUS_OUT_OF_MEMORY) {
        return weivel_standard_wire_fail_memory(&reader->failure);
    }
    if (status != WEIVEL_STATUS_OK || definition == NULL) {
        return refuse_definition(reader, call, deferred, "the handles found nothing for a definition's id");
    }
    if (recorded == NULL) {
        return refuse_definition(reader, call, deferred, "the handles recorded no description for a definition's id");
    }
    if (recorded != described &&
        (weivel_standard_wire_descriptions_equal(recorded, described, &equal) != WEIVEL_STATUS_OK || !equal)) {
        return refuse_definition(reader, call, deferred, "a definition's id was recorded with another description");
    }
    if (deferred->description_slot != NULL) {
        memcpy(deferred->description_slot, &recorded, sizeof recorded);
    }
    memcpy(deferred->slot, &definition, sizeof definition);
    return 1;
}

static int resolve_held(wire_reader *reader, const part_call *call) {
    const void *function =
        weivel_standard_wire_handles_function(reader->handles, offsetof(weivel_standard_wire_handles, held_answer));
    keeps_held_answer keep;
    size_t at;
    for (at = 0; at < call->operation->parameter_count; at++) {
        weivel_standard_field_path path = {NULL, call->operation->parameters[at].name, 0};
        weivel_status status;
        if (call->staged[at].held == 0 || !walks(call, at) || !writes_parameter(call, at)) {
            continue;
        }
        if (function == NULL) {
            return weivel_standard_wire_fail(&reader->failure, &path, "a held answer crosses and no handles keep it");
        }
        memcpy(&keep, &function, sizeof keep);
        status = keep(reader->handles->context, at, answer_target(call->arguments, at), call->staged[at].held);
        if (status == WEIVEL_STATUS_OUT_OF_MEMORY) {
            return weivel_standard_wire_fail_memory(&reader->failure);
        }
        if (status != WEIVEL_STATUS_OK) {
            return weivel_standard_wire_fail(&reader->failure, &path, "the handles kept no answer for its id");
        }
    }
    return 1;
}

/**
 * Hands every definition the part holds to the handles, then every held answer's id, once the whole part is filled
 * and every description in it laid out and checked.
 */
static int resolve_part(wire_reader *reader, const part_call *call) {
    const void *function = weivel_standard_wire_handles_function(
        reader->handles, offsetof(weivel_standard_wire_handles, find_definition));
    finds_definition find;
    size_t at;
    if (!deferred_are_whole(reader, call)) {
        release_blocks(call);
        return 0;
    }
    if (reader->deferred_count > 0 && function == NULL) {
        refuse_definition(reader, call, &reader->deferred[0], "a definition crosses and no handles find it");
        release_blocks(call);
        return 0;
    }
    memcpy(&find, &function, sizeof find);
    for (at = 0; at < reader->deferred_count; at++) {
        if (!resolve_definition(reader, call, find, &reader->deferred[at])) {
            release_blocks(call);
            return 0;
        }
    }
    if (!resolve_held(reader, call)) {
        release_blocks(call);
        return 0;
    }
    return 1;
}

static int decode_part(wire_reader *reader, const part_call *call, void **storages) {
    size_t at;
    for (at = 0; at < call->operation->parameter_count; at++) {
        if (walks(call, at) && !target_is_usable(reader, call->operation, at, call->part, call->arguments)) {
            return 0;
        }
    }
    if (!measure_part(reader, call) || !allocate_blocks(reader, call) || !fill_part(reader, call) ||
        !resolve_part(reader, call)) {
        if (call->part == WEIVEL_STANDARD_WIRE_INPUTS) {
            clear_inputs(call);
        }
        return 0;
    }
    commit_part(reader, call, storages);
    return 1;
}

static weivel_status decode(const weivel_standard_wire_contract *contract, size_t operation,
                            weivel_standard_wire_part part, const uint8_t *payload, size_t payload_length,
                            void *const *arguments, const weivel_standard_wire_handles *handles,
                            const wire_staged *staged, const weivel_standard_wire_limits *limits, void **storages,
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
    reader.staged = staged;
    reader.limits = weivel_standard_wire_limits_read(limits);
    reader.locating = SIZE_MAX;
    call.operation = &contract->operations[operation];
    call.part = part;
    call.arguments = arguments;
    call.staged = weivel_standard_memory_allocate_zeroed(count == 0 ? 1 : count, sizeof *call.staged);
    if (call.staged == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    status = decode_part(&reader, &call, storages) ? WEIVEL_STATUS_OK : weivel_standard_wire_report(&reader.failure,
                                                                                                    refusal);
    release_deferred(&reader);
    weivel_standard_memory_release(call.staged);
    return status;
}

weivel_status weivel_standard_wire_decode(const weivel_standard_wire_contract *contract, size_t operation,
                                          weivel_standard_wire_part part, const uint8_t *payload,
                                          size_t payload_length, void *const *arguments,
                                          const weivel_standard_wire_handles *handles,
                                          const weivel_standard_wire_limits *limits, void **storages,
                                          weivel_standard_refusal *refusal) {
    return decode(contract, operation, part, payload, payload_length, arguments, handles, NULL, limits, storages,
                  refusal);
}

weivel_status wire_staged_decode(const weivel_standard_wire_contract *contract, size_t operation,
                                 weivel_standard_wire_part part, const uint8_t *bytes, size_t length,
                                 void *const *arguments, const weivel_standard_wire_handles *handles,
                                 const wire_staged *staged, const weivel_standard_wire_limits *limits,
                                 void **storages, weivel_standard_refusal *refusal) {
    if (staged == NULL || staged->find_description == NULL) {
        return weivel_standard_refuse_call(refusal, "no staged references were given", "pass the staged references");
    }
    return decode(contract, operation, part, bytes, length, arguments, handles, staged, limits, storages, refusal);
}

void weivel_standard_wire_storage_release(void *storage) {
    weivel_standard_memory_release(storage);
}
