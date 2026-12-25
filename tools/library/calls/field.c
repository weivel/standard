#include "field.h"

#include <string.h>

#include "weivel/value.h"

#define GUARD_BYTES 32u
#define GUARD 0xA5

typedef weivel_standard_description description_t;
typedef weivel_standard_described_type type_t;

const type_t *type_named(const description_t *description, const char *name) {
    size_t at;
    for (at = 0; name != NULL && at < description->type_count; at++) {
        if (strcmp(description->types[at].name, name) == 0) {
            return &description->types[at];
        }
    }
    return NULL;
}

const description_t *nested_named(const description_t *description, const char *name) {
    size_t at;
    for (at = 0; name != NULL && at < description->definition_count; at++) {
        if (strcmp(description->definitions[at]->definition, name) == 0) {
            return description->definitions[at];
        }
    }
    return NULL;
}

static int is_reference(const weivel_standard_described_member *member) {
    return member->kind == WEIVEL_STANDARD_DESCRIBED_HANDLE || member->kind == WEIVEL_STANDARD_DESCRIBED_DEFINITION;
}

/** Whether a member of the type at `at` is a reference, or a struct marked as leading to one. */
static int leads_by_a_member(const description_t *description, const unsigned char *marks, size_t at) {
    const type_t *type = &description->types[at];
    size_t member;
    for (member = 0; member < type->member_count; member++) {
        const type_t *held = type_named(description, type->members[member].type);
        if (is_reference(&type->members[member]) || (held != NULL && marks[held - description->types])) {
            return 1;
        }
    }
    return 0;
}

int type_leads_to_a_reference(arena *from, const description_t *description, const char *name) {
    unsigned char *marks = arena_take(from, description->type_count, 1);
    int has_marked = marks != NULL;
    size_t at;
    while (has_marked) {
        has_marked = 0;
        for (at = 0; at < description->type_count; at++) {
            if (!marks[at] && leads_by_a_member(description, marks, at)) {
                marks[at] = 1;
                has_marked = 1;
            }
        }
    }
    return marks != NULL && marks[type_named(description, name) - description->types];
}

size_t operation_named(const description_t *description, const char *name) {
    size_t at = 0;
    while (at < description->operation_count && (name == NULL || strcmp(description->operations[at].name, name) != 0)) {
        at++;
    }
    return at;
}

size_t element_size(const description_t *description, uint32_t element, const char *type) {
    switch (element) {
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
    case WEIVEL_STANDARD_DESCRIBED_STRUCT:
        return type_named(description, type)->size;
    default:
        return sizeof(void *);
    }
}

/* Structs as a caller holds them. */

int struct_is_sized(const type_t *type) {
    return type->member_count > 0 && type->members[0].kind == WEIVEL_STANDARD_DESCRIBED_U32 &&
           strcmp(type->members[0].name, "size") == 0;
}

size_t struct_held(const type_t *type, caller_age age) {
    if (!struct_is_sized(type) || age == CALLER_TODAY) {
        return type->size;
    }
    return age == CALLER_OLDER ? type->first_shape : type->size + NEWER_BYTES;
}

void *struct_empty(arena *from, const type_t *type, caller_age age) {
    size_t held = struct_held(type, age);
    unsigned char *base = arena_take(from, 1, type->size + NEWER_BYTES + GUARD_BYTES);
    uint32_t size = (uint32_t)held;
    if (base != NULL) {
        memset(base + held, GUARD, type->size + NEWER_BYTES + GUARD_BYTES - held);
        if (struct_is_sized(type)) {
            memcpy(base, &size, sizeof size);
        }
    }
    return base;
}

static int holds_only(const unsigned char *bytes, size_t length, unsigned char wanted) {
    size_t at;
    for (at = 0; at < length; at++) {
        if (bytes[at] != wanted) {
            return 0;
        }
    }
    return 1;
}

int struct_is_kept_within(const type_t *type, const void *base, caller_age age) {
    size_t held = struct_held(type, age);
    const unsigned char *bytes = base;
    return holds_only(bytes + held, type->size + NEWER_BYTES + GUARD_BYTES - held, GUARD) &&
           (held <= type->size || holds_only(bytes + type->size, held - type->size, 0));
}

int struct_is_empty(const type_t *type, const void *base, caller_age age) {
    size_t held = struct_held(type, age);
    const unsigned char *bytes = base;
    size_t at = (size_t)struct_is_sized(type);
    uint32_t size;
    memcpy(&size, base, sizeof size);
    if (at == 1 && size != held) {
        return 0;
    }
    for (; at < type->member_count; at++) {
        const weivel_standard_described_member *member = &type->members[at];
        if (member->offset + member->size <= held && !holds_only(bytes + member->offset, member->size, 0)) {
            return 0;
        }
    }
    return 1;
}

/* Fields. */

int fields_of_struct(arena *from, const description_t *description, const type_t *type, void *base, caller_age age,
                     field_list *fields) {
    size_t at;
    fields->description = description;
    fields->count = type->member_count;
    fields->fields = arena_take(from, type->member_count, sizeof *fields->fields);
    for (at = 0; fields->fields != NULL && at < type->member_count; at++) {
        const weivel_standard_described_member *member = &type->members[at];
        field *made = &fields->fields[at];
        made->name = member->name;
        made->kind = member->kind;
        made->element = member->element;
        made->type = member->type;
        made->count = member->count;
        made->release = member->release;
        made->place = (unsigned char *)base + member->offset;
        made->is_past = member->offset + member->size > struct_held(type, age);
    }
    return fields->fields != NULL;
}

int fields_of_parameters(arena *from, const description_t *description,
                         const weivel_standard_described_operation *operation, void **places, field_list *fields) {
    size_t at;
    fields->description = description;
    fields->count = operation->parameter_count - 1;
    fields->fields = arena_take(from, fields->count, sizeof *fields->fields);
    for (at = 0; fields->fields != NULL && at < fields->count; at++) {
        const weivel_standard_described_parameter *parameter = &operation->parameters[at + 1];
        field *made = &fields->fields[at];
        made->name = parameter->name;
        made->kind = parameter->kind;
        made->element = parameter->element;
        made->role = parameter->role;
        made->type = parameter->type;
        made->count = parameter->count;
        made->release = parameter->release;
        made->place = places[at];
    }
    return fields->fields != NULL;
}

field field_of_element(const field *holder, void *place) {
    field element = {holder->name, holder->element, 0, 0, holder->type, NULL, NULL, place, NULL, 0};
    return element;
}

const field *field_named(const field_list *fields, const char *name) {
    size_t at;
    for (at = 0; at < fields->count; at++) {
        if (strcmp(fields->fields[at].name, name) == 0) {
            return &fields->fields[at];
        }
    }
    return NULL;
}

int field_is_count(const field_list *fields, const field *asked) {
    size_t at;
    for (at = 0; at < fields->count; at++) {
        if (fields->fields[at].count != NULL && strcmp(fields->fields[at].count, asked->name) == 0) {
            return 1;
        }
    }
    return 0;
}

int field_is_hidden(const field_list *fields, const field *asked) {
    return asked->kind == WEIVEL_STANDARD_DESCRIBED_CONTEXT || asked->kind == WEIVEL_STANDARD_DESCRIBED_STORAGE ||
           (asked == fields->fields && asked->role == 0 && asked->kind == WEIVEL_STANDARD_DESCRIBED_U32 &&
            strcmp(asked->name, "size") == 0);
}

size_t field_count_of(const field_list *fields, const field *counted) {
    const field *count = field_named(fields, counted->count);
    size_t items = 0;
    if (count != NULL) {
        memcpy(&items, count->place, sizeof items);
    }
    return items;
}
