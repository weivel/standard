#include "described_paths.h"

#include <string.h>

typedef weivel_standard_described_member described_member;
typedef weivel_standard_described_type described_type;
typedef weivel_standard_described_operation described_operation;
typedef weivel_standard_described_parameter described_parameter;

/** A walk along a path: the segment it stands on and what that segment names. */
typedef struct path_walk {
    const weivel_standard_description *description;
    const char *segment;
    size_t length;
    uint32_t kind;
    uint32_t element;
    const char *type;
    /** The member the last step reached, NULL while the walk stands on its parameter. */
    const described_member *member;
} path_walk;

int described_is_leading_size(const weivel_standard_described_member *member) {
    return member->offset == 0 && member->kind == (uint32_t)WEIVEL_STANDARD_DESCRIBED_U32 &&
           strcmp(member->name, "size") == 0;
}

int described_is_copied_kind(uint32_t kind) {
    return (kind >= WEIVEL_STANDARD_DESCRIBED_U32 && kind <= WEIVEL_STANDARD_DESCRIBED_SIZE) ||
           kind == WEIVEL_STANDARD_DESCRIBED_TEXT;
}

size_t described_copied_size(uint32_t kind) {
    switch (kind) {
    case WEIVEL_STANDARD_DESCRIBED_U32:
        return sizeof(uint32_t);
    case WEIVEL_STANDARD_DESCRIBED_U64:
    case WEIVEL_STANDARD_DESCRIBED_I64:
    case WEIVEL_STANDARD_DESCRIBED_F64:
        return 8;
    case WEIVEL_STANDARD_DESCRIBED_SIZE:
        return sizeof(size_t);
    case WEIVEL_STANDARD_DESCRIBED_TEXT:
        return sizeof(const char *);
    default:
        return 0;
    }
}

const weivel_standard_described_type *described_type_named(const weivel_standard_description *description,
                                                           const char *name) {
    size_t at;
    for (at = 0; name != NULL && at < description->type_count; at++) {
        if (strcmp(description->types[at].name, name) == 0) {
            return &description->types[at];
        }
    }
    return NULL;
}

static size_t segment_length(const char *segment) {
    const char *dot = strchr(segment, '.');
    return dot == NULL ? strlen(segment) : (size_t)(dot - segment);
}

static int names_segment(const char *name, const char *segment, size_t length) {
    return strlen(name) == length && strncmp(name, segment, length) == 0;
}

/** Begins a walk at the INPUT parameter the path's first segment names, its index into `*parameter`; 0 for none. */
static int walk_begin(path_walk *walk, const weivel_standard_description *description,
                      const described_operation *operation, const char *path, size_t *parameter) {
    size_t at;
    if (path == NULL) {
        return 0;
    }
    walk->description = description;
    walk->segment = path;
    walk->length = segment_length(path);
    walk->member = NULL;
    for (at = 1; at < operation->parameter_count; at++) {
        const described_parameter *named = &operation->parameters[at];
        if (named->role == (uint32_t)WEIVEL_STANDARD_DESCRIBED_INPUT &&
            names_segment(named->name, walk->segment, walk->length)) {
            walk->kind = named->kind;
            walk->element = named->element;
            walk->type = named->type;
            *parameter = at;
            return 1;
        }
    }
    return 0;
}

static int walk_has_step(const path_walk *walk) {
    return walk->segment[walk->length] == '.';
}

/** Takes the next step, through a POINTER to a struct into its member the next segment names; 0 when it cannot. */
static int walk_step(path_walk *walk) {
    const described_type *holder;
    size_t at;
    if (walk->kind != (uint32_t)WEIVEL_STANDARD_DESCRIBED_POINTER ||
        walk->element != (uint32_t)WEIVEL_STANDARD_DESCRIBED_STRUCT) {
        return 0;
    }
    holder = described_type_named(walk->description, walk->type);
    walk->segment += walk->length + 1;
    walk->length = segment_length(walk->segment);
    for (at = 0; holder != NULL && at < holder->member_count; at++) {
        const described_member *member = &holder->members[at];
        if (names_segment(member->name, walk->segment, walk->length) && !described_is_leading_size(member)) {
            walk->kind = member->kind;
            walk->element = member->element;
            walk->type = member->type;
            walk->member = member;
            return 1;
        }
    }
    return 0;
}

int described_path_resolve(const weivel_standard_description *description,
                           const weivel_standard_described_operation *operation, const char *path,
                           described_path_end *end) {
    path_walk walk;
    size_t parameter;
    if (!walk_begin(&walk, description, operation, path, &parameter)) {
        return 0;
    }
    while (walk_has_step(&walk)) {
        if (!walk_step(&walk)) {
            return 0;
        }
    }
    if (!described_is_copied_kind(walk.kind)) {
        return 0;
    }
    end->parameter = parameter;
    end->kind = walk.kind;
    end->type = walk.type;
    return 1;
}

/** The struct `make` makes for the NULL pointer the walk stands on, or NULL when it stands on no pointer to one. */
static void *made_for_step(const path_walk *walk, described_struct_maker make, void *context) {
    const described_type *type;
    if (walk->kind != (uint32_t)WEIVEL_STANDARD_DESCRIBED_POINTER ||
        walk->element != (uint32_t)WEIVEL_STANDARD_DESCRIBED_STRUCT) {
        return NULL;
    }
    type = described_type_named(walk->description, walk->type);
    return type == NULL ? NULL : make(context, type);
}

void *described_path_address_making(const weivel_standard_description *description,
                                    const weivel_standard_described_operation *operation, const char *path,
                                    void *const *arguments, described_struct_maker make, void *context) {
    path_walk walk;
    size_t parameter;
    unsigned char *at;
    if (!walk_begin(&walk, description, operation, path, &parameter)) {
        return NULL;
    }
    at = arguments[parameter - 1];
    while (at != NULL && walk_has_step(&walk)) {
        unsigned char *pointed;
        memcpy(&pointed, at, sizeof pointed);
        if (pointed == NULL && make != NULL) {
            pointed = made_for_step(&walk, make, context);
            memcpy(at, &pointed, sizeof pointed);
        }
        if (pointed == NULL || !walk_step(&walk)) {
            return NULL;
        }
        at = pointed + walk.member->offset;
    }
    return at;
}

void *described_path_address(const weivel_standard_description *description,
                             const weivel_standard_described_operation *operation, const char *path,
                             void *const *arguments) {
    return described_path_address_making(description, operation, path, arguments, NULL, NULL);
}
