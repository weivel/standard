#include "natural_layout.h"

#include "described_paths.h"

#include "weivel/value.h"

#include <string.h>

/** The largest struct a description may lay out, far past any a definition holds, so sizes never overflow. */
#define LAID_OUT_STRUCT_LIMIT ((size_t)1024u * 1024u)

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

typedef struct kind_layout {
    size_t size;
    size_t alignment;
} kind_layout;

static size_t round_up(size_t value, size_t alignment) {
    return alignment <= 1 ? value : (value + alignment - 1) / alignment * alignment;
}

static size_t greater(size_t one, size_t other) {
    return one > other ? one : other;
}

size_t weivel_standard_kind_alignment(uint32_t kind) {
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

static size_t kind_size(uint32_t kind) {
    switch (kind) {
    case WEIVEL_STANDARD_DESCRIBED_U32:
        return sizeof(uint32_t);
    case WEIVEL_STANDARD_DESCRIBED_U64:
    case WEIVEL_STANDARD_DESCRIBED_I64:
        return sizeof(uint64_t);
    case WEIVEL_STANDARD_DESCRIBED_F64:
        return sizeof(double);
    case WEIVEL_STANDARD_DESCRIBED_SIZE:
        return sizeof(size_t);
    case WEIVEL_STANDARD_DESCRIBED_VALUE:
        return sizeof(weivel_standard_value);
    default:
        return sizeof(void *);
    }
}

/** A struct held by value that the description does not hold takes no room, and the check refuses its name later. */
static int lay_out_held_struct(natural_layout *layout, const char *name, kind_layout *held) {
    const weivel_standard_described_type *type = described_type_named(layout->description, name);
    size_t at;
    held->size = 0;
    held->alignment = 1;
    if (type == NULL) {
        return 1;
    }
    at = (size_t)(type - layout->description->types);
    if (!layout->lay_out_held(layout->context, at)) {
        return 0;
    }
    held->size = type->size;
    held->alignment = layout->alignments[at];
    return 1;
}

static int lay_out_member(natural_layout *layout, const weivel_standard_described_member *member, kind_layout *held) {
    if (member->kind == WEIVEL_STANDARD_DESCRIBED_STRUCT) {
        return lay_out_held_struct(layout, member->type, held);
    }
    held->size = kind_size(member->kind);
    held->alignment = weivel_standard_kind_alignment(member->kind);
    return 1;
}

int weivel_standard_is_definition_struct(const weivel_standard_description *description, size_t at) {
    return description->definition != NULL && strcmp(description->types[at].name, description->definition) == 0;
}

/** Places the definition's function pointers after its members, in operation order. */
static size_t place_operations(natural_layout *layout, size_t end) {
    weivel_standard_described_operation *operations =
        (weivel_standard_described_operation *)(void *)layout->description->operations;
    size_t at;
    for (at = 0; at < layout->description->operation_count; at++) {
        end = round_up(end, offsetof(aligned_function, value));
        operations[at].offset = end;
        end += sizeof(void (*)(void));
    }
    return end;
}

static int refuse(natural_layout *layout, const char *why) {
    layout->refused = why;
    return 0;
}

int weivel_standard_lay_out_naturally(natural_layout *layout, size_t at) {
    weivel_standard_described_type *type =
        (weivel_standard_described_type *)(void *)layout->description->types + at;
    weivel_standard_described_member *members = (weivel_standard_described_member *)(void *)type->members;
    size_t end = 0;
    size_t alignment = 1;
    size_t member;
    if (type->member_count == 0) {
        return refuse(layout, "a struct holds no member");
    }
    for (member = 0; member < type->member_count; member++) {
        kind_layout held;
        if (!lay_out_member(layout, &members[member], &held)) {
            return 0;
        }
        end = round_up(end, held.alignment);
        members[member].offset = end;
        members[member].size = held.size;
        end += held.size;
        alignment = greater(held.alignment, alignment);
        if (end > LAID_OUT_STRUCT_LIMIT) {
            return refuse(layout, "a struct lays out larger than 1 MiB");
        }
    }
    if (weivel_standard_is_definition_struct(layout->description, at)) {
        end = place_operations(layout, end);
        alignment = greater(offsetof(aligned_function, value), alignment);
    }
    type->size = round_up(end, alignment);
    layout->alignments[at] = alignment;
    return 1;
}
