#include "compare.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "given.h"
#include "weivel/value.h"

/** How much of a text a difference shows. */
#define SHOWN_BYTES 200

/** One value on both sides, as the JSON names it. */
typedef struct pair {
    const field_list *answered;
    const field_list *expected;
    const field *one;
    const field *other;
    const weivel_json_value *json;
    const char *path;
} pair;

static void compare_pair(comparing *state, const pair *both);

/* Telling a difference. */

static void begin_difference(comparing *state, const char *path) {
    written_put(state->told, "%s`%s` ", state->told->length == 0 ? "" : "; ", path);
}

static void tell(comparing *state, const char *path, const char *what) {
    begin_difference(state, path);
    written_put(state->told, "%s", what);
}

static void put_text(comparing *state, const char *text) {
    if (text == NULL) {
        written_put(state->told, "NULL");
    } else {
        written_put(state->told, "\"%.*s\"%s", SHOWN_BYTES, text, strlen(text) > SHOWN_BYTES ? " and more" : "");
    }
}

static void tell_texts(comparing *state, const char *path, const char *answered, const char *expected) {
    begin_difference(state, path);
    written_put(state->told, "is ");
    put_text(state, answered);
    written_put(state->told, ", and ");
    put_text(state, expected);
    written_put(state->told, " was expected");
}

static void tell_counts(comparing *state, const char *path, size_t answered, size_t expected) {
    state->is_miscounted = 1;
    begin_difference(state, path);
    written_put(state->told, "holds %lu items, and %lu were expected", (unsigned long)answered,
                (unsigned long)expected);
}

/* Plain values. */

static const char *entry_named(const pair *both, uint32_t number) {
    const weivel_standard_description *description = both->answered->description;
    size_t at;
    size_t entry;
    for (at = 0; both->one->type != NULL && at < description->enum_count; at++) {
        const weivel_standard_described_enum *described = &description->enums[at];
        for (entry = 0; strcmp(described->name, both->one->type) == 0 && entry < described->entry_count; entry++) {
            if (described->entries[entry].number == number) {
                return described->entries[entry].name;
            }
        }
    }
    return NULL;
}

static void put_number(comparing *state, const pair *both, const void *place) {
    uint32_t narrow;
    uint64_t wide;
    size_t size;
    double real;
    if (both->one->kind == WEIVEL_STANDARD_DESCRIBED_U32) {
        memcpy(&narrow, place, sizeof narrow);
        if (entry_named(both, narrow) != NULL) {
            written_put(state->told, "%s", entry_named(both, narrow));
        } else {
            written_put(state->told, "%" PRIu32, narrow);
        }
    } else if (both->one->kind == WEIVEL_STANDARD_DESCRIBED_SIZE) {
        memcpy(&size, place, sizeof size);
        written_put(state->told, "%" PRIu64, (uint64_t)size);
    } else if (both->one->kind == WEIVEL_STANDARD_DESCRIBED_F64) {
        memcpy(&real, place, sizeof real);
        written_put(state->told, "%.17g", real);
    } else {
        memcpy(&wide, place, sizeof wide);
        written_put(state->told, both->one->kind == WEIVEL_STANDARD_DESCRIBED_I64 ? "%" PRId64 : "%" PRIu64, wide);
    }
}

static int same_reals(double one, double other) {
    return one == other || (isnan(one) && isnan(other));
}

static void compare_numbers(comparing *state, const pair *both) {
    size_t size = element_size(both->answered->description, both->one->kind, NULL);
    double one = 0;
    double other = 0;
    int is_same = memcmp(both->one->place, both->other->place, size) == 0;
    if (both->one->kind == WEIVEL_STANDARD_DESCRIBED_F64) {
        memcpy(&one, both->one->place, sizeof one);
        memcpy(&other, both->other->place, sizeof other);
        is_same = same_reals(one, other);
    }
    if (is_same) {
        return;
    }
    begin_difference(state, both->path);
    written_put(state->told, "is ");
    put_number(state, both, both->one->place);
    written_put(state->told, ", and ");
    put_number(state, both, both->other->place);
    written_put(state->told, " was expected");
}

static void compare_texts(comparing *state, const char *path, const char *answered, const char *expected) {
    if (answered == NULL || expected == NULL ? answered != expected : strcmp(answered, expected) != 0) {
        tell_texts(state, path, answered, expected);
    }
}

static void *pointer_at(const field *held) {
    void *pointer;
    memcpy(&pointer, held->place, sizeof pointer);
    return pointer;
}

/** A kept name stands for whatever was answered, but not for nothing. */
static void compare_references(comparing *state, const pair *both) {
    int wants_none = weivel_json_kind_of(both->json) == WEIVEL_JSON_NULL;
    if (wants_none != (pointer_at(both->one) == NULL)) {
        tell(state, both->path, wants_none ? "is there, and none was expected" : "is NULL, and one was expected");
    }
}

/* Values. */

static void compare_nodes(comparing *state, const weivel_standard_value *one, const weivel_standard_value *other,
                          const char *path);

static const weivel_standard_value *entry_of(const weivel_standard_value *record, const char *key) {
    size_t at;
    for (at = 0; at < record->count; at++) {
        if (record->entries[at].key != NULL && strcmp(record->entries[at].key, key) == 0) {
            return &record->entries[at].value;
        }
    }
    return NULL;
}

static void compare_children(comparing *state, const weivel_standard_value *one, const weivel_standard_value *other,
                             const char *path) {
    int is_list = other->kind == WEIVEL_STANDARD_VALUE_LIST;
    size_t at;
    if (one->count != other->count) {
        tell_counts(state, path, one->count, other->count);
        return;
    }
    if (one->count > 0 && (is_list ? one->items == NULL : one->entries == NULL)) {
        tell(state, path, "is NULL beside a count");
        return;
    }
    for (at = 0; at < other->count; at++) {
        const weivel_standard_value *child = is_list ? &one->items[at] : entry_of(one, other->entries[at].key);
        const char *step = is_list ? arena_item(state->from, path, at)
                                   : arena_join(state->from, path, other->entries[at].key);
        if (child == NULL) {
            tell(state, step, "is missing");
        } else {
            compare_nodes(state, child, is_list ? &other->items[at] : &other->entries[at].value, step);
        }
    }
}

static void compare_nodes(comparing *state, const weivel_standard_value *one, const weivel_standard_value *other,
                          const char *path) {
    static const char *const KINDS[] = {"no value", "null", "a boolean", "a number", "a text", "a list", "a record"};
    if (one->kind != other->kind) {
        begin_difference(state, path);
        written_put(state->told, "is %s, and %s was expected",
                    one->kind < sizeof KINDS / sizeof *KINDS ? KINDS[one->kind] : "of no kind a value has",
                    KINDS[other->kind]);
        return;
    }
    if (one->boolean != other->boolean) {
        tell(state, path, other->boolean ? "is false, and true was expected" : "is true, and false was expected");
    } else if (one->number != other->number) {
        begin_difference(state, path);
        written_put(state->told, "is %.17g, and %.17g was expected", one->number, other->number);
    } else if (other->kind == WEIVEL_STANDARD_VALUE_TEXT) {
        compare_texts(state, path, one->text, other->text);
    } else if (other->kind >= WEIVEL_STANDARD_VALUE_LIST) {
        compare_children(state, one, other, path);
    }
}

/* Structs and lists. */

/** A struct is read as far as the `size` it states, which never ends before its first shape. */
static void leave_out_what_is_past(comparing *state, const weivel_standard_described_type *type, const void *base,
                                   field_list *fields, const char *path) {
    uint32_t size = (uint32_t)type->size;
    size_t at;
    if (struct_is_sized(type)) {
        memcpy(&size, base, sizeof size);
    }
    if (size < type->first_shape) {
        begin_difference(state, path);
        written_put(state->told, "states a `size` of %lu, and its first shape ends at %lu", (unsigned long)size,
                    (unsigned long)type->first_shape);
    }
    for (at = 0; at < type->member_count; at++) {
        fields->fields[at].is_past = type->members[at].offset + type->members[at].size > size;
    }
}

static void compare_structs(comparing *state, const pair *both, void *answered, void *expected) {
    const weivel_standard_described_type *type = type_named(both->answered->description, both->one->type);
    field_list one;
    field_list other;
    if (fields_of_struct(state->from, both->answered->description, type, answered, CALLER_TODAY, &one) &&
        fields_of_struct(state->from, both->answered->description, type, expected, CALLER_OLDER, &other)) {
        leave_out_what_is_past(state, type, answered, &one, both->path);
        compare_fields(state, &one, &other, both->json, both->path);
    }
}

static void compare_pointers(comparing *state, const pair *both) {
    static const weivel_standard_value NONE = {0, 0, 0, NULL, 0, NULL, NULL, 0};
    void *one = pointer_at(both->one);
    void *other = pointer_at(both->other);
    if (both->one->element == WEIVEL_STANDARD_DESCRIBED_VALUE) {
        compare_nodes(state, one == NULL ? &NONE : one, other == NULL ? &NONE : other, both->path);
    } else if (one == NULL || other == NULL) {
        if (one != other) {
            tell(state, both->path, one == NULL ? "is NULL, and a struct was expected"
                                                : "is a struct, and NULL was expected");
        }
    } else {
        compare_structs(state, both, one, other);
    }
}

static void compare_item(comparing *state, const pair *both, unsigned char *one, unsigned char *other, size_t at) {
    const char *path = arena_item(state->from, both->path, at);
    if (both->one->kind == WEIVEL_STANDARD_DESCRIBED_TEXTS) {
        compare_texts(state, path, ((const char *const *)(void *)one)[at], ((const char *const *)(void *)other)[at]);
    } else if (both->one->kind == WEIVEL_STANDARD_DESCRIBED_BYTES) {
        if (one[at] != other[at]) {
            begin_difference(state, path);
            written_put(state->told, "is %u, and %u was expected", (unsigned)one[at], (unsigned)other[at]);
        }
    } else {
        size_t size = element_size(both->answered->description, both->one->element, both->one->type);
        field item = field_of_element(both->one, one + at * size);
        field wanted = field_of_element(both->other, other + at * size);
        pair items = {both->answered, both->expected, &item, &wanted, weivel_json_array_at(both->json, at), path};
        compare_pair(state, &items);
    }
}

static void compare_lists(comparing *state, const pair *both) {
    size_t count = field_count_of(both->answered, both->one);
    size_t wanted = weivel_json_array_length(both->json);
    unsigned char *one = pointer_at(both->one);
    size_t at;
    if (count != wanted) {
        tell_counts(state, both->path, count, wanted);
    } else if (count > 0 && one == NULL) {
        tell(state, both->path, "is NULL beside a count");
    } else {
        for (at = 0; at < count; at++) {
            compare_item(state, both, one, pointer_at(both->other), at);
        }
    }
}

static int holds_others(const pair *both) {
    return both->one->kind == WEIVEL_STANDARD_DESCRIBED_STRUCT ||
           (both->one->kind == WEIVEL_STANDARD_DESCRIBED_POINTER &&
            both->one->element == WEIVEL_STANDARD_DESCRIBED_STRUCT &&
            weivel_json_kind_of(both->json) == WEIVEL_JSON_OBJECT);
}

static void compare_pair(comparing *state, const pair *both) {
    state->compared += !holds_others(both);
    switch (both->one->kind) {
    case WEIVEL_STANDARD_DESCRIBED_TEXT:
        compare_texts(state, both->path, pointer_at(both->one), pointer_at(both->other));
        break;
    case WEIVEL_STANDARD_DESCRIBED_TEXTS:
    case WEIVEL_STANDARD_DESCRIBED_BYTES:
    case WEIVEL_STANDARD_DESCRIBED_ARRAY:
        compare_lists(state, both);
        break;
    case WEIVEL_STANDARD_DESCRIBED_STRUCT:
        compare_structs(state, both, both->one->place, both->other->place);
        break;
    case WEIVEL_STANDARD_DESCRIBED_POINTER:
        compare_pointers(state, both);
        break;
    case WEIVEL_STANDARD_DESCRIBED_VALUE:
        compare_nodes(state, both->one->place, both->other->place, both->path);
        break;
    case WEIVEL_STANDARD_DESCRIBED_HANDLE:
    case WEIVEL_STANDARD_DESCRIBED_DEFINITION:
        compare_references(state, both);
        break;
    default:
        compare_numbers(state, both);
    }
}

/**
 * A member the answer's `size` does not reach. Only an older caller's may lack one, and only one past the first shape,
 * as which the expected struct's fields are marked.
 */
static void compare_missing(comparing *state, const pair *both) {
    if (state->age != CALLER_OLDER || !both->other->is_past) {
        tell(state, both->path, "lies past the `size` the answered struct states");
    }
}

void compare_fields(comparing *state, const field_list *answered, const field_list *expected,
                    const weivel_json_value *object, const char *path) {
    size_t at;
    for (at = 0; at < weivel_json_object_size(object) && !state->from->failed; at++) {
        const char *name = weivel_json_object_key_at(object, at);
        pair both = {answered, expected, field_named(answered, name), field_named(expected, name),
                     weivel_json_object_value_at(object, at), arena_join(state->from, path, name)};
        if (both.one->is_past) {
            compare_missing(state, &both);
        } else {
            compare_pair(state, &both);
        }
    }
}
