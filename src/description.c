#include "weivel/description.h"

#include "weivel/value.h"

#include "allocation.h"
#include "definition_reach.h"
#include "described_paths.h"
#include "description_faults.h"
#include "report.h"
#include "sized.h"

#include <string.h>

typedef weivel_standard_field_path field_path;
typedef weivel_standard_described_member described_member;
typedef weivel_standard_described_type described_type;
typedef weivel_standard_described_enum described_enum;
typedef weivel_standard_described_operation described_operation;
typedef weivel_standard_described_parameter described_parameter;

#define DESCRIPTION_FIRST_SHAPE (offsetof(weivel_standard_description, operation_count) + sizeof(size_t))

/**
 * `root` is where the description checked lies in the one the caller passed, NULL for that one itself; `given` is the
 * pointer it was reached by and `enclosing` the check of the description holding it, NULL at the top.
 */
typedef struct checking {
    const weivel_standard_description *description;
    description_finding *finding;
    weivel_status status;
    const weivel_standard_field_path *root;
    unsigned depth;
    const weivel_standard_description *given;
    const struct checking *enclosing;
} checking;

/**
 * What a member and a parameter share: the fields that refer to something else of the description. `count_kind`
 * answers the kind of the sibling a count names, NONE when there is none.
 */
typedef struct reference {
    uint32_t kind;
    uint32_t element;
    const char *type;
    const char *count;
    const char *release;
    uint32_t (*count_kind)(const void *siblings, const char *name);
    const void *siblings;
} reference;

/** Always 0. */
static int refuse(checking *state, description_fault fault, const field_path *path) {
    state->status = WEIVEL_STATUS_MALFORMED;
    if (state->finding != NULL) {
        state->finding->fault = fault;
        state->finding->path = weivel_standard_path_text(path);
        if (state->finding->path == NULL) {
            state->status = WEIVEL_STATUS_OUT_OF_MEMORY;
        }
    }
    return 0;
}

static int require_named(checking *state, const char *text, const field_path *parent, const char *key,
                         description_fault missing) {
    field_path path = {parent, key, 0};
    return text != NULL || refuse(state, missing, &path);
}

static int require_text(checking *state, const char *text, const field_path *parent, const char *key) {
    return require_named(state, text, parent, key, FAULT_NAME_MISSING);
}

static int require_type(checking *state, const reference *slot, const field_path *parent) {
    return require_named(state, slot->type, parent, "type", FAULT_TYPE_MISSING);
}

static int require_array(checking *state, const void *items, size_t count, const field_path *parent,
                         const char *key) {
    field_path path = {parent, key, 0};
    return items != NULL || count == 0 ||
           refuse(state, FAULT_LIST_MISSING, &path);
}

/** A longer list is sorted to find a name listed twice, and only one that has it is compared pair by pair. */
#define COMPARED_ONE_BY_ONE 32u

static int refuse_memory(checking *state) {
    state->status = WEIVEL_STATUS_OUT_OF_MEMORY;
    return 0;
}

/**
 * Whether no two of `count` items, `stride` bytes apart, share a name, refusing the later one at its name.
 *
 * @implNote Reads each name as the item's first member, which every described element begins with.
 */
static int names_once(checking *state, const void *items, size_t stride, size_t count, const field_path *parent,
                      const char *key) {
    field_path list = {parent, key, 0};
    const char *bytes = items;
    size_t at;
    size_t before;
    if (count > COMPARED_ONE_BY_ONE) {
        named_index index = {NULL, 0, 0};
        int is_twice;
        if (!named_index_make(&index, items, stride, count)) {
            return refuse_memory(state);
        }
        is_twice = named_index_holds_twice(&index);
        named_index_release(&index);
        if (!is_twice) {
            return 1;
        }
    }
    for (at = 1; at < count; at++) {
        const char *name = *(const char *const *)(const void *)(bytes + at * stride);
        for (before = 0; before < at; before++) {
            if (strcmp(*(const char *const *)(const void *)(bytes + before * stride), name) == 0) {
                field_path item = {&list, NULL, at};
                field_path path = {&item, "name", 0};
                return refuse(state, FAULT_NAME_REPEATED, &path);
            }
        }
    }
    return 1;
}

static int names_members(checking *state, const described_type *type, const field_path *parent) {
    field_path members = {parent, "members", 0};
    size_t at;
    if (!require_text(state, type->name, parent, "name") ||
        !require_array(state, type->members, type->member_count, parent, "members")) {
        return 0;
    }
    for (at = 0; at < type->member_count; at++) {
        field_path item = {&members, NULL, at};
        if (!require_text(state, type->members[at].name, &item, "name")) {
            return 0;
        }
    }
    return names_once(state, type->members, sizeof *type->members, type->member_count, parent, "members");
}

static int names_entries(checking *state, const described_enum *enumeration, const field_path *parent) {
    field_path entries = {parent, "entries", 0};
    size_t at;
    if (!require_text(state, enumeration->name, parent, "name") ||
        !require_array(state, enumeration->entries, enumeration->entry_count, parent, "entries")) {
        return 0;
    }
    for (at = 0; at < enumeration->entry_count; at++) {
        field_path item = {&entries, NULL, at};
        if (!require_text(state, enumeration->entries[at].name, &item, "name")) {
            return 0;
        }
    }
    return names_once(state, enumeration->entries, sizeof *enumeration->entries, enumeration->entry_count, parent,
                      "entries");
}

static int names_parameters(checking *state, const described_operation *operation, const field_path *parent) {
    field_path parameters = {parent, "parameters", 0};
    size_t at;
    if (!require_text(state, operation->name, parent, "name") ||
        !require_array(state, operation->parameters, operation->parameter_count, parent, "parameters")) {
        return 0;
    }
    for (at = 0; at < operation->parameter_count; at++) {
        field_path item = {&parameters, NULL, at};
        if (!require_text(state, operation->parameters[at].name, &item, "name")) {
            return 0;
        }
    }
    return names_once(state, operation->parameters, sizeof *operation->parameters, operation->parameter_count,
                      parent, "parameters");
}

/** A list of operation names, `blocking` or `borrowing`: set, each name set and listed once. */
static int names_operations_once(checking *state, const char *const *names, size_t count, const char *key) {
    field_path list = {state->root, key, 0};
    size_t at;
    size_t before;
    if (!require_array(state, names, count, state->root, key)) {
        return 0;
    }
    for (at = 0; at < count; at++) {
        field_path item = {&list, NULL, at};
        if (names[at] == NULL) {
            return refuse(state, FAULT_OPERATION_NAME_MISSING, &item);
        }
        for (before = 0; before < at; before++) {
            if (strcmp(names[before], names[at]) == 0) {
                return refuse(state, FAULT_OPERATION_LISTED_TWICE, &item);
            }
        }
    }
    return 1;
}

static int names_blocking(checking *state, const weivel_standard_description *description) {
    return names_operations_once(state, description->blocking, description->blocking_count, "blocking") &&
           names_operations_once(state, description->borrowing, description->borrowing_count, "borrowing");
}

/** A nested description read up to the size it declares, or 0, refused, when it is NULL or below its first shape. */
static int reads_nested(checking *state, const weivel_standard_description *nested, const field_path *path,
                        weivel_standard_description *own) {
    field_path size = {path, "size", 0};
    if (nested == NULL) {
        return refuse(state, FAULT_NESTED_MISSING, path);
    }
    if (nested->size < DESCRIPTION_FIRST_SHAPE) {
        return refuse(state, FAULT_NESTED_TOO_SMALL, &size);
    }
    weivel_standard_sized_read(own, sizeof *own, nested);
    return 1;
}

/** Every nested description is set and names its definition, no two the same, so a DEFINITION finds one by name. */
static int names_definitions(checking *state, const weivel_standard_description *description) {
    field_path list = {state->root, "definitions", 0};
    weivel_standard_description own;
    weivel_standard_description other;
    size_t at;
    size_t before;
    if (!require_array(state, description->definitions, description->definition_count, state->root,
                       "definitions")) {
        return 0;
    }
    for (at = 0; at < description->definition_count; at++) {
        field_path item = {&list, NULL, at};
        field_path name = {&item, "definition", 0};
        if (!reads_nested(state, description->definitions[at], &item, &own) ||
            !require_text(state, own.definition, &item, "definition")) {
            return 0;
        }
        for (before = 0; before < at; before++) {
            weivel_standard_sized_read(&other, sizeof other, description->definitions[before]);
            if (strcmp(other.definition, own.definition) == 0) {
                return refuse(state, FAULT_NESTED_REPEATED, &name);
            }
        }
    }
    return 1;
}

/** Every name and array the description requires is set, so every later lookup may compare names. */
static int names_everything(checking *state, const weivel_standard_description *description) {
    field_path types = {state->root, "types", 0};
    field_path enums = {state->root, "enums", 0};
    field_path operations = {state->root, "operations", 0};
    size_t at;
    if (!require_text(state, description->definition, state->root, "definition") ||
        !require_array(state, description->types, description->type_count, state->root, "types") ||
        !require_array(state, description->enums, description->enum_count, state->root, "enums") ||
        !require_array(state, description->operations, description->operation_count, state->root, "operations")) {
        return 0;
    }
    for (at = 0; at < description->type_count; at++) {
        field_path item = {&types, NULL, at};
        if (!names_members(state, &description->types[at], &item)) {
            return 0;
        }
    }
    for (at = 0; at < description->enum_count; at++) {
        field_path item = {&enums, NULL, at};
        if (!names_entries(state, &description->enums[at], &item)) {
            return 0;
        }
    }
    for (at = 0; at < description->operation_count; at++) {
        field_path item = {&operations, NULL, at};
        if (!names_parameters(state, &description->operations[at], &item)) {
            return 0;
        }
    }
    return names_once(state, description->types, sizeof *description->types, description->type_count, state->root,
                      "types") &&
           names_once(state, description->enums, sizeof *description->enums, description->enum_count, state->root,
                      "enums") &&
           names_once(state, description->operations, sizeof *description->operations, description->operation_count,
                      state->root, "operations") &&
           names_blocking(state, description) && names_definitions(state, description);
}

static const described_type *type_named(const weivel_standard_description *description, const char *name) {
    size_t at;
    for (at = 0; at < description->type_count; at++) {
        if (strcmp(description->types[at].name, name) == 0) {
            return &description->types[at];
        }
    }
    return NULL;
}

static const described_enum *enum_named(const weivel_standard_description *description, const char *name) {
    size_t at;
    for (at = 0; at < description->enum_count; at++) {
        if (strcmp(description->enums[at].name, name) == 0) {
            return &description->enums[at];
        }
    }
    return NULL;
}

static const described_operation *operation_named(const weivel_standard_description *description,
                                                  const char *name) {
    size_t at;
    for (at = 0; at < description->operation_count; at++) {
        if (strcmp(description->operations[at].name, name) == 0) {
            return &description->operations[at];
        }
    }
    return NULL;
}

static int defines_a_nested(const weivel_standard_description *description, const char *name) {
    weivel_standard_description own;
    size_t at;
    for (at = 0; at < description->definition_count; at++) {
        weivel_standard_sized_read(&own, sizeof own, description->definitions[at]);
        if (strcmp(own.definition, name) == 0) {
            return 1;
        }
    }
    return 0;
}

static uint32_t member_kind(const void *siblings, const char *name) {
    const described_type *type = siblings;
    size_t at;
    for (at = 0; at < type->member_count; at++) {
        if (strcmp(type->members[at].name, name) == 0) {
            return type->members[at].kind;
        }
    }
    return WEIVEL_STANDARD_DESCRIBED_NONE;
}

static uint32_t parameter_kind(const void *siblings, const char *name) {
    const described_operation *operation = siblings;
    size_t at;
    for (at = 0; at < operation->parameter_count; at++) {
        if (strcmp(operation->parameters[at].name, name) == 0) {
            return operation->parameters[at].kind;
        }
    }
    return WEIVEL_STANDARD_DESCRIBED_NONE;
}

static int is_published_kind(uint32_t kind) {
    return kind > WEIVEL_STANDARD_DESCRIBED_NONE && kind <= WEIVEL_STANDARD_DESCRIBED_LAST;
}

static int is_counted(uint32_t kind) {
    return kind == WEIVEL_STANDARD_DESCRIBED_TEXTS || kind == WEIVEL_STANDARD_DESCRIBED_BYTES ||
           kind == WEIVEL_STANDARD_DESCRIBED_ARRAY;
}

/** What a POINTER may point at: one struct or one value node. */
static int is_pointer_element(uint32_t element) {
    return element == WEIVEL_STANDARD_DESCRIBED_STRUCT || element == WEIVEL_STANDARD_DESCRIBED_VALUE;
}

/** What an ARRAY may hold: a scalar, a struct or a value node; an array of texts is TEXTS alone. */
static int is_array_element(uint32_t element) {
    return (element >= WEIVEL_STANDARD_DESCRIBED_U32 && element <= WEIVEL_STANDARD_DESCRIBED_SIZE) ||
           is_pointer_element(element);
}

static int names_a_struct(const reference *slot) {
    return slot->kind == WEIVEL_STANDARD_DESCRIBED_STRUCT ||
           ((slot->kind == WEIVEL_STANDARD_DESCRIBED_POINTER || slot->kind == WEIVEL_STANDARD_DESCRIBED_ARRAY) &&
            slot->element == WEIVEL_STANDARD_DESCRIBED_STRUCT);
}

static int check_kind(checking *state, const reference *slot, const field_path *parent) {
    field_path kind = {parent, "kind", 0};
    field_path element = {parent, "element", 0};
    if (!is_published_kind(slot->kind)) {
        return refuse(state, FAULT_KIND_UNKNOWN, &kind);
    }
    if (slot->kind == WEIVEL_STANDARD_DESCRIBED_POINTER && !is_pointer_element(slot->element)) {
        return refuse(state, FAULT_POINTER_ELEMENT, &element);
    }
    if (slot->kind == WEIVEL_STANDARD_DESCRIBED_ARRAY && !is_array_element(slot->element)) {
        return refuse(state, FAULT_ARRAY_ELEMENT, &element);
    }
    return 1;
}

/** A DESCRIBED_DEFINITION's `type` names the DESCRIPTION member beside it that describes it. */
static int names_its_description(checking *state, const reference *slot, const field_path *parent) {
    field_path type = {parent, "type", 0};
    uint32_t named;
    if (!require_type(state, slot, parent)) {
        return 0;
    }
    named = slot->count_kind(slot->siblings, slot->type);
    if (named == WEIVEL_STANDARD_DESCRIBED_NONE) {
        return refuse(state, FAULT_DESCRIPTION_NOT_BESIDE, &type);
    }
    return named == WEIVEL_STANDARD_DESCRIBED_DESCRIPTION ||
           refuse(state, FAULT_DESCRIPTION_OF_OTHER_KIND, &type);
}

static int check_type_name(checking *state, const reference *slot, const field_path *parent) {
    field_path type = {parent, "type", 0};
    if (names_a_struct(slot)) {
        if (!require_type(state, slot, parent)) {
            return 0;
        }
        return type_named(state->description, slot->type) != NULL ||
               refuse(state, FAULT_STRUCT_UNKNOWN, &type);
    }
    if (slot->kind == WEIVEL_STANDARD_DESCRIBED_U32 && slot->type != NULL) {
        return enum_named(state->description, slot->type) != NULL ||
               refuse(state, FAULT_ENUM_UNKNOWN, &type);
    }
    if (slot->kind == WEIVEL_STANDARD_DESCRIBED_DEFINITION) {
        if (!require_type(state, slot, parent)) {
            return 0;
        }
        return defines_a_nested(state->description, slot->type) ||
               refuse(state, FAULT_DEFINITION_UNKNOWN, &type);
    }
    if (slot->kind == WEIVEL_STANDARD_DESCRIBED_DESCRIBED_DEFINITION) {
        return names_its_description(state, slot, parent);
    }
    return slot->kind != WEIVEL_STANDARD_DESCRIBED_HANDLE || require_type(state, slot, parent);
}

static int check_count(checking *state, const reference *slot, const field_path *parent) {
    field_path count = {parent, "count", 0};
    uint32_t counting;
    if (!is_counted(slot->kind)) {
        return 1;
    }
    if (!require_named(state, slot->count, parent, "count", FAULT_COUNT_MISSING)) {
        return 0;
    }
    counting = slot->count_kind(slot->siblings, slot->count);
    if (counting == WEIVEL_STANDARD_DESCRIBED_NONE) {
        return refuse(state, FAULT_COUNT_NOT_BESIDE, &count);
    }
    return counting == WEIVEL_STANDARD_DESCRIBED_SIZE ||
           refuse(state, FAULT_COUNT_OF_OTHER_KIND, &count);
}

static int check_release(checking *state, const reference *slot, const field_path *parent) {
    field_path release = {parent, "release", 0};
    if (slot->kind == WEIVEL_STANDARD_DESCRIBED_HANDLE &&
        !require_named(state, slot->release, parent, "release", FAULT_RELEASE_MISSING)) {
        return 0;
    }
    return slot->release == NULL || operation_named(state->description, slot->release) != NULL ||
           refuse(state, FAULT_RELEASE_UNKNOWN, &release);
}

static int check_reference(checking *state, const reference *slot, const field_path *path) {
    return check_kind(state, slot, path) && check_type_name(state, slot, path) && check_count(state, slot, path) &&
           check_release(state, slot, path);
}

/** The size a member of `kind` has in C; 0 for a kind whose size another check has already refused. */
static size_t size_of_kind(const checking *state, const described_member *member) {
    const described_type *type;
    switch (member->kind) {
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
    case WEIVEL_STANDARD_DESCRIBED_STRUCT:
        type = type_named(state->description, member->type);
        return type == NULL ? 0 : type->size;
    case WEIVEL_STANDARD_DESCRIBED_VALUE:
        return sizeof(weivel_standard_value);
    default:
        return sizeof(void *);
    }
}

static int check_member_size(checking *state, const described_member *member, const field_path *parent) {
    field_path size = {parent, "size", 0};
    return member->size == size_of_kind(state, member) ||
           refuse(state, FAULT_MEMBER_SIZE, &size);
}

static int check_member_bounds(checking *state, const described_type *type, const described_member *member,
                               const field_path *parent) {
    field_path offset = {parent, "offset", 0};
    return (member->offset <= type->size && member->size <= type->size - member->offset) ||
           refuse(state, FAULT_MEMBER_PAST_ITS_STRUCT, &offset);
}

static int check_member(checking *state, const described_type *type, const described_member *member,
                        const field_path *path) {
    reference slot = {member->kind, member->element, member->type, member->count, member->release, member_kind, type};
    return check_reference(state, &slot, path) && check_member_size(state, member, path) &&
           check_member_bounds(state, type, member, path);
}

/** A DESCRIPTION describes one definition, so no two DESCRIBED_DEFINITIONs of a struct name the same one. */
static int describes_each_once(checking *state, const described_type *type, const field_path *parent) {
    field_path members = {parent, "members", 0};
    size_t at;
    size_t before;
    for (at = 0; at < type->member_count; at++) {
        const described_member *member = &type->members[at];
        field_path item = {&members, NULL, at};
        field_path named = {&item, "type", 0};
        if (member->kind != WEIVEL_STANDARD_DESCRIBED_DESCRIBED_DEFINITION) {
            continue;
        }
        for (before = 0; before < at; before++) {
            const described_member *earlier = &type->members[before];
            if (earlier->kind == WEIVEL_STANDARD_DESCRIBED_DESCRIBED_DEFINITION &&
                strcmp(earlier->type, member->type) == 0) {
                return refuse(state, FAULT_DESCRIPTION_NAMED_TWICE, &named);
            }
        }
    }
    return 1;
}

static int check_type(checking *state, const described_type *type, const field_path *parent) {
    field_path first_shape = {parent, "first_shape", 0};
    field_path members = {parent, "members", 0};
    size_t at;
    if (type->first_shape > type->size) {
        return refuse(state, FAULT_FIRST_SHAPE_PAST_ITS_STRUCT, &first_shape);
    }
    for (at = 0; at < type->member_count; at++) {
        field_path item = {&members, NULL, at};
        if (!check_member(state, type, &type->members[at], &item)) {
            return 0;
        }
    }
    return describes_each_once(state, type, parent);
}

/** A STRUCT member as large as its struct, the only kind of member a struct holding itself by value can lie on. */
static int fills_its_struct(const described_type *type, const described_member *member) {
    return member->kind == WEIVEL_STANDARD_DESCRIBED_STRUCT && member->size == type->size;
}

/** The member filling `type`, NULL for none; holds_no_second_filler leaves at most one. */
static const described_member *filler_of(const described_type *type) {
    size_t at;
    for (at = 0; at < type->member_count; at++) {
        if (fills_its_struct(type, &type->members[at])) {
            return &type->members[at];
        }
    }
    return NULL;
}

/** No struct is filled by two STRUCT members, which would lie over each other as no C struct's members do. */
static int holds_no_second_filler(checking *state, const weivel_standard_description *description) {
    field_path types = {state->root, "types", 0};
    size_t type_at;
    size_t member_at;
    for (type_at = 0; type_at < description->type_count; type_at++) {
        const described_type *type = &description->types[type_at];
        const described_member *first = filler_of(type);
        field_path item = {&types, NULL, type_at};
        field_path members = {&item, "members", 0};
        for (member_at = 0; first != NULL && member_at < type->member_count; member_at++) {
            field_path member = {&members, NULL, member_at};
            field_path offset = {&member, "offset", 0};
            if (&type->members[member_at] != first && fills_its_struct(type, &type->members[member_at])) {
                return refuse(state, FAULT_SECOND_FILLING_MEMBER, &offset);
            }
        }
    }
    return 1;
}

/**
 * Whether the struct `filler` names, followed through each struct's one filling member, comes back to `holder`.
 *
 * @implNote Sound and complete for a cycle of structs held by value: check_type has made every STRUCT member as
 * large as the struct it names and lie inside its holder, so a struct is never smaller than one it holds, sizes are
 * equal all round a cycle, and every member on the cycle fills its holder; holds_no_second_filler leaves each struct
 * at most one such member, so the walk is a chain. The chain may run into a cycle that misses `holder`, so it stops
 * after the description's type count of steps, each scanning one struct's members: a walk costs at most every
 * member once, and the whole check at most the type count times that.
 */
static int comes_back_to(const weivel_standard_description *description, const described_type *holder,
                         const described_member *filler) {
    const described_type *at = type_named(description, filler->type);
    size_t steps;
    for (steps = 0; at != NULL && steps < description->type_count; steps++) {
        const described_member *next;
        if (at == holder) {
            return 1;
        }
        next = filler_of(at);
        at = next == NULL ? NULL : type_named(description, next->type);
    }
    return 0;
}

/** No struct holds itself by value, directly or through others, which would leave it no finite size. */
static int holds_nothing_inside_itself(checking *state, const weivel_standard_description *description) {
    field_path types = {state->root, "types", 0};
    size_t type_at;
    if (!holds_no_second_filler(state, description)) {
        return 0;
    }
    for (type_at = 0; type_at < description->type_count; type_at++) {
        const described_type *type = &description->types[type_at];
        const described_member *filler = filler_of(type);
        field_path item = {&types, NULL, type_at};
        field_path members = {&item, "members", 0};
        field_path held = {&members, NULL, filler == NULL ? 0 : (size_t)(filler - type->members)};
        field_path named = {&held, "type", 0};
        if (filler != NULL && comes_back_to(description, type, filler)) {
            return refuse(state, FAULT_STRUCT_IN_ITSELF, &named);
        }
    }
    return 1;
}

static int is_published_role(uint32_t role) {
    return role > WEIVEL_STANDARD_DESCRIBED_NO_ROLE && role <= WEIVEL_STANDARD_DESCRIBED_ROLE_LAST;
}

static int is_published_return(uint32_t returns) {
    return returns > WEIVEL_STANDARD_DESCRIBED_NO_RETURN && returns <= WEIVEL_STANDARD_DESCRIBED_RETURN_LAST;
}

static int is_member_only(uint32_t kind) {
    return kind == WEIVEL_STANDARD_DESCRIBED_DESCRIPTION || kind == WEIVEL_STANDARD_DESCRIBED_DESCRIBED_DEFINITION;
}

static int check_parameter(checking *state, const described_operation *operation,
                           const described_parameter *parameter, const field_path *path) {
    field_path role = {path, "role", 0};
    reference slot = {parameter->kind,    parameter->element, parameter->type, parameter->count,
                      parameter->release, parameter_kind,     operation};
    field_path kind = {path, "kind", 0};
    if (is_member_only(parameter->kind)) {
        return refuse(state, FAULT_MEMBER_KIND_ON_PARAMETER, &kind);
    }
    if (!check_reference(state, &slot, path)) {
        return 0;
    }
    if (!is_published_role(parameter->role)) {
        return refuse(state, FAULT_ROLE_UNKNOWN, &role);
    }
    return parameter->kind != WEIVEL_STANDARD_DESCRIBED_VALUE || parameter->role != WEIVEL_STANDARD_DESCRIBED_INPUT ||
           refuse(state, FAULT_VALUE_ON_INPUT, &kind);
}

static int check_operation(checking *state, const described_type *definition, const described_operation *operation,
                           const field_path *parent) {
    field_path returns = {parent, "returns", 0};
    field_path offset = {parent, "offset", 0};
    field_path parameters = {parent, "parameters", 0};
    size_t at;
    if (!is_published_return(operation->returns)) {
        return refuse(state, FAULT_RETURN_UNKNOWN, &returns);
    }
    if (operation->offset > definition->size || sizeof(void (*)(void)) > definition->size - operation->offset) {
        return refuse(state, FAULT_OPERATION_PAST_ITS_DEFINITION, &offset);
    }
    for (at = 0; at < operation->parameter_count; at++) {
        field_path item = {&parameters, NULL, at};
        if (!check_parameter(state, operation, &operation->parameters[at], &item)) {
            return 0;
        }
    }
    return 1;
}

static int is_scalar(uint32_t kind) {
    return kind >= WEIVEL_STANDARD_DESCRIBED_U32 && kind <= WEIVEL_STANDARD_DESCRIBED_SIZE;
}

static int reaches_an_element(uint32_t kind) {
    return kind == WEIVEL_STANDARD_DESCRIBED_POINTER || kind == WEIVEL_STANDARD_DESCRIBED_ARRAY;
}

static int may_name_a_type(const reference *slot) {
    return names_a_struct(slot) || slot->kind == WEIVEL_STANDARD_DESCRIBED_U32 ||
           slot->kind == WEIVEL_STANDARD_DESCRIBED_HANDLE || slot->kind == WEIVEL_STANDARD_DESCRIBED_DEFINITION ||
           slot->kind == WEIVEL_STANDARD_DESCRIBED_DESCRIBED_DEFINITION;
}

static int refuse_unused(checking *state, const field_path *parent, const char *key, description_fault fault) {
    field_path path = {parent, key, 0};
    return refuse(state, fault, &path);
}

/** Every field the header says is NULL, or NONE, for a slot's kind is. `may_release` is whether it may name one. */
static int leaves_unused_fields_empty(checking *state, const reference *slot, int may_release,
                                      const field_path *parent) {
    if (!reaches_an_element(slot->kind) && slot->element != WEIVEL_STANDARD_DESCRIBED_NONE) {
        return refuse_unused(state, parent, "element", FAULT_ELEMENT_UNUSED);
    }
    if (!may_name_a_type(slot) && slot->type != NULL) {
        return refuse_unused(state, parent, "type", FAULT_TYPE_UNUSED);
    }
    if (!is_counted(slot->kind) && slot->count != NULL) {
        return refuse_unused(state, parent, "count", FAULT_COUNT_UNUSED);
    }
    if (slot->kind == WEIVEL_STANDARD_DESCRIBED_DEFINITION && slot->release != NULL) {
        return refuse_unused(state, parent, "release", FAULT_DEFINITION_RELEASED);
    }
    return may_release || slot->release == NULL ||
           refuse_unused(state, parent, "release", FAULT_RELEASE_UNUSED);
}

/** A release named anywhere is one: an operation answering NOTHING, never one answering a status. */
static int names_a_release(checking *state, const char *release, const field_path *parent) {
    field_path path = {parent, "release", 0};
    return release == NULL ||
           operation_named(state->description, release)->returns == WEIVEL_STANDARD_DESCRIBED_NOTHING ||
           refuse(state, FAULT_RELEASE_ANSWERS_STATUS, &path);
}

static int ranges_overlap(size_t first, size_t first_size, size_t second, size_t second_size) {
    return first < second + second_size && second < first + first_size;
}

/** The definition's one context, read from every provider, so it lies where every provider's struct reaches. */
static int places_the_context(checking *state, const described_type *type, int is_definition,
                              const described_member *member, size_t *contexts, const field_path *parent) {
    field_path kind = {parent, "kind", 0};
    field_path offset = {parent, "offset", 0};
    if (member->kind != WEIVEL_STANDARD_DESCRIBED_CONTEXT) {
        return 1;
    }
    if (!is_definition) {
        return refuse(state, FAULT_CONTEXT_OUTSIDE_DEFINITION, &kind);
    }
    if (++*contexts > 1) {
        return refuse(state, FAULT_SECOND_CONTEXT, &kind);
    }
    return member->offset + member->size <= type->first_shape ||
           refuse(state, FAULT_CONTEXT_PAST_FIRST_SHAPE, &offset);
}

/** A definition is size-prefixed: its first member is its `size`, a U32 at offset 0, as weivel_standard_config's is. */
static int begins_with_its_size(checking *state, const described_type *definition, const field_path *members) {
    field_path first = {members, NULL, 0};
    const described_member *member = definition->member_count == 0 ? NULL : &definition->members[0];
    if (member != NULL && strcmp(member->name, "size") == 0 && member->kind == WEIVEL_STANDARD_DESCRIBED_U32 &&
        member->offset == 0) {
        return 1;
    }
    if (member != NULL && strcmp(member->name, "size") == 0 && member->kind != WEIVEL_STANDARD_DESCRIBED_U32) {
        return refuse(state, FAULT_SIZE_OF_OTHER_KIND, &first);
    }
    return refuse(state, FAULT_DEFINITION_WITHOUT_SIZE, member == NULL ? members : &first);
}

static int type_follows_convention(checking *state, const described_type *type, int is_definition,
                                   const field_path *parent) {
    field_path members = {parent, "members", 0};
    size_t contexts = 0;
    size_t at;
    if (is_definition && !begins_with_its_size(state, type, &members)) {
        return 0;
    }
    for (at = 0; at < type->member_count; at++) {
        const described_member *member = &type->members[at];
        field_path item = {&members, NULL, at};
        reference slot = {member->kind, member->element, member->type, member->count, member->release, NULL, NULL};
        if (!leaves_unused_fields_empty(state, &slot, member->kind == WEIVEL_STANDARD_DESCRIBED_HANDLE, &item) ||
            !names_a_release(state, member->release, &item) ||
            !places_the_context(state, type, is_definition, member, &contexts, &item)) {
            return 0;
        }
    }
    return 1;
}

/** No operation shares a name with a data member, or a byte with a member or another operation. */
static int lays_out_the_definition(checking *state, const weivel_standard_description *description,
                                   const described_type *definition) {
    field_path operations = {state->root, "operations", 0};
    const size_t pointer_size = sizeof(void (*)(void));
    size_t at;
    size_t other;
    for (at = 0; at < description->operation_count; at++) {
        const described_operation *operation = &description->operations[at];
        field_path item = {&operations, NULL, at};
        field_path name = {&item, "name", 0};
        field_path offset = {&item, "offset", 0};
        for (other = 0; other < definition->member_count; other++) {
            const described_member *member = &definition->members[other];
            if (strcmp(member->name, operation->name) == 0) {
                return refuse(state, FAULT_OPERATION_NAMED_AS_MEMBER, &name);
            }
            if (ranges_overlap(operation->offset, pointer_size, member->offset, member->size)) {
                return refuse(state, FAULT_OPERATION_OVER_MEMBER, &offset);
            }
        }
        for (other = 0; other < at; other++) {
            if (ranges_overlap(operation->offset, pointer_size, description->operations[other].offset, pointer_size)) {
                return refuse(state, FAULT_OPERATION_OVER_OPERATION, &offset);
            }
        }
    }
    return 1;
}

static int is_input_kind(uint32_t kind) {
    return kind == WEIVEL_STANDARD_DESCRIBED_CONTEXT || is_scalar(kind) || kind == WEIVEL_STANDARD_DESCRIBED_TEXT ||
           is_counted(kind) || kind == WEIVEL_STANDARD_DESCRIBED_POINTER || kind == WEIVEL_STANDARD_DESCRIBED_HANDLE ||
           kind == WEIVEL_STANDARD_DESCRIBED_DEFINITION;
}

static int is_answer_kind(uint32_t kind) {
    return is_scalar(kind) || kind == WEIVEL_STANDARD_DESCRIBED_TEXT || kind == WEIVEL_STANDARD_DESCRIBED_POINTER ||
           kind == WEIVEL_STANDARD_DESCRIBED_VALUE || kind == WEIVEL_STANDARD_DESCRIBED_HANDLE ||
           kind == WEIVEL_STANDARD_DESCRIBED_DEFINITION;
}

/** The kinds each role takes, as weivel/description.h passes each kind as a parameter. */
static int takes_its_kind_in_its_role(checking *state, const described_parameter *parameter,
                                      const field_path *parent) {
    field_path kind = {parent, "kind", 0};
    field_path element = {parent, "element", 0};
    if (parameter->role == WEIVEL_STANDARD_DESCRIBED_INPUT) {
        return is_input_kind(parameter->kind) ||
               refuse(state, FAULT_INPUT_KIND, &kind);
    }
    if (parameter->role == WEIVEL_STANDARD_DESCRIBED_ANSWER) {
        if (!is_answer_kind(parameter->kind)) {
            return refuse(state, FAULT_ANSWER_KIND, &kind);
        }
        return parameter->kind != WEIVEL_STANDARD_DESCRIBED_POINTER ||
               parameter->element == WEIVEL_STANDARD_DESCRIBED_STRUCT ||
               refuse(state, FAULT_ANSWER_POINTER_ELEMENT, &element);
    }
    return (parameter->kind == WEIVEL_STANDARD_DESCRIBED_POINTER &&
            parameter->element == WEIVEL_STANDARD_DESCRIBED_STRUCT) ||
           refuse(state, FAULT_REFUSAL_FORM, &kind);
}

static int may_name_a_release(const described_parameter *parameter) {
    return parameter->kind == WEIVEL_STANDARD_DESCRIBED_HANDLE || parameter->role != WEIVEL_STANDARD_DESCRIBED_INPUT;
}

/** A scalar's or a text's answer is the provider's own value, so no release is handed anything of it. */
static int frees_only_what_owns_storage(checking *state, const described_parameter *parameter,
                                        const field_path *parent) {
    field_path release = {parent, "release", 0};
    int owns_nothing = is_scalar(parameter->kind) || parameter->kind == WEIVEL_STANDARD_DESCRIBED_TEXT;
    return parameter->role != WEIVEL_STANDARD_DESCRIBED_ANSWER || !owns_nothing || parameter->release == NULL ||
           refuse(state, FAULT_RELEASE_OF_NOTHING_OWNED, &release);
}

static int carries_a_text(const described_type *type, const char *name) {
    size_t at;
    for (at = 0; at < type->member_count; at++) {
        if (strcmp(type->members[at].name, name) == 0) {
            return type->members[at].kind == WEIVEL_STANDARD_DESCRIBED_TEXT;
        }
    }
    return 0;
}

static int refuses_with_texts(checking *state, const described_parameter *parameter, const field_path *parent) {
    field_path type_path = {parent, "type", 0};
    const described_type *type;
    if (parameter->role != WEIVEL_STANDARD_DESCRIBED_REFUSAL) {
        return 1;
    }
    type = type_named(state->description, parameter->type);
    if (!carries_a_text(type, "detail")) {
        return refuse(state, FAULT_REFUSAL_WITHOUT_DETAIL, &type_path);
    }
    return carries_a_text(type, "fix") ||
           refuse(state, FAULT_REFUSAL_WITHOUT_FIX, &type_path);
}

static int parameter_follows_convention(checking *state, const described_parameter *parameter, size_t at,
                                        const field_path *parent) {
    field_path kind = {parent, "kind", 0};
    reference slot = {parameter->kind, parameter->element, parameter->type, parameter->count, parameter->release,
                      NULL, NULL};
    if (at > 0 && parameter->kind == WEIVEL_STANDARD_DESCRIBED_CONTEXT) {
        return refuse(state, FAULT_CONTEXT_NOT_FIRST, &kind);
    }
    return takes_its_kind_in_its_role(state, parameter, parent) &&
           leaves_unused_fields_empty(state, &slot, may_name_a_release(parameter), parent) &&
           names_a_release(state, parameter->release, parent) &&
           frees_only_what_owns_storage(state, parameter, parent) && refuses_with_texts(state, parameter, parent);
}

static int takes_the_context_first(checking *state, const described_operation *operation, const field_path *parent) {
    field_path parameters = {parent, "parameters", 0};
    field_path first = {&parameters, NULL, 0};
    field_path kind = {&first, "kind", 0};
    field_path role = {&first, "role", 0};
    if (operation->parameter_count == 0) {
        return refuse(state, FAULT_NO_PARAMETER, &parameters);
    }
    if (operation->parameters[0].kind == WEIVEL_STANDARD_DESCRIBED_CONTEXT) {
        return operation->parameters[0].role == WEIVEL_STANDARD_DESCRIBED_INPUT ||
               refuse(state, FAULT_CONTEXT_ROLE, &role);
    }
    return refuse(state,
                  strcmp(operation->parameters[0].name, "context") == 0 ? FAULT_CONTEXT_OF_OTHER_KIND
                                                                       : FAULT_FIRST_IS_NO_CONTEXT,
                  &kind);
}

/** A status operation's refusal, when it takes one, is its last parameter, and it takes no second. */
static int refuses_last(checking *state, const described_operation *operation, const field_path *parent) {
    field_path parameters = {parent, "parameters", 0};
    size_t at;
    for (at = 0; at + 1 < operation->parameter_count; at++) {
        field_path item = {&parameters, NULL, at};
        field_path role = {&item, "role", 0};
        if (operation->parameters[at].role == WEIVEL_STANDARD_DESCRIBED_REFUSAL) {
            return refuse(state, FAULT_REFUSAL_NOT_LAST, &role);
        }
    }
    return 1;
}

static int frees_one_thing(checking *state, const described_operation *operation, const field_path *parent) {
    field_path parameters = {parent, "parameters", 0};
    return operation->parameter_count == 2 ||
           refuse(state, FAULT_RELEASE_PARAMETERS, &parameters);
}

/** A definition lives as long as what carried it, so no release is handed one. */
static int frees_no_definition(checking *state, const described_operation *operation, const field_path *parent) {
    field_path parameters = {parent, "parameters", 0};
    size_t at;
    for (at = 0; at < operation->parameter_count; at++) {
        field_path item = {&parameters, NULL, at};
        field_path kind = {&item, "kind", 0};
        if (operation->parameters[at].kind == WEIVEL_STANDARD_DESCRIBED_DEFINITION) {
            return refuse(state, FAULT_RELEASE_TAKES_DEFINITION, &kind);
        }
    }
    return 1;
}

static int operation_follows_convention(checking *state, const described_operation *operation,
                                        const field_path *parent) {
    field_path parameters = {parent, "parameters", 0};
    size_t at;
    if (!takes_the_context_first(state, operation, parent)) {
        return 0;
    }
    if (operation->returns == WEIVEL_STANDARD_DESCRIBED_STATUS) {
        if (!refuses_last(state, operation, parent)) {
            return 0;
        }
    } else if (!frees_one_thing(state, operation, parent) || !frees_no_definition(state, operation, parent)) {
        return 0;
    }
    for (at = 0; at < operation->parameter_count; at++) {
        field_path item = {&parameters, NULL, at};
        if (!parameter_follows_convention(state, &operation->parameters[at], at, &item)) {
            return 0;
        }
    }
    return 1;
}

/**
 * The standard's convention for a definition, which every binding builds on, checked once a description has passed
 * every rule of its form, so each fault here is a sound description shaped against the convention.
 */
static int follows_the_convention(checking *state, const weivel_standard_description *description,
                                  const described_type *definition) {
    field_path types = {state->root, "types", 0};
    field_path operations = {state->root, "operations", 0};
    size_t at;
    for (at = 0; at < description->type_count; at++) {
        field_path item = {&types, NULL, at};
        if (!type_follows_convention(state, &description->types[at], &description->types[at] == definition,
                                     &item)) {
            return 0;
        }
    }
    if (!lays_out_the_definition(state, description, definition)) {
        return 0;
    }
    for (at = 0; at < description->operation_count; at++) {
        field_path item = {&operations, NULL, at};
        if (!operation_follows_convention(state, &description->operations[at], &item)) {
            return 0;
        }
    }
    return 1;
}

/** A blocking name is one of the description's operations, never a release, which answers nothing and never waits. */
static int blocks_only_in_operations(checking *state, const weivel_standard_description *description) {
    field_path list = {state->root, "blocking", 0};
    size_t at;
    for (at = 0; at < description->blocking_count; at++) {
        field_path item = {&list, NULL, at};
        const described_operation *operation = operation_named(description, description->blocking[at]);
        if (operation == NULL) {
            return refuse(state, FAULT_OPERATION_UNKNOWN, &item);
        }
        if (operation->returns != WEIVEL_STANDARD_DESCRIBED_STATUS) {
            return refuse(state, FAULT_BLOCKING_RELEASE, &item);
        }
    }
    return 1;
}

/** Marks on the stack for this many structs, so a check of a description of no more never allocates. */
#define MARKED_ON_THE_STACK 4096u

static int is_marked(const unsigned char *seen, size_t at) {
    return (seen[at / 8] >> (at % 8)) & 1u;
}

static void mark(unsigned char *seen, size_t at) {
    seen[at / 8] = (unsigned char)(seen[at / 8] | (1u << (at % 8)));
}

/** 1 when the operation takes a DEFINITION input, directly or in a struct an input points at. */
static int lends_a_definition(const definition_reach *reach, const described_operation *operation) {
    size_t at;
    for (at = 1; at < operation->parameter_count; at++) {
        if (operation->parameters[at].role == WEIVEL_STANDARD_DESCRIBED_INPUT &&
            definition_reach_of(reach, &operation->parameters[at], REACHES_A_DEFINITION)) {
            return 1;
        }
    }
    return 0;
}

/** A borrowing name is an operation, never a release, that lends a definition for the call. */
static int borrows_only_where_lent(checking *state, const weivel_standard_description *description,
                                   const definition_reach *reach) {
    field_path list = {state->root, "borrowing", 0};
    size_t at;
    for (at = 0; at < description->borrowing_count; at++) {
        field_path item = {&list, NULL, at};
        const described_operation *operation = operation_named(description, description->borrowing[at]);
        if (operation == NULL) {
            return refuse(state, FAULT_OPERATION_UNKNOWN, &item);
        }
        if (operation->returns != WEIVEL_STANDARD_DESCRIBED_STATUS) {
            return refuse(state, FAULT_BORROWING_RELEASE, &item);
        }
        if (!lends_a_definition(reach, operation)) {
            return refuse(state, FAULT_BORROWS_NOTHING, &item);
        }
    }
    return 1;
}

/** A refusal is released as soon as it is read, so nothing it carries could keep a definition alive. */
static int refuses_without_definitions(checking *state, const weivel_standard_description *description,
                                       const definition_reach *reach) {
    field_path operations = {state->root, "operations", 0};
    size_t operation;
    size_t at;
    for (operation = 0; operation < description->operation_count; operation++) {
        const described_operation *described = &description->operations[operation];
        field_path item = {&operations, NULL, operation};
        field_path parameters = {&item, "parameters", 0};
        for (at = 0; at < described->parameter_count; at++) {
            field_path parameter = {&parameters, NULL, at};
            field_path type = {&parameter, "type", 0};
            if (described->parameters[at].role == WEIVEL_STANDARD_DESCRIBED_REFUSAL &&
                definition_reach_of(reach, &described->parameters[at], REACHES_A_DESCRIPTION_TOO)) {
                return refuse(state, FAULT_REFUSAL_REACHES_DEFINITION, &type);
            }
        }
    }
    return 1;
}

/* Cancels (spec 9.12). */

/** The structs a walk through a cancel's inputs stands in, innermost first, so a struct reaching itself ends it. */
typedef struct struct_trail {
    const described_type *type;
    const struct struct_trail *outer;
    /** How many structs the walk stands in, this one included. */
    unsigned depth;
} struct_trail;

static int is_on_trail(const struct_trail *trail, const described_type *type) {
    for (; trail != NULL; trail = trail->outer) {
        if (trail->type == type) {
            return 1;
        }
    }
    return 0;
}

static int points_at_a_struct(uint32_t kind, uint32_t element) {
    return kind == WEIVEL_STANDARD_DESCRIBED_POINTER && element == WEIVEL_STANDARD_DESCRIBED_STRUCT;
}

/**
 * A walk through the structs a cancelling operation's inputs point at, counting the leaves a copy must fill. Each
 * struct is reached at most once, which keeps the walk, and every cancel the engine builds, linear in the description.
 */
typedef struct input_walk {
    checking *state;
    const weivel_standard_description *description;
    const field_path *cancelling;
    unsigned char *reached;
    size_t leaves;
} input_walk;

static int refuse_uncopiable(input_walk *walk) {
    return refuse(walk->state, FAULT_INPUT_NOT_COPIABLE, walk->cancelling);
}

static int refuse_reached_twice(input_walk *walk, const field_path *reference) {
    return refuse(walk->state, FAULT_INPUT_REACHED_TWICE, reference);
}

static int refuse_too_deep(input_walk *walk, const field_path *reference) {
    return refuse(walk->state, FAULT_INPUT_TOO_DEEP, reference);
}

static int walks_struct(input_walk *walk, const described_type *type, const struct_trail *outer);

/** Counts the leaf a reference names, or walks the struct it points at; `reference` is the path of its `type`. */
static int walks_reference(input_walk *walk, uint32_t kind, uint32_t element, const char *type_name,
                           const field_path *reference, const struct_trail *outer) {
    const described_type *type;
    size_t type_at;
    if (described_is_copied_kind(kind)) {
        walk->leaves++;
        return 1;
    }
    type = points_at_a_struct(kind, element) ? type_named(walk->description, type_name) : NULL;
    if (type == NULL || is_on_trail(outer, type)) {
        return refuse_uncopiable(walk);
    }
    type_at = (size_t)(type - walk->description->types);
    if (is_marked(walk->reached, type_at)) {
        return refuse_reached_twice(walk, reference);
    }
    if (outer != NULL && outer->depth == WEIVEL_STANDARD_DESCRIPTION_CANCEL_DEPTH_LIMIT) {
        return refuse_too_deep(walk, reference);
    }
    mark(walk->reached, type_at);
    return walks_struct(walk, type, outer);
}

static int walks_struct(input_walk *walk, const described_type *type, const struct_trail *outer) {
    field_path types = {walk->state->root, "types", 0};
    field_path item = {&types, NULL, (size_t)(type - walk->description->types)};
    field_path members = {&item, "members", 0};
    struct_trail trail;
    size_t at;
    trail.type = type;
    trail.outer = outer;
    trail.depth = outer == NULL ? 1 : outer->depth + 1;
    for (at = 0; at < type->member_count; at++) {
        const described_member *member = &type->members[at];
        field_path held = {&members, NULL, at};
        field_path reference = {&held, "type", 0};
        if (!described_is_leading_size(member) &&
            !walks_reference(walk, member->kind, member->element, member->type, &reference, &trail)) {
            return 0;
        }
    }
    return 1;
}

static int walks_inputs(input_walk *walk, const described_operation *operation) {
    field_path operations = {walk->state->root, "operations", 0};
    field_path item = {&operations, NULL, (size_t)(operation - walk->description->operations)};
    field_path parameters = {&item, "parameters", 0};
    size_t at;
    for (at = 1; at < operation->parameter_count; at++) {
        const described_parameter *parameter = &operation->parameters[at];
        field_path taken = {&parameters, NULL, at};
        field_path reference = {&taken, "type", 0};
        if (parameter->role == WEIVEL_STANDARD_DESCRIBED_INPUT &&
            !walks_reference(walk, parameter->kind, parameter->element, parameter->type, &reference, NULL)) {
            return 0;
        }
    }
    return 1;
}

/** Counts the leaves a cancelling operation takes into `*leaves`; 0, refused, when an input is one no copy fills. */
static int counts_input_leaves(checking *state, const weivel_standard_description *description,
                               const described_operation *operation, const field_path *cancelling, size_t *leaves) {
    input_walk walk;
    unsigned char marks[MARKED_ON_THE_STACK / 8];
    int walked;
    walk.state = state;
    walk.description = description;
    walk.cancelling = cancelling;
    walk.leaves = 0;
    if (description->type_count <= MARKED_ON_THE_STACK) {
        memset(marks, 0, sizeof marks);
        walk.reached = marks;
    } else if ((walk.reached = weivel_standard_memory_allocate_zeroed(description->type_count / 8 + 1, 1)) == NULL) {
        return refuse_memory(state);
    }
    walked = walks_inputs(&walk, operation);
    if (walk.reached != marks) {
        weivel_standard_memory_release(walk.reached);
    }
    *leaves = walk.leaves;
    return walked;
}

static int is_named_in(const char *const *names, size_t count, const char *name) {
    size_t at;
    for (at = 0; at < count; at++) {
        if (strcmp(names[at], name) == 0) {
            return 1;
        }
    }
    return 0;
}

static int names_a_cancel(checking *state, const weivel_standard_described_cancel *cancel, const field_path *item) {
    field_path copies = {item, "copies", 0};
    size_t at;
    if (!require_text(state, cancel->operation, item, "operation") ||
        !require_text(state, cancel->cancelled, item, "cancelled") ||
        !require_array(state, cancel->copies, cancel->copy_count, item, "copies")) {
        return 0;
    }
    for (at = 0; at < cancel->copy_count; at++) {
        field_path copy = {&copies, NULL, at};
        if (!require_text(state, cancel->copies[at].to, &copy, "to") ||
            !require_text(state, cancel->copies[at].from, &copy, "from")) {
            return 0;
        }
    }
    return 1;
}

/** The cancelling operation: an operation that never blocks, taking only what a copy can fill. */
static int cancels_by_an_operation(checking *state, const weivel_standard_description *description,
                                   const weivel_standard_described_cancel *cancel, const field_path *item,
                                   size_t *leaves) {
    field_path path = {item, "operation", 0};
    const described_operation *operation = operation_named(description, cancel->operation);
    if (operation == NULL) {
        return refuse(state, FAULT_OPERATION_UNKNOWN, &path);
    }
    if (operation->returns != WEIVEL_STANDARD_DESCRIBED_STATUS) {
        return refuse(state, FAULT_CANCELLING_RELEASE, &path);
    }
    if (is_named_in(description->blocking, description->blocking_count, cancel->operation)) {
        return refuse(state, FAULT_CANCELLING_BLOCKS, &path);
    }
    return counts_input_leaves(state, description, operation, &path, leaves);
}

static int cancels_an_operation(checking *state, const weivel_standard_description *description,
                                const weivel_standard_described_cancel *cancel, const field_path *item) {
    field_path path = {item, "cancelled", 0};
    const described_operation *cancelled = operation_named(description, cancel->cancelled);
    if (cancelled == NULL) {
        return refuse(state, FAULT_OPERATION_UNKNOWN, &path);
    }
    if (cancelled->returns != WEIVEL_STANDARD_DESCRIBED_STATUS) {
        return refuse(state, FAULT_CANCELLED_RELEASE, &path);
    }
    if (strcmp(cancel->cancelled, cancel->operation) == 0) {
        return refuse(state, FAULT_CANCELS_ITSELF, &path);
    }
    return 1;
}

/** No two cancels share a cancelling or a cancelled operation, so a running call is cancelled once. */
static int cancels_once(checking *state, const weivel_standard_description *description, size_t at,
                        const field_path *item) {
    field_path operation = {item, "operation", 0};
    field_path cancelled = {item, "cancelled", 0};
    size_t before;
    for (before = 0; before < at; before++) {
        if (strcmp(description->cancels[before].operation, description->cancels[at].operation) == 0) {
            return refuse(state, FAULT_CANCELS_TWO, &operation);
        }
        if (strcmp(description->cancels[before].cancelled, description->cancels[at].cancelled) == 0) {
            return refuse(state, FAULT_CANCELLED_TWICE, &cancelled);
        }
    }
    return 1;
}

static int same_type(const char *one, const char *other) {
    return (one == NULL && other == NULL) || (one != NULL && other != NULL && strcmp(one, other) == 0);
}

static int copies_one_leaf(checking *state, const weivel_standard_description *description,
                           const weivel_standard_described_cancel *cancel, size_t at, const field_path *copies) {
    field_path copy = {copies, NULL, at};
    field_path to = {&copy, "to", 0};
    field_path from = {&copy, "from", 0};
    described_path_end filled;
    described_path_end read;
    size_t before;
    if (!described_path_resolve(description, operation_named(description, cancel->operation), cancel->copies[at].to,
                                &filled)) {
        return refuse(state, FAULT_FILLS_NOTHING, &to);
    }
    for (before = 0; before < at; before++) {
        if (strcmp(cancel->copies[before].to, cancel->copies[at].to) == 0) {
            return refuse(state, FAULT_FILLED_TWICE, &to);
        }
    }
    if (!described_path_resolve(description, operation_named(description, cancel->cancelled),
                                cancel->copies[at].from, &read)) {
        return refuse(state, FAULT_COPIES_NOTHING, &from);
    }
    if (read.kind != filled.kind || !same_type(read.type, filled.type)) {
        return refuse(state, FAULT_COPIES_OTHER_KIND, &from);
    }
    return 1;
}

static int check_cancel(checking *state, const weivel_standard_description *description, size_t at,
                        const field_path *item) {
    const weivel_standard_described_cancel *cancel = &description->cancels[at];
    field_path copies = {item, "copies", 0};
    size_t leaves = 0;
    size_t copy;
    if (!names_a_cancel(state, cancel, item) || !cancels_by_an_operation(state, description, cancel, item, &leaves) ||
        !cancels_an_operation(state, description, cancel, item) || !cancels_once(state, description, at, item)) {
        return 0;
    }
    for (copy = 0; copy < cancel->copy_count; copy++) {
        if (!copies_one_leaf(state, description, cancel, copy, &copies)) {
            return 0;
        }
    }
    return cancel->copy_count == leaves ||
           refuse(state, FAULT_LEFT_UNCOPIED, &copies);
}

static int cancels_running_calls(checking *state, const weivel_standard_description *description) {
    field_path list = {state->root, "cancels", 0};
    size_t at;
    if (!require_array(state, description->cancels, description->cancel_count, state->root, "cancels")) {
        return 0;
    }
    for (at = 0; at < description->cancel_count; at++) {
        field_path item = {&list, NULL, at};
        if (!check_cancel(state, description, at, &item)) {
            return 0;
        }
    }
    return 1;
}

static int check_described(checking *state, const weivel_standard_description *description);

static int encloses(const checking *state, const weivel_standard_description *nested) {
    const checking *at;
    for (at = state; at != NULL; at = at->enclosing) {
        if (at->given == nested) {
            return 1;
        }
    }
    return 0;
}

/**
 * Each nested description passes the whole check itself. One holding a description it is held by is refused, and a
 * depth bound refuses a chain too long to bind, a cycle through copies included.
 */
static int checks_every_nested(checking *state, const weivel_standard_description *description) {
    field_path list = {state->root, "definitions", 0};
    size_t at;
    for (at = 0; at < description->definition_count; at++) {
        field_path item = {&list, NULL, at};
        weivel_standard_description own;
        checking nested;
        if (encloses(state, description->definitions[at])) {
            return refuse(state, FAULT_NESTS_ITSELF, &item);
        }
        if (state->depth >= WEIVEL_STANDARD_DESCRIPTION_DEPTH_LIMIT) {
            return refuse(state, FAULT_NESTS_TOO_DEEP, &item);
        }
        weivel_standard_sized_read(&own, sizeof own, description->definitions[at]);
        nested.description = &own;
        nested.finding = state->finding;
        nested.status = WEIVEL_STATUS_OK;
        nested.root = &item;
        nested.depth = state->depth + 1;
        nested.given = description->definitions[at];
        nested.enclosing = state;
        if (!check_described(&nested, &own)) {
            state->status = nested.status;
            return 0;
        }
    }
    return 1;
}

/** The rules on where a definition may stand, a cancel's between them in the order they always were told. */
static int keeps_definitions_apart(checking *state, const weivel_standard_description *description) {
    definition_reach_room room;
    definition_reach reach = {NULL, {NULL, 0, 0}, NULL, 0};
    int is_kept = definition_reach_make(&reach, &room, description) || refuse_memory(state);
    is_kept = is_kept && borrows_only_where_lent(state, description, &reach) &&
              cancels_running_calls(state, description) && refuses_without_definitions(state, description, &reach);
    definition_reach_release(&reach);
    return is_kept;
}

static int check_described(checking *state, const weivel_standard_description *description) {
    field_path definition_path = {state->root, "definition", 0};
    field_path types = {state->root, "types", 0};
    field_path operations = {state->root, "operations", 0};
    const described_type *definition;
    size_t at;
    if (!names_everything(state, description)) {
        return 0;
    }
    definition = type_named(description, description->definition);
    if (definition == NULL) {
        return refuse(state, FAULT_DEFINITION_WITHOUT_STRUCT, &definition_path);
    }
    for (at = 0; at < description->type_count; at++) {
        field_path item = {&types, NULL, at};
        if (!check_type(state, &description->types[at], &item)) {
            return 0;
        }
    }
    if (!holds_nothing_inside_itself(state, description)) {
        return 0;
    }
    for (at = 0; at < description->operation_count; at++) {
        field_path item = {&operations, NULL, at};
        if (!check_operation(state, definition, &description->operations[at], &item)) {
            return 0;
        }
    }
    return blocks_only_in_operations(state, description) && follows_the_convention(state, description, definition) &&
           keeps_definitions_apart(state, description) && checks_every_nested(state, description);
}

weivel_status description_find_fault(const weivel_standard_description *description, description_finding *finding) {
    weivel_standard_description own;
    checking state;
    weivel_standard_sized_read(&own, sizeof own, description);
    state.description = &own;
    state.finding = finding;
    state.status = WEIVEL_STATUS_OK;
    state.root = NULL;
    state.depth = 0;
    state.given = description;
    state.enclosing = NULL;
    check_described(&state, &own);
    return state.status;
}

/** Tells a fault to whoever filled the struct, in its words, and takes the path. */
static weivel_status refuse_the_struct(weivel_standard_refusal *refusal, const description_finding *found) {
    const described_fault *fault = description_fault_told(found->fault);
    weivel_standard_refusal_texts texts = {NULL, NULL, NULL};
    texts.path = found->path;
    texts.detail = weivel_standard_format_text(fault->in_the_struct.detail, found->path);
    texts.fix = weivel_standard_format_text(fault->in_the_struct.fix, found->path);
    return weivel_standard_fill_refusal(refusal, fault->code, texts) ? WEIVEL_STATUS_MALFORMED
                                                                     : WEIVEL_STATUS_OUT_OF_MEMORY;
}

weivel_status weivel_standard_description_check(const weivel_standard_description *description,
                                                 weivel_standard_refusal *refusal) {
    description_finding found = {FAULT_NAME_MISSING, NULL};
    weivel_status status;
    if (weivel_standard_refusal_is_unusable(refusal)) {
        return WEIVEL_STATUS_MALFORMED;
    }
    if (description == NULL) {
        return weivel_standard_refuse_call(refusal, "weivel_standard_description_check was given no description",
                                           "pass the description the library's description symbol answers");
    }
    if (description->size < DESCRIPTION_FIRST_SHAPE) {
        return weivel_standard_refuse_call(refusal,
                                           "weivel_standard_description_check was given a description smaller than "
                                           "its first shape",
                                           "set the description's size to its sizeof, as the library compiled it");
    }
    status = description_find_fault(description, refusal == NULL ? NULL : &found);
    return found.path == NULL ? status : refuse_the_struct(refusal, &found);
}
