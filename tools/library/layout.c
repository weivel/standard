#include "library.h"

#include <stddef.h>

#include "contract_words.h"

#include "weivel/value.h"

typedef struct shown_member {
    const char *name;
    /** The word of its kind, or `function` and `array` for what a text has no kind for. */
    const char *kind;
    size_t offset;
    size_t size;
} shown_member;

typedef struct shown_struct {
    const char *name;
    size_t size;
    const shown_member *members;
    size_t member_count;
} shown_struct;

typedef struct shown_number {
    const char *name;
    unsigned number;
} shown_number;

#define COUNT_OF(array) (sizeof(array) / sizeof((array)[0]))
#define MEMBER(type, member, kind) {#member, kind, offsetof(type, member), sizeof(((type *)0)->member)}
#define STRUCT(type, members) {#type, sizeof(type), members, COUNT_OF(members)}
#define NUMBER(name) {#name, (unsigned)(name)}

static const shown_member VALUE[] = {MEMBER(weivel_standard_value, kind, "u32"),
                                     MEMBER(weivel_standard_value, boolean, "u32"),
                                     MEMBER(weivel_standard_value, number, "f64"),
                                     MEMBER(weivel_standard_value, text, "text"),
                                     MEMBER(weivel_standard_value, length, "size"),
                                     MEMBER(weivel_standard_value, items, "array"),
                                     MEMBER(weivel_standard_value, entries, "array"),
                                     MEMBER(weivel_standard_value, count, "size")};
static const shown_member ENTRY[] = {MEMBER(weivel_standard_entry, key, "text"),
                                     MEMBER(weivel_standard_entry, key_length, "size"),
                                     MEMBER(weivel_standard_entry, value, "value")};
static const shown_member TREE[] = {MEMBER(weivel_standard_value_tree, size, "u32"),
                                    MEMBER(weivel_standard_value_tree, root, "value"),
                                    MEMBER(weivel_standard_value_tree, storage, "storage")};
static const shown_member DESCRIPTION[] = {MEMBER(weivel_standard_description, size, "u32"),
                                           MEMBER(weivel_standard_description, definition, "text"),
                                           MEMBER(weivel_standard_description, types, "array"),
                                           MEMBER(weivel_standard_description, type_count, "size"),
                                           MEMBER(weivel_standard_description, enums, "array"),
                                           MEMBER(weivel_standard_description, enum_count, "size"),
                                           MEMBER(weivel_standard_description, operations, "array"),
                                           MEMBER(weivel_standard_description, operation_count, "size"),
                                           MEMBER(weivel_standard_description, blocking, "texts"),
                                           MEMBER(weivel_standard_description, blocking_count, "size"),
                                           MEMBER(weivel_standard_description, definitions, "array"),
                                           MEMBER(weivel_standard_description, definition_count, "size"),
                                           MEMBER(weivel_standard_description, borrowing, "texts"),
                                           MEMBER(weivel_standard_description, borrowing_count, "size"),
                                           MEMBER(weivel_standard_description, cancels, "array"),
                                           MEMBER(weivel_standard_description, cancel_count, "size"),
                                           MEMBER(weivel_standard_description, revision, "u32")};
static const shown_member TYPE[] = {MEMBER(weivel_standard_described_type, name, "text"),
                                    MEMBER(weivel_standard_described_type, size, "size"),
                                    MEMBER(weivel_standard_described_type, first_shape, "size"),
                                    MEMBER(weivel_standard_described_type, members, "array"),
                                    MEMBER(weivel_standard_described_type, member_count, "size")};
static const shown_member DESCRIBED_MEMBER[] = {MEMBER(weivel_standard_described_member, name, "text"),
                                                MEMBER(weivel_standard_described_member, offset, "size"),
                                                MEMBER(weivel_standard_described_member, size, "size"),
                                                MEMBER(weivel_standard_described_member, kind, "u32"),
                                                MEMBER(weivel_standard_described_member, element, "u32"),
                                                MEMBER(weivel_standard_described_member, type, "text"),
                                                MEMBER(weivel_standard_described_member, count, "text"),
                                                MEMBER(weivel_standard_described_member, release, "text")};
static const shown_member DESCRIBED_ENUM[] = {MEMBER(weivel_standard_described_enum, name, "text"),
                                              MEMBER(weivel_standard_described_enum, entries, "array"),
                                              MEMBER(weivel_standard_described_enum, entry_count, "size")};
static const shown_member ENUM_ENTRY[] = {MEMBER(weivel_standard_described_enum_entry, name, "text"),
                                          MEMBER(weivel_standard_described_enum_entry, number, "u32")};
static const shown_member OPERATION[] = {MEMBER(weivel_standard_described_operation, name, "text"),
                                         MEMBER(weivel_standard_described_operation, offset, "size"),
                                         MEMBER(weivel_standard_described_operation, returns, "u32"),
                                         MEMBER(weivel_standard_described_operation, parameters, "array"),
                                         MEMBER(weivel_standard_described_operation, parameter_count, "size")};
static const shown_member PARAMETER[] = {MEMBER(weivel_standard_described_parameter, name, "text"),
                                         MEMBER(weivel_standard_described_parameter, kind, "u32"),
                                         MEMBER(weivel_standard_described_parameter, role, "u32"),
                                         MEMBER(weivel_standard_described_parameter, element, "u32"),
                                         MEMBER(weivel_standard_described_parameter, type, "text"),
                                         MEMBER(weivel_standard_described_parameter, count, "text"),
                                         MEMBER(weivel_standard_described_parameter, release, "text")};
static const shown_member CANCEL[] = {MEMBER(weivel_standard_described_cancel, operation, "text"),
                                      MEMBER(weivel_standard_described_cancel, cancelled, "text"),
                                      MEMBER(weivel_standard_described_cancel, copies, "array"),
                                      MEMBER(weivel_standard_described_cancel, copy_count, "size")};
static const shown_member COPY[] = {MEMBER(weivel_standard_described_copy, to, "text"),
                                    MEMBER(weivel_standard_described_copy, from, "text")};

static const shown_struct STRUCTS[] = {STRUCT(weivel_standard_value, VALUE),
                                       STRUCT(weivel_standard_entry, ENTRY),
                                       STRUCT(weivel_standard_value_tree, TREE),
                                       STRUCT(weivel_standard_description, DESCRIPTION),
                                       STRUCT(weivel_standard_described_type, TYPE),
                                       STRUCT(weivel_standard_described_member, DESCRIBED_MEMBER),
                                       STRUCT(weivel_standard_described_enum, DESCRIBED_ENUM),
                                       STRUCT(weivel_standard_described_enum_entry, ENUM_ENTRY),
                                       STRUCT(weivel_standard_described_operation, OPERATION),
                                       STRUCT(weivel_standard_described_parameter, PARAMETER),
                                       STRUCT(weivel_standard_described_cancel, CANCEL),
                                       STRUCT(weivel_standard_described_copy, COPY)};

static const shown_number NUMBERS[] = {NUMBER(WEIVEL_STATUS_OK),
                                       NUMBER(WEIVEL_STATUS_NONE),
                                       NUMBER(WEIVEL_STATUS_MALFORMED),
                                       NUMBER(WEIVEL_STATUS_REFUSED),
                                       NUMBER(WEIVEL_STATUS_OUT_OF_MEMORY),
                                       NUMBER(WEIVEL_STATUS_OUTCOME_UNKNOWN),
                                       NUMBER(WEIVEL_STANDARD_VALUE_NONE),
                                       NUMBER(WEIVEL_STANDARD_VALUE_NULL),
                                       NUMBER(WEIVEL_STANDARD_VALUE_BOOLEAN),
                                       NUMBER(WEIVEL_STANDARD_VALUE_NUMBER),
                                       NUMBER(WEIVEL_STANDARD_VALUE_TEXT),
                                       NUMBER(WEIVEL_STANDARD_VALUE_LIST),
                                       NUMBER(WEIVEL_STANDARD_VALUE_RECORD)};

static void put_struct(written_text *text, const shown_struct *shown) {
    size_t at;
    written_put(text, "struct %s %lu\n", shown->name, (unsigned long)shown->size);
    for (at = 0; at < shown->member_count; at++) {
        const shown_member *member = &shown->members[at];
        written_put(text, "member %s %s %s %lu %lu\n", shown->name, member->name, member->kind,
                    (unsigned long)member->offset, (unsigned long)member->size);
    }
}

/** The number each kind, role and return is stored as, which a text says by its word. */
static void put_words(written_text *text, const char *what, const char *const *words, size_t count) {
    size_t at;
    for (at = 0; at < count; at++) {
        written_put(text, "%s %s %lu\n", what, words[at], (unsigned long)at);
    }
}

int library_layout_of_the_standard(written_text *text) {
    size_t at;
    for (at = 0; at < COUNT_OF(STRUCTS); at++) {
        put_struct(text, &STRUCTS[at]);
    }
    for (at = 0; at < COUNT_OF(NUMBERS); at++) {
        written_put(text, "number %s %u\n", NUMBERS[at].name, NUMBERS[at].number);
    }
    put_words(text, "kind", weivel_standard_kind_words, COUNT_OF(weivel_standard_kind_words));
    put_words(text, "role", weivel_standard_role_words, COUNT_OF(weivel_standard_role_words));
    put_words(text, "return", weivel_standard_return_words, COUNT_OF(weivel_standard_return_words));
    return !text->failed;
}

static void put_type(written_text *text, const weivel_standard_described_type *type) {
    size_t at;
    written_put(text, "struct %s %lu %lu\n", type->name, (unsigned long)type->size, (unsigned long)type->first_shape);
    for (at = 0; at < type->member_count; at++) {
        const weivel_standard_described_member *member = &type->members[at];
        written_put(text, "member %s %s %s %lu %lu\n", type->name, member->name,
                    weivel_standard_kind_words[member->kind], (unsigned long)member->offset,
                    (unsigned long)member->size);
    }
}

static void put_enum(written_text *text, const weivel_standard_described_enum *described) {
    size_t at;
    for (at = 0; at < described->entry_count; at++) {
        written_put(text, "entry %s %s %lu\n", described->name, described->entries[at].name,
                    (unsigned long)described->entries[at].number);
    }
}

static void put_definition(written_text *text, const weivel_standard_description *description) {
    size_t at;
    written_put(text, "definition %s\n", description->definition);
    for (at = 0; at < description->type_count; at++) {
        put_type(text, &description->types[at]);
    }
    for (at = 0; at < description->enum_count; at++) {
        put_enum(text, &description->enums[at]);
    }
    for (at = 0; at < description->operation_count; at++) {
        written_put(text, "operation %s %s %lu\n", description->definition, description->operations[at].name,
                    (unsigned long)description->operations[at].offset);
    }
    for (at = 0; at < description->definition_count; at++) {
        put_definition(text, description->definitions[at]);
    }
}

int library_layout(const weivel_standard_contracts *contracts, written_text *text) {
    size_t count = 0;
    const weivel_standard_contract *all = weivel_standard_contracts_all(contracts, &count);
    size_t at;
    for (at = 0; at < count; at++) {
        written_put(text, "contract %s\n", all[at].id);
        put_definition(text, all[at].description);
    }
    return !text->failed;
}
