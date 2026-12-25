#include "compared.h"

#include <string.h>

typedef weivel_standard_description description_t;

static int same_text(const char *one, const char *other) {
    return one == NULL || other == NULL ? one == other : strcmp(one, other) == 0;
}

static int same_parameters(const weivel_standard_described_operation *one,
                           const weivel_standard_described_operation *other) {
    size_t at;
    for (at = 0; at < one->parameter_count && at < other->parameter_count; at++) {
        const weivel_standard_described_parameter *mine = &one->parameters[at];
        const weivel_standard_described_parameter *theirs = &other->parameters[at];
        if (!same_text(mine->name, theirs->name) || mine->kind != theirs->kind || mine->role != theirs->role ||
            mine->element != theirs->element || !same_text(mine->type, theirs->type) ||
            !same_text(mine->count, theirs->count) || !same_text(mine->release, theirs->release)) {
            return 0;
        }
    }
    return one->parameter_count == other->parameter_count;
}

static int is_listed(const char *const *names, size_t count, const char *name) {
    size_t at;
    for (at = 0; at < count; at++) {
        if (strcmp(names[at], name) == 0) {
            return 1;
        }
    }
    return 0;
}

static const weivel_standard_described_cancel *cancel_of(const description_t *description, const char *operation) {
    size_t at;
    for (at = 0; at < description->cancel_count; at++) {
        if (strcmp(description->cancels[at].operation, operation) == 0) {
            return &description->cancels[at];
        }
    }
    return NULL;
}

static int same_cancel(const weivel_standard_described_cancel *one, const weivel_standard_described_cancel *other) {
    size_t at;
    if (one == NULL || other == NULL) {
        return one == other;
    }
    for (at = 0; at < one->copy_count && at < other->copy_count; at++) {
        if (strcmp(one->copies[at].to, other->copies[at].to) != 0 ||
            strcmp(one->copies[at].from, other->copies[at].from) != 0) {
            return 0;
        }
    }
    return one->copy_count == other->copy_count && strcmp(one->cancelled, other->cancelled) == 0;
}

static int same_operation(const description_t *one, const description_t *other, size_t at) {
    const weivel_standard_described_operation *mine = &one->operations[at];
    const weivel_standard_described_operation *theirs = &other->operations[at];
    return strcmp(mine->name, theirs->name) == 0 && mine->returns == theirs->returns && same_parameters(mine, theirs) &&
           is_listed(one->blocking, one->blocking_count, mine->name) ==
               is_listed(other->blocking, other->blocking_count, mine->name) &&
           is_listed(one->borrowing, one->borrowing_count, mine->name) ==
               is_listed(other->borrowing, other->borrowing_count, mine->name) &&
           same_cancel(cancel_of(one, mine->name), cancel_of(other, mine->name));
}

/** Operations stand in their order in the table, so another order is another table. */
static const char *different_operation(const description_t *one, const description_t *other) {
    size_t at;
    for (at = 0; at < one->operation_count && at < other->operation_count; at++) {
        if (!same_operation(one, other, at)) {
            return one->operations[at].name;
        }
    }
    return at < one->operation_count     ? one->operations[at].name
           : at < other->operation_count ? other->operations[at].name
                                         : NULL;
}

static int same_type(const weivel_standard_described_type *one, const weivel_standard_described_type *other) {
    size_t at;
    for (at = 0; at < one->member_count && at < other->member_count; at++) {
        const weivel_standard_described_member *mine = &one->members[at];
        const weivel_standard_described_member *theirs = &other->members[at];
        if (!same_text(mine->name, theirs->name) || mine->kind != theirs->kind || mine->element != theirs->element ||
            !same_text(mine->type, theirs->type) || !same_text(mine->count, theirs->count) ||
            !same_text(mine->release, theirs->release)) {
            return 0;
        }
    }
    return one->member_count == other->member_count && one->first_shape == other->first_shape;
}

/** A type of `one` that `other` lacks or holds otherwise. */
static const char *different_type(const description_t *one, const description_t *other) {
    size_t at;
    for (at = 0; at < one->type_count; at++) {
        size_t beside = 0;
        while (beside < other->type_count && strcmp(other->types[beside].name, one->types[at].name) != 0) {
            beside++;
        }
        if (beside == other->type_count || !same_type(&one->types[at], &other->types[beside])) {
            return one->types[at].name;
        }
    }
    return NULL;
}

static int same_enum(const weivel_standard_described_enum *one, const weivel_standard_described_enum *other) {
    size_t at;
    for (at = 0; at < one->entry_count && at < other->entry_count; at++) {
        if (strcmp(one->entries[at].name, other->entries[at].name) != 0 ||
            one->entries[at].number != other->entries[at].number) {
            return 0;
        }
    }
    return one->entry_count == other->entry_count;
}

static const char *different_enum(const description_t *one, const description_t *other) {
    size_t at;
    for (at = 0; at < one->enum_count; at++) {
        size_t beside = 0;
        while (beside < other->enum_count && strcmp(other->enums[beside].name, one->enums[at].name) != 0) {
            beside++;
        }
        if (beside == other->enum_count || !same_enum(&one->enums[at], &other->enums[beside])) {
            return one->enums[at].name;
        }
    }
    return NULL;
}

static const char *origin_of(const compared_side *side, const description_t *nested) {
    return side->origin == NULL ? NULL : side->origin(side->context, nested);
}

static const char *different_definition(const compared_side *one, const compared_side *other) {
    size_t at;
    for (at = 0; at < one->description->definition_count; at++) {
        compared_side mine = *one;
        compared_side theirs = *other;
        size_t beside = 0;
        mine.description = one->description->definitions[at];
        while (beside < other->description->definition_count &&
               strcmp(other->description->definitions[beside]->definition, mine.description->definition) != 0) {
            beside++;
        }
        if (beside == other->description->definition_count) {
            return mine.description->definition;
        }
        theirs.description = other->description->definitions[beside];
        if (mine.description->revision != theirs.description->revision ||
            !same_text(origin_of(&mine, mine.description), origin_of(&theirs, theirs.description)) ||
            compared_difference(&mine, &theirs) != NULL) {
            return mine.description->definition;
        }
    }
    return NULL;
}

const char *compared_difference(const compared_side *one, const compared_side *other) {
    const char *found = different_operation(one->description, other->description);
    found = found != NULL ? found : different_type(one->description, other->description);
    found = found != NULL ? found : different_type(other->description, one->description);
    found = found != NULL ? found : different_enum(one->description, other->description);
    found = found != NULL ? found : different_enum(other->description, one->description);
    found = found != NULL ? found : different_definition(one, other);
    return found != NULL ? found : different_definition(other, one);
}
