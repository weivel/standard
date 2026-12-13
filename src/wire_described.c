#include "wire_described.h"

#include "sized.h"

#include "weivel/value.h"

#include <string.h>

typedef weivel_standard_description description_t;
typedef weivel_standard_described_type type_t;
typedef weivel_standard_described_member member_t;
typedef weivel_standard_described_enum enum_t;
typedef weivel_standard_described_enum_entry entry_t;
typedef weivel_standard_described_operation operation_t;
typedef weivel_standard_described_parameter parameter_t;
typedef weivel_standard_described_cancel cancel_t;
typedef weivel_standard_described_copy copy_t;

/** The largest struct a received description may lay out, far past any a definition holds, so sizes never overflow. */
#define LAID_OUT_STRUCT_LIMIT ((size_t)1024u * 1024u)

/** The fewest bytes each item takes on the wire, so a count is checked against what is left before it is taken. */
#define SMALLEST_TYPE 5u
#define SMALLEST_MEMBER 12u
#define SMALLEST_ENUM 5u
#define SMALLEST_ENTRY 5u
#define SMALLEST_OPERATION 9u
#define SMALLEST_PARAMETER 16u
#define SMALLEST_NAME 1u
#define SMALLEST_CANCEL 6u
#define SMALLEST_COPY 2u
#define SMALLEST_DESCRIPTION 29u

typedef struct aligned_u32 {
    char before;
    uint32_t value;
} aligned_u32;
typedef struct aligned_u64 {
    char before;
    uint64_t value;
} aligned_u64;
typedef struct aligned_double {
    char before;
    double value;
} aligned_double;
typedef struct aligned_size {
    char before;
    size_t value;
} aligned_size;
typedef struct aligned_pointer {
    char before;
    void *value;
} aligned_pointer;
typedef struct aligned_function {
    char before;
    void (*value)(void);
} aligned_function;
typedef struct aligned_value {
    char before;
    weivel_standard_value value;
} aligned_value;

/** One description being read, and how many nodes it has counted. */
typedef struct describing {
    wire_reader *reader;
    size_t nodes;
} describing;

static int fail(describing *state, const weivel_standard_field_path *path, const char *reason) {
    return weivel_standard_wire_fail(&state->reader->failure, path, reason);
}

static int count_node(describing *state, const weivel_standard_field_path *path) {
    if (++state->nodes > WEIVEL_STANDARD_WIRE_DESCRIPTION_NODE_LIMIT) {
        return fail(state, path, "a description holds more nodes than the description limit");
    }
    return wire_count_nodes(state->reader, 1, path);
}

/** A count of items of at least `smallest` bytes each, its array taken from the block. */
static int read_items(describing *state, size_t smallest, size_t stride, size_t *count, void **items,
                      const weivel_standard_field_path *path) {
    return wire_read_count(state->reader, smallest, count, path) &&
           wire_take_array(state->reader, *count, stride, items, path);
}

/** A name the description may leave absent: a member's `type`, `count` or `release`. */
static int read_name(describing *state, const char **name, const weivel_standard_field_path *path) {
    return wire_read_text(state->reader, name, path);
}

/**
 * A name every description holds: refused when absent, before anything lays the description out, since the layout
 * compares names before the check runs.
 */
static int read_required_name(describing *state, const char **name, const weivel_standard_field_path *path) {
    int present = 0;
    if (!wire_read_presence(state->reader, &present, path)) {
        return 0;
    }
    state->reader->position--;
    if (!present) {
        return fail(state, path, "a description's name is absent where one is required");
    }
    return wire_read_text(state->reader, name, path);
}

static int read_u32_into(describing *state, uint32_t *into, const weivel_standard_field_path *path) {
    uint32_t value = 0;
    if (!wire_read_u32(state->reader, &value, path)) {
        return 0;
    }
    if (into != NULL) {
        *into = value;
    }
    return 1;
}

static int read_member(describing *state, member_t *member, const weivel_standard_field_path *path) {
    member_t read;
    memset(&read, 0, sizeof read);
    if (!count_node(state, path) || !read_required_name(state, &read.name, path) || !read_u32_into(state, &read.kind, path) ||
        !read_u32_into(state, &read.element, path) || !read_name(state, &read.type, path) ||
        !read_name(state, &read.count, path) || !read_name(state, &read.release, path)) {
        return 0;
    }
    if (member != NULL) {
        *member = read;
    }
    return 1;
}

static int read_type(describing *state, type_t *type, const weivel_standard_field_path *path) {
    type_t read;
    void *members = NULL;
    size_t at;
    memset(&read, 0, sizeof read);
    if (!count_node(state, path) || !read_required_name(state, &read.name, path) ||
        !read_items(state, SMALLEST_MEMBER, sizeof(member_t), &read.member_count, &members, path)) {
        return 0;
    }
    for (at = 0; at < read.member_count; at++) {
        weivel_standard_field_path item = {path, "members", at};
        if (!read_member(state, members == NULL ? NULL : (member_t *)members + at, &item)) {
            return 0;
        }
    }
    read.members = members;
    if (type != NULL) {
        *type = read;
    }
    return 1;
}

static int read_enum(describing *state, enum_t *enumeration, const weivel_standard_field_path *path) {
    enum_t read;
    void *entries = NULL;
    size_t at;
    memset(&read, 0, sizeof read);
    if (!count_node(state, path) || !read_required_name(state, &read.name, path) ||
        !read_items(state, SMALLEST_ENTRY, sizeof(entry_t), &read.entry_count, &entries, path)) {
        return 0;
    }
    for (at = 0; at < read.entry_count; at++) {
        weivel_standard_field_path item = {path, "entries", at};
        entry_t entry;
        memset(&entry, 0, sizeof entry);
        if (!count_node(state, &item) || !read_required_name(state, &entry.name, &item) ||
            !read_u32_into(state, &entry.number, &item)) {
            return 0;
        }
        if (entries != NULL) {
            ((entry_t *)entries)[at] = entry;
        }
    }
    read.entries = entries;
    if (enumeration != NULL) {
        *enumeration = read;
    }
    return 1;
}

static int read_parameter(describing *state, parameter_t *parameter, const weivel_standard_field_path *path) {
    parameter_t read;
    memset(&read, 0, sizeof read);
    if (!count_node(state, path) || !read_required_name(state, &read.name, path) ||
        !read_u32_into(state, &read.kind, path) || !read_u32_into(state, &read.role, path) || !read_u32_into(state, &read.element, path) ||
        !read_name(state, &read.type, path) || !read_name(state, &read.count, path) ||
        !read_name(state, &read.release, path)) {
        return 0;
    }
    if (parameter != NULL) {
        *parameter = read;
    }
    return 1;
}

static int read_operation(describing *state, operation_t *operation, const weivel_standard_field_path *path) {
    operation_t read;
    void *parameters = NULL;
    size_t at;
    memset(&read, 0, sizeof read);
    if (!count_node(state, path) || !read_required_name(state, &read.name, path) ||
        !read_u32_into(state, &read.returns, path) ||
        !read_items(state, SMALLEST_PARAMETER, sizeof(parameter_t), &read.parameter_count, &parameters, path)) {
        return 0;
    }
    for (at = 0; at < read.parameter_count; at++) {
        weivel_standard_field_path item = {path, "parameters", at};
        if (!read_parameter(state, parameters == NULL ? NULL : (parameter_t *)parameters + at, &item)) {
            return 0;
        }
    }
    read.parameters = parameters;
    if (operation != NULL) {
        *operation = read;
    }
    return 1;
}

static int read_names(describing *state, const char *const **names, size_t *count, const char *key,
                      const weivel_standard_field_path *parent) {
    weivel_standard_field_path list = {parent, key, 0};
    void *items = NULL;
    size_t at;
    if (!read_items(state, SMALLEST_NAME, sizeof(const char *), count, &items, &list)) {
        return 0;
    }
    for (at = 0; at < *count; at++) {
        weivel_standard_field_path item = {&list, NULL, at};
        const char *name = NULL;
        if (!count_node(state, &item) || !read_required_name(state, &name, &item)) {
            return 0;
        }
        if (items != NULL) {
            ((const char **)items)[at] = name;
        }
    }
    *names = items;
    return 1;
}

static int read_copy(describing *state, copy_t *copy, const weivel_standard_field_path *path) {
    copy_t read;
    memset(&read, 0, sizeof read);
    if (!count_node(state, path) || !read_required_name(state, &read.to, path) ||
        !read_required_name(state, &read.from, path)) {
        return 0;
    }
    if (copy != NULL) {
        *copy = read;
    }
    return 1;
}

static int read_cancel(describing *state, cancel_t *cancel, const weivel_standard_field_path *path) {
    weivel_standard_field_path list = {path, "copies", 0};
    cancel_t read;
    void *copies = NULL;
    size_t at;
    memset(&read, 0, sizeof read);
    if (!count_node(state, path) || !read_required_name(state, &read.operation, path) ||
        !read_required_name(state, &read.cancelled, path) ||
        !read_items(state, SMALLEST_COPY, sizeof(copy_t), &read.copy_count, &copies, &list)) {
        return 0;
    }
    for (at = 0; at < read.copy_count; at++) {
        weivel_standard_field_path item = {&list, NULL, at};
        if (!read_copy(state, copies == NULL ? NULL : (copy_t *)copies + at, &item)) {
            return 0;
        }
    }
    read.copies = copies;
    if (cancel != NULL) {
        *cancel = read;
    }
    return 1;
}

static int read_cancels(describing *state, description_t *read, const weivel_standard_field_path *path) {
    weivel_standard_field_path list = {path, "cancels", 0};
    void *cancels = NULL;
    size_t at;
    if (!read_items(state, SMALLEST_CANCEL, sizeof(cancel_t), &read->cancel_count, &cancels, &list)) {
        return 0;
    }
    for (at = 0; at < read->cancel_count; at++) {
        weivel_standard_field_path item = {&list, NULL, at};
        if (!read_cancel(state, cancels == NULL ? NULL : (cancel_t *)cancels + at, &item)) {
            return 0;
        }
    }
    read->cancels = cancels;
    return 1;
}

static int read_description_body(describing *state, unsigned nesting, const description_t **made,
                                 const weivel_standard_field_path *path);

static int read_types(describing *state, description_t *read, const weivel_standard_field_path *path) {
    weivel_standard_field_path list = {path, "types", 0};
    void *types = NULL;
    size_t at;
    if (!read_items(state, SMALLEST_TYPE, sizeof(type_t), &read->type_count, &types, &list)) {
        return 0;
    }
    if (read->type_count > WEIVEL_STANDARD_WIRE_DESCRIPTION_TYPE_LIMIT) {
        return fail(state, &list, "a description holds more structs than the description limit");
    }
    for (at = 0; at < read->type_count; at++) {
        weivel_standard_field_path item = {&list, NULL, at};
        if (!read_type(state, types == NULL ? NULL : (type_t *)types + at, &item)) {
            return 0;
        }
    }
    read->types = types;
    return 1;
}

static int read_enums(describing *state, description_t *read, const weivel_standard_field_path *path) {
    weivel_standard_field_path list = {path, "enums", 0};
    void *enums = NULL;
    size_t at;
    if (!read_items(state, SMALLEST_ENUM, sizeof(enum_t), &read->enum_count, &enums, &list)) {
        return 0;
    }
    for (at = 0; at < read->enum_count; at++) {
        weivel_standard_field_path item = {&list, NULL, at};
        if (!read_enum(state, enums == NULL ? NULL : (enum_t *)enums + at, &item)) {
            return 0;
        }
    }
    read->enums = enums;
    return 1;
}

static int read_operations(describing *state, description_t *read, const weivel_standard_field_path *path) {
    weivel_standard_field_path list = {path, "operations", 0};
    void *operations = NULL;
    size_t at;
    if (!read_items(state, SMALLEST_OPERATION, sizeof(operation_t), &read->operation_count, &operations, &list)) {
        return 0;
    }
    for (at = 0; at < read->operation_count; at++) {
        weivel_standard_field_path item = {&list, NULL, at};
        if (!read_operation(state, operations == NULL ? NULL : (operation_t *)operations + at, &item)) {
            return 0;
        }
    }
    read->operations = operations;
    return 1;
}

static int read_nested(describing *state, description_t *read, unsigned nesting,
                       const weivel_standard_field_path *path) {
    weivel_standard_field_path list = {path, "definitions", 0};
    void *definitions = NULL;
    size_t at;
    if (!read_items(state, SMALLEST_DESCRIPTION, sizeof(const description_t *), &read->definition_count,
                    &definitions, &list)) {
        return 0;
    }
    if (read->definition_count > 0 && nesting >= WEIVEL_STANDARD_DESCRIPTION_DEPTH_LIMIT) {
        return fail(state, &list, "a description nests deeper than WEIVEL_STANDARD_DESCRIPTION_DEPTH_LIMIT");
    }
    for (at = 0; at < read->definition_count; at++) {
        weivel_standard_field_path item = {&list, NULL, at};
        const description_t *nested = NULL;
        if (!read_description_body(state, nesting + 1, &nested, &item)) {
            return 0;
        }
        if (definitions != NULL) {
            ((const description_t **)definitions)[at] = nested;
        }
    }
    read->definitions = definitions;
    return 1;
}

/** The scratch a layout needs, one mark and one alignment per struct, taken in both passes so the measure holds it. */
typedef struct layout_scratch {
    unsigned char *marks;
    size_t *alignments;
} layout_scratch;

static int take_scratch(describing *state, size_t type_count, layout_scratch *scratch,
                        const weivel_standard_field_path *path) {
    void *marks = NULL;
    void *alignments = NULL;
    if (!wire_take(state->reader, type_count == 0 ? 1 : type_count, &marks, path) ||
        !wire_take_array(state->reader, type_count == 0 ? 1 : type_count, sizeof(size_t), &alignments, path)) {
        return 0;
    }
    scratch->marks = marks;
    scratch->alignments = alignments;
    return 1;
}

static int read_description_body(describing *state, unsigned nesting, const description_t **made,
                                 const weivel_standard_field_path *path) {
    description_t read;
    void *taken = NULL;
    layout_scratch scratch;
    memset(&read, 0, sizeof read);
    read.size = (uint32_t)sizeof read;
    if (!count_node(state, path) || !wire_take(state->reader, sizeof read, &taken, path) ||
        !read_required_name(state, &read.definition, path) || !read_types(state, &read, path) ||
        !read_enums(state, &read, path) || !read_operations(state, &read, path) ||
        !read_names(state, &read.blocking, &read.blocking_count, "blocking", path) ||
        !read_names(state, &read.borrowing, &read.borrowing_count, "borrowing", path) ||
        !read_cancels(state, &read, path) || !take_scratch(state, read.type_count, &scratch, path) || !read_nested(state, &read, nesting, path)) {
        return 0;
    }
    *made = NULL;
    if (taken == NULL) {
        return 1;
    }
    memcpy(taken, &read, sizeof read);
    return weivel_standard_wire_lay_out(state->reader, taken, scratch.marks, scratch.alignments, made, path);
}

int weivel_standard_wire_read_description(wire_reader *reader, void *slot, const weivel_standard_field_path *path) {
    describing state;
    const description_t *made = NULL;
    int present = 0;
    if (!wire_read_presence(reader, &present, path)) {
        return 0;
    }
    if (present) {
        if (++reader->descriptions > WEIVEL_STANDARD_WIRE_DESCRIPTIONS_PER_PART) {
            return weivel_standard_wire_fail(&reader->failure, path, "the part holds more descriptions than the limit");
        }
        state.reader = reader;
        state.nodes = 0;
        if (!read_description_body(&state, 0, &made, path)) {
            return 0;
        }
        reader->holdings++;
    }
    if (slot != NULL) {
        memcpy(slot, &made, sizeof made);
    }
    return 1;
}

/* Layout. */

static const type_t *type_named(const description_t *description, const char *name, size_t *index) {
    size_t at;
    for (at = 0; name != NULL && at < description->type_count; at++) {
        if (strcmp(description->types[at].name, name) == 0) {
            if (index != NULL) {
                *index = at;
            }
            return &description->types[at];
        }
    }
    return NULL;
}

static int holds_a_struct(uint32_t kind, uint32_t element) {
    return kind == WEIVEL_STANDARD_DESCRIBED_STRUCT ||
           ((kind == WEIVEL_STANDARD_DESCRIBED_POINTER || kind == WEIVEL_STANDARD_DESCRIBED_ARRAY) &&
            element == WEIVEL_STANDARD_DESCRIBED_STRUCT);
}

static int same_text(const char *first, const char *second) {
    return first == NULL ? second == NULL : second != NULL && strcmp(first, second) == 0;
}

static int is_marked(const unsigned char *marks, size_t at) {
    return (marks[at / 8] >> (at % 8)) & 1u;
}

static void mark(unsigned char *marks, size_t at) {
    marks[at / 8] = (unsigned char)(marks[at / 8] | (1u << (at % 8)));
}

static const enum_t *enum_named(const description_t *description, const char *name) {
    size_t at;
    for (at = 0; at < description->enum_count; at++) {
        if (description->enums[at].name != NULL && strcmp(description->enums[at].name, name) == 0) {
            return &description->enums[at];
        }
    }
    return NULL;
}

/** Whether the enum `name` has the same entries, names and numbers in order, received and here. */
static int same_enum(const description_t *received, const description_t *local, const char *name) {
    const enum_t *mine = enum_named(received, name);
    const enum_t *theirs = enum_named(local, name);
    size_t at;
    if (mine == NULL || theirs == NULL || mine->entry_count != theirs->entry_count) {
        return mine == NULL && theirs == NULL;
    }
    for (at = 0; at < mine->entry_count; at++) {
        if (!same_text(mine->entries[at].name, theirs->entries[at].name) ||
            mine->entries[at].number != theirs->entries[at].number) {
            return 0;
        }
    }
    return 1;
}

/**
 * Whether the received struct at `at` has the canonical form of the local `known`: its members alike in order, each
 * enum they name alike entry by entry, and each struct they name alike by the same rule. A struct met again on the way is taken as alike, its first meeting
 * deciding.
 */
static int same_form(const description_t *received, size_t at, const description_t *local, const type_t *known,
                     unsigned char *walked) {
    const type_t *type = &received->types[at];
    size_t member;
    if (is_marked(walked, at)) {
        return 1;
    }
    mark(walked, at);
    if (type->member_count != known->member_count) {
        return 0;
    }
    for (member = 0; member < type->member_count; member++) {
        const member_t *mine = &type->members[member];
        const member_t *theirs = &known->members[member];
        size_t next = 0;
        const type_t *reached;
        if (!same_text(mine->name, theirs->name) || mine->kind != theirs->kind || mine->element != theirs->element ||
            !same_text(mine->type, theirs->type) || !same_text(mine->count, theirs->count) ||
            !same_text(mine->release, theirs->release)) {
            return 0;
        }
        if (mine->kind == WEIVEL_STANDARD_DESCRIBED_U32 && mine->type != NULL &&
            !same_enum(received, local, mine->type)) {
            return 0;
        }
        if (!holds_a_struct(mine->kind, mine->element)) {
            continue;
        }
        reached = type_named(local, theirs->type, NULL);
        if (type_named(received, mine->type, &next) == NULL || reached == NULL ||
            !same_form(received, next, local, reached, walked)) {
            return 0;
        }
    }
    return 1;
}

/** What a search of the local descriptions found for a received name. */
typedef enum local_match { NOT_KNOWN = 0, KNOWN_ALIKE = 1, KNOWN_OTHERWISE = 2 } local_match;

/** The local struct named like the received one at `at` and of its form, among every local description. */
typedef struct known_struct {
    const description_t *received;
    size_t at;
    description_t owner;
    const type_t *known;
    local_match match;
} known_struct;

static void search_local_types(const description_t *local, unsigned depth, known_struct *search) {
    description_t own;
    const type_t *named;
    size_t at;
    if (local == NULL || depth > WEIVEL_STANDARD_DESCRIPTION_DEPTH_LIMIT || search->match == KNOWN_ALIKE) {
        return;
    }
    weivel_standard_sized_read(&own, sizeof own, local);
    named = type_named(&own, search->received->types[search->at].name, NULL);
    if (named != NULL) {
        unsigned char walked[WEIVEL_STANDARD_WIRE_DESCRIPTION_TYPE_LIMIT / 8];
        memset(walked, 0, sizeof walked);
        if (same_form(search->received, search->at, &own, named, walked)) {
            search->owner = own;
            search->known = named;
            search->match = KNOWN_ALIKE;
            return;
        }
        search->match = KNOWN_OTHERWISE;
    }
    for (at = 0; at < own.definition_count; at++) {
        search_local_types(own.definitions[at], depth + 1, search);
    }
}

/** The local description defining `name` and equal to `received`, among every local description. */
typedef struct known_definition {
    const description_t *received;
    const description_t *known;
    local_match match;
} known_definition;

static void search_local_definitions(const description_t *local, unsigned depth, known_definition *search) {
    description_t own;
    size_t at;
    int equal = 0;
    if (local == NULL || depth > WEIVEL_STANDARD_DESCRIPTION_DEPTH_LIMIT || search->match == KNOWN_ALIKE) {
        return;
    }
    weivel_standard_sized_read(&own, sizeof own, local);
    if (strcmp(own.definition, search->received->definition) == 0) {
        if (weivel_standard_wire_descriptions_equal(search->received, local, &equal) == WEIVEL_STATUS_OK && equal) {
            search->known = local;
            search->match = KNOWN_ALIKE;
            return;
        }
        search->match = KNOWN_OTHERWISE;
    }
    for (at = 0; at < own.definition_count; at++) {
        search_local_definitions(own.definitions[at], depth + 1, search);
    }
}

/** 1 when a local description defines a definition named `name`. */
static int defines_locally(const description_t *local, const char *name, unsigned depth) {
    description_t own;
    size_t at;
    if (local == NULL || depth > WEIVEL_STANDARD_DESCRIPTION_DEPTH_LIMIT) {
        return 0;
    }
    weivel_standard_sized_read(&own, sizeof own, local);
    if (strcmp(own.definition, name) == 0) {
        return 1;
    }
    for (at = 0; at < own.definition_count; at++) {
        if (defines_locally(own.definitions[at], name, depth + 1)) {
            return 1;
        }
    }
    return 0;
}

static size_t round_up(size_t value, size_t alignment) {
    return alignment <= 1 ? value : (value + alignment - 1) / alignment * alignment;
}

typedef struct laying_out {
    wire_reader *reader;
    type_t *types;
    size_t type_count;
    const description_t *description;
    layout_scratch scratch;
    const weivel_standard_field_path *path;
} laying_out;

/** Marks: 0 not laid out, 1 being laid out, 2 laid out. Kept one byte per struct in the scratch. */
#define NOT_LAID_OUT 0u
#define LAYING_OUT 1u
#define LAID_OUT 2u

/** The alignment of a member of a kind held by value but a struct. */
static size_t kind_alignment(uint32_t kind) {
    switch (kind) {
    case WEIVEL_STANDARD_DESCRIBED_U32:
        return offsetof(aligned_u32, value);
    case WEIVEL_STANDARD_DESCRIBED_U64:
    case WEIVEL_STANDARD_DESCRIBED_I64:
        return offsetof(aligned_u64, value);
    case WEIVEL_STANDARD_DESCRIBED_F64:
        return offsetof(aligned_double, value);
    case WEIVEL_STANDARD_DESCRIBED_SIZE:
        return offsetof(aligned_size, value);
    case WEIVEL_STANDARD_DESCRIBED_VALUE:
        return offsetof(aligned_value, value);
    default:
        return offsetof(aligned_pointer, value);
    }
}

static int lay_out_type(laying_out *state, size_t at);

static int kind_layout(laying_out *state, const member_t *member, size_t *size, size_t *alignment) {
    size_t held = 0;
    *alignment = kind_alignment(member->kind);
    switch (member->kind) {
    case WEIVEL_STANDARD_DESCRIBED_U32:
        *size = sizeof(uint32_t);
        return 1;
    case WEIVEL_STANDARD_DESCRIBED_U64:
    case WEIVEL_STANDARD_DESCRIBED_I64:
        *size = sizeof(uint64_t);
        return 1;
    case WEIVEL_STANDARD_DESCRIBED_F64:
        *size = sizeof(double);
        return 1;
    case WEIVEL_STANDARD_DESCRIBED_SIZE:
        *size = sizeof(size_t);
        return 1;
    case WEIVEL_STANDARD_DESCRIBED_VALUE:
        *size = sizeof(weivel_standard_value);
        return 1;
    case WEIVEL_STANDARD_DESCRIBED_STRUCT:
        if (type_named(state->description, member->type, &held) == NULL) {
            *size = 0;
            *alignment = 1;
            return 1;
        }
        if (!lay_out_type(state, held)) {
            return 0;
        }
        *size = state->types[held].size;
        *alignment = state->scratch.alignments[held];
        return 1;
    default:
        *size = sizeof(void *);
        return 1;
    }
}

static int fail_layout(laying_out *state, const char *reason) {
    return weivel_standard_wire_fail(&state->reader->failure, state->path, reason);
}

static int is_definition_struct(const laying_out *state, size_t at) {
    return state->description->definition != NULL &&
           strcmp(state->types[at].name, state->description->definition) == 0;
}

/** Places the definition's function pointers after its members, in operation order. */
static size_t place_operations(laying_out *state, size_t end, size_t *alignment) {
    size_t pointer_alignment = offsetof(aligned_function, value);
    size_t at;
    operation_t *operations = (operation_t *)(void *)state->description->operations;
    *alignment = pointer_alignment > *alignment ? pointer_alignment : *alignment;
    for (at = 0; at < state->description->operation_count; at++) {
        end = round_up(end, pointer_alignment);
        operations[at].offset = end;
        end += sizeof(void (*)(void));
    }
    return end;
}

/** Lays the struct out by this platform's C rules: members in order, each at its alignment. */
static int lay_out_naturally(laying_out *state, size_t at) {
    type_t *type = &state->types[at];
    member_t *members = (member_t *)(void *)type->members;
    size_t end = 0;
    size_t alignment = 1;
    size_t member;
    if (type->member_count == 0) {
        return fail_layout(state, "a received struct holds no member");
    }
    for (member = 0; member < type->member_count; member++) {
        size_t size = 0;
        size_t member_alignment = 1;
        if (!kind_layout(state, &members[member], &size, &member_alignment)) {
            return 0;
        }
        end = round_up(end, member_alignment);
        members[member].offset = end;
        members[member].size = size;
        end += size;
        alignment = member_alignment > alignment ? member_alignment : alignment;
        if (end > LAID_OUT_STRUCT_LIMIT) {
            return fail_layout(state, "a received struct lays out larger than the wire allows");
        }
    }
    if (is_definition_struct(state, at)) {
        end = place_operations(state, end, &alignment);
    }
    type->size = round_up(end, alignment);
    type->first_shape = type->size;
    state->scratch.alignments[at] = alignment;
    return 1;
}

/** The alignment of a local struct: its members' greatest, a struct held by value counted by its own. */
static size_t local_alignment(const description_t *local, const type_t *type, unsigned depth) {
    size_t alignment = 1;
    size_t member;
    for (member = 0; member < type->member_count && depth <= WEIVEL_STANDARD_WIRE_DESCRIPTION_TYPE_LIMIT;
         member++) {
        const member_t *held = &type->members[member];
        size_t member_alignment = kind_alignment(held->kind);
        if (held->kind == WEIVEL_STANDARD_DESCRIBED_STRUCT) {
            const type_t *inner = type_named(local, held->type, NULL);
            member_alignment = inner == NULL ? 1 : local_alignment(local, inner, depth + 1);
        }
        alignment = member_alignment > alignment ? member_alignment : alignment;
    }
    return alignment;
}

/** Takes a local struct's layout for a received one of its form, or refuses one named alike of another form. */
static int lay_out_as_known(laying_out *state, size_t at, const description_t *local, const type_t *known) {
    type_t *type = &state->types[at];
    member_t *members = (member_t *)(void *)type->members;
    size_t member;
    for (member = 0; member < type->member_count; member++) {
        members[member].offset = known->members[member].offset;
        members[member].size = known->members[member].size;
    }
    type->size = known->size;
    type->first_shape = known->first_shape;
    state->scratch.alignments[at] = local_alignment(local, known, 0);
    return 1;
}

static int lay_out_type(laying_out *state, size_t at) {
    const description_t *local = state->reader->contract == NULL ? NULL : state->reader->contract->description;
    known_struct search;
    if (state->scratch.marks[at] == LAID_OUT) {
        return 1;
    }
    if (state->scratch.marks[at] == LAYING_OUT) {
        return fail_layout(state, "a received struct holds itself by value");
    }
    state->scratch.marks[at] = LAYING_OUT;
    memset(&search, 0, sizeof search);
    search.received = state->description;
    search.at = at;
    search_local_types(local, 0, &search);
    if (is_definition_struct(state, at)) {
        if (search.match != NOT_KNOWN && !defines_locally(local, state->types[at].name, 0)) {
            return fail_layout(state, "a received definition's struct is named like a struct this program knows");
        }
        search.match = NOT_KNOWN;
    }
    if (search.match == KNOWN_OTHERWISE) {
        return fail_layout(state, "a received struct is named like one this program knows and has another form");
    }
    if (search.match == KNOWN_ALIKE ? !lay_out_as_known(state, at, &search.owner, search.known)
                                    : !lay_out_naturally(state, at)) {
        return 0;
    }
    state->scratch.marks[at] = LAID_OUT;
    return 1;
}

/**
 * The description to use for one received and laid out: the local one defining the same definition when there is
 * one, which it must equal, else itself.
 */
static int settle(laying_out *state, const description_t *received, const description_t **made) {
    const description_t *local = state->reader->contract == NULL ? NULL : state->reader->contract->description;
    known_definition search;
    if (weivel_standard_description_check(received, NULL) != WEIVEL_STATUS_OK) {
        return fail_layout(state, "a received description fails its check once laid out");
    }
    search.received = received;
    search.known = NULL;
    search.match = NOT_KNOWN;
    search_local_definitions(local, 0, &search);
    if (search.match == KNOWN_OTHERWISE) {
        return fail_layout(state, "a received description defines a definition this program knows, differently");
    }
    *made = search.match == KNOWN_ALIKE ? search.known : received;
    return 1;
}

int weivel_standard_wire_lay_out(wire_reader *reader, description_t *description, unsigned char *marks,
                                 size_t *alignments, const description_t **made,
                                 const weivel_standard_field_path *path) {
    laying_out state;
    size_t at;
    state.reader = reader;
    state.types = (type_t *)(void *)description->types;
    state.type_count = description->type_count;
    state.description = description;
    state.scratch.marks = marks;
    state.scratch.alignments = alignments;
    state.path = path;
    memset(marks, 0, description->type_count == 0 ? 1 : description->type_count);
    for (at = 0; at < description->type_count; at++) {
        if (!lay_out_type(&state, at)) {
            return 0;
        }
    }
    return settle(&state, description, made);
}
