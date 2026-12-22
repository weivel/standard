#ifndef WEIVEL_STANDARD_WIRE_CONTRACT_H
#define WEIVEL_STANDARD_WIRE_CONTRACT_H

#include "weivel/wire.h"

#include <stddef.h>
#include <stdint.h>

/** An index that names nothing. */
#define WIRE_NO_INDEX SIZE_MAX

/** What becomes of a member or a parameter on the wire. */
typedef enum wire_treatment {
    /** It crosses as its kind says. */
    WIRE_CROSSES = 0,
    /** A struct's leading `size`, which is layout: the reader sets its own. */
    WIRE_SIZE_PREFIX = 1,
    /** An answer's storage, which the reader fills with what it allocated. */
    WIRE_STORAGE = 2,
    /** A SIZE another member or parameter names as its count, which crosses before that one's elements. */
    WIRE_COUNT = 3,
    /** A parameter outside every part: the refusal of a release, an answer of an operation never crossing. */
    WIRE_UNUSED = 4
} wire_treatment;

/** A member or a parameter, its names resolved to indices. */
typedef struct wire_field {
    const char *name;
    /** A member's offset in its struct; 0 for a parameter. */
    size_t offset;
    uint32_t kind;
    uint32_t element;
    /** A parameter's role; 0 for a member. */
    uint32_t role;
    uint32_t treatment;
    /** The struct a STRUCT, a POINTER of STRUCT or an ARRAY of STRUCT holds, as an index of the contract's types. */
    size_t type;
    /** The SIZE beside it counting it, as an index among the same struct's members or the same operation's. */
    size_t count;
    /** A HANDLE's type name. */
    const char *handle_type;
    /** For a DEFINITION, the nested description its `type` names. */
    const weivel_standard_description *nested;
    /** For a DESCRIBED_DEFINITION, the DESCRIPTION member beside it its `type` names. */
    size_t description_member;
    /**
     * For an ANSWER naming a release: 1 when what it holds reaches a DEFINITION, a DESCRIPTION or a
     * DESCRIBED_DEFINITION, so it crosses with the id of the held answer before it.
     */
    int holds_definitions;
} wire_field;

typedef struct wire_type {
    const char *name;
    size_t size;
    size_t first_shape;
    /** 1 when the struct begins with its `size`. */
    int sized;
    /** The STORAGE member, or WIRE_NO_INDEX. */
    size_t storage;
    wire_field *fields;
    size_t field_count;
    /** The first member naming a count another member already names, or WIRE_NO_INDEX. */
    size_t shared_count;
    /** 1 when it holds a DESCRIBED_DEFINITION, whose description a decode reads before resolving it. */
    int holds_described;
    /** 1 when it holds, or reaches, a DEFINITION, a DESCRIPTION or a DESCRIBED_DEFINITION. */
    int reaches_definitions;
} wire_type;

typedef struct wire_operation {
    const char *name;
    int crosses;
    int is_release;
    /** 1 for a release of an answer that may hold a definition, which crosses carrying no part. */
    int releases_a_held_answer;
    /** 1 when the operation is named in `borrowing`. */
    int borrows;
    /** The parameters after the context, so `parameters[i]` is what `arguments[i]` points at. */
    wire_field *parameters;
    size_t parameter_count;
    size_t shared_count;
} wire_operation;

struct weivel_standard_wire_contract {
    /** The description as read within its size, every field the standard knows. */
    weivel_standard_description own;
    const weivel_standard_description *description;
    wire_type *types;
    size_t type_count;
    wire_operation *operations;
    size_t operation_count;
    /** One ready contract per nested description, in the order of `own.definitions`. */
    struct weivel_standard_wire_contract **nested;
    size_t nested_count;
    /** 1 when an operation that crosses reaches a DEFINITION, a DESCRIPTION or a DESCRIBED_DEFINITION. */
    int reaches_definitions;
};

/** 1 when the part holds the parameter. */
int weivel_standard_wire_part_holds(const wire_operation *operation, weivel_standard_wire_part part,
                                    const wire_field *parameter);

/** The nested description whose `definition` is `name` among the description's own, or NULL. */
const weivel_standard_description *weivel_standard_wire_nested_named(const weivel_standard_description *description,
                                                                     const char *name);

/**
 * Where an answer or a refusal of `field` keeps the block a decode allocated for it: a tree's storage or its struct's
 * STORAGE member. NULL when it has neither within its size, the block then being the caller's of the decode.
 */
void *weivel_standard_wire_storage_of(const struct weivel_standard_wire_contract *contract, const wire_field *field,
                                      void *answer);

/** Frees the block an answer or a refusal keeps, if any, and leaves its storage NULL. */
void weivel_standard_wire_free_storage_of(const struct weivel_standard_wire_contract *contract,
                                          const wire_field *field, void *answer);

/** 1 for a kind that crosses as a definition: a DEFINITION or a DESCRIBED_DEFINITION. */
int weivel_standard_wire_is_definition_kind(uint32_t kind);

/** The C size of one element of an ARRAY, or of a scalar of `kind`; 0 for a kind no array holds. */
size_t weivel_standard_wire_element_size(const struct weivel_standard_wire_contract *contract, uint32_t kind,
                                         size_t type);

#endif
