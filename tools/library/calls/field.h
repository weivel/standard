#ifndef WEIVEL_CALLS_FIELD_H
#define WEIVEL_CALLS_FIELD_H

/**
 * @file
 * A struct's members and an operation's parameters seen as one thing: named fields, each with its kind and the place
 * its value lies at. What fills a field from JSON and what compares one need not know which of the two it is.
 */

#include "arena.h"
#include "weivel/description.h"

/** How old the caller is that the tool stands in for: which structs it knows and how large each is. */
typedef enum caller_age { CALLER_TODAY, CALLER_OLDER, CALLER_NEWER } caller_age;

/** What a newer caller has of every struct beyond this one's end. */
#define NEWER_BYTES 16u

typedef struct field {
    const char *name;
    uint32_t kind;
    uint32_t element;
    /** A weivel_standard_described_role, or 0 for a member. */
    uint32_t role;
    const char *type;
    const char *count;
    const char *release;
    void *place;
    /** For an answer or a refusal, where the pointer handed to the operation lies. */
    void **handed;
    /** Whether a caller of the age asked for has no such member. */
    int is_past;
} field;

typedef struct field_list {
    const weivel_standard_description *description;
    field *fields;
    size_t count;
} field_list;

/** The members of the struct `type` at `base`; 0 when memory ran out. */
int fields_of_struct(arena *from, const weivel_standard_description *description,
                     const weivel_standard_described_type *type, void *base, caller_age age, field_list *fields);

/** The parameters after the context, the value of each lying at the place of the same number. */
int fields_of_parameters(arena *from, const weivel_standard_description *description,
                         const weivel_standard_described_operation *operation, void **places, field_list *fields);

/** What an array or a pointer holds at `place`, as a field of its own. */
field field_of_element(const field *holder, void *place);

/** The field named `name`, or NULL. */
const field *field_named(const field_list *fields, const char *name);

/** Whether the field counts another one of the list, so nobody writes it. */
int field_is_count(const field_list *fields, const field *asked);

/** Whether the field is one nobody but the library reads: a context, a storage, or the `size` a struct begins with. */
int field_is_hidden(const field_list *fields, const field *asked);

size_t field_count_of(const field_list *fields, const field *counted);

const weivel_standard_described_type *type_named(const weivel_standard_description *description, const char *name);
const weivel_standard_description *nested_named(const weivel_standard_description *description, const char *name);

/** Whether the struct holds or leads to a handle or a table, so an answer of it is to be walked; marks the way there. */
int type_leads_to_a_reference(arena *from, const weivel_standard_description *description, const char *name);

/** The place of the operation `name` in the description, or its operation_count. */
size_t operation_named(const weivel_standard_description *description, const char *name);

/** How many bytes one item of an array of `element` takes. */
size_t element_size(const weivel_standard_description *description, uint32_t element, const char *type);

int struct_is_sized(const weivel_standard_described_type *type);

/** How much of the struct a caller of `age` has. */
size_t struct_held(const weivel_standard_described_type *type, caller_age age);

/** An empty struct as a caller of `age` hands it in, its `size` set and guard bytes behind it; NULL without memory. */
void *struct_empty(arena *from, const weivel_standard_described_type *type, caller_age age);

/** Whether the guard bytes, and what only a newer caller has, are as struct_empty left them. */
int struct_is_kept_within(const weivel_standard_described_type *type, const void *base, caller_age age);

/** Whether every member the caller has is empty, but its `size`, which still says what the caller set. */
int struct_is_empty(const weivel_standard_described_type *type, const void *base, caller_age age);

#endif
