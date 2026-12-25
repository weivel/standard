#include "contract_reading.h"

#include "allocation.h"
#include "contract_words.h"
#include "patterns.h"
#include "report.h"
#include "same_text.h"

#include "weivel/contracts.h"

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

/** The words one column knows. `none` is one of them only where `with_none` names those that make sense beside it. */
typedef struct known_words {
    int (*read)(const char *word, uint32_t *number);
    const char *const *words;
    size_t count;
    const char *with_none;
} known_words;

#define COUNT_OF(array) (sizeof(array) / sizeof((array)[0]))

static const known_words KINDS = {weivel_standard_kind_of_word, weivel_standard_kind_words,
                                  COUNT_OF(weivel_standard_kind_words), NULL};
static const known_words ELEMENTS = {weivel_standard_kind_of_word, weivel_standard_kind_words,
                                     COUNT_OF(weivel_standard_kind_words),
                                     "none, struct, value, u32, u64, i64, f64, size"};
static const known_words ROLES = {weivel_standard_role_of_word, weivel_standard_role_words,
                                  COUNT_OF(weivel_standard_role_words), NULL};
static const known_words RETURNS = {weivel_standard_return_of_word, weivel_standard_return_words,
                                    COUNT_OF(weivel_standard_return_words), NULL};

/* The lines, and what their columns hold. */

const contract_line *contract_next_line(const contract_reading *state) {
    return state->at < state->text.line_count ? &state->text.lines[state->at] : NULL;
}

const contract_line *contract_take_line(contract_reading *state, contract_word word) {
    const contract_line *line = contract_next_line(state);
    if (line == NULL || line->word != word) {
        return NULL;
    }
    state->at++;
    return line;
}

/** How many of the lines from here to the next one of depth 0 begin with `word`. */
static size_t count_below(const contract_reading *state, contract_word word) {
    size_t count = 0;
    size_t at;
    for (at = state->at; at < state->text.line_count && state->text.lines[at].depth > 0; at++) {
        count += state->text.lines[at].word == word;
    }
    return count;
}

/** How many lines beginning with `word` stand from here through the parts that begin with `part`. */
static size_t count_through(const contract_reading *state, contract_word part, contract_word word) {
    size_t count = 0;
    size_t at;
    for (at = state->at;
         at < state->text.line_count && (state->text.lines[at].depth > 0 || state->text.lines[at].word == part); at++) {
        count += state->text.lines[at].word == word;
    }
    return count;
}

int contract_take_items(contract_reading *state, size_t count, size_t size, void **items) {
    *items = count == 0 ? NULL : state->take(state->context, count, size);
    return count == 0 || *items != NULL || contract_text_out_of_memory(&state->text);
}

int contract_refuse_line(contract_reading *state, const contract_line *line, const char *what, const char *word,
                         const char *fix) {
    return contract_text_refuse(&state->text, WEIVEL_STANDARD_REFUSAL_INVALID_VALUE, line->number, what, word, fix);
}

int contract_refuse_twice(contract_reading *state, const contract_line *line, const char *name) {
    return contract_text_refuse(&state->text, WEIVEL_STANDARD_REFUSAL_DUPLICATE, line->number,
                                "gives `%s`, which was given before it", name, "give `%s` once");
}

int contract_refuse_misplaced(contract_reading *state) {
    const contract_line *line = contract_next_line(state);
    if (line == NULL) {
        return contract_refuse_line(state, &state->text.lines[state->text.line_count - 1],
                                    "is the last of a contract without its definition", NULL,
                                    "write the contract's definition below the line that says where its table is from");
    }
    return contract_refuse_line(state, line, "holds `%s` where the form has no place for it", line->columns[0],
                                "write `%s` where its place is: a definition's operations first, then its structs, then "
                                "its enums, and every other line below the one it says something of");
}

int contract_read_name(contract_reading *state, const contract_line *line, size_t column, const char **name) {
    *name = line->columns[column];
    return weivel_standard_matches_identifier(*name, strlen(*name)) ||
           contract_refuse_line(state, line, "holds `%s` where a name is needed", *name,
                                "write a name of letters, digits and underscores that begins with no digit, not `%s`");
}

/** A name that may be none, written `-`. */
static int read_optional_name(contract_reading *state, const contract_line *line, size_t column, const char **name) {
    if (same_text(line->columns[column], "-")) {
        *name = NULL;
        return 1;
    }
    return contract_read_name(state, line, column, name);
}

/** A path is names joined by dots; the check of the description resolves it. */
static int read_path(contract_reading *state, const contract_line *line, size_t column, const char **path) {
    const char *at = line->columns[column];
    size_t length = strcspn(at, ".");
    *path = at;
    while (weivel_standard_matches_identifier(at, length)) {
        if (at[length] == '\0') {
            return 1;
        }
        at += length + 1;
        length = strcspn(at, ".");
    }
    return contract_refuse_line(state, line, "holds `%s` where a path is needed", *path,
                                "write an input's name and the members leading on from it, joined by dots, not `%s`");
}

int contract_read_id(contract_reading *state, const contract_line *line, const char **id) {
    *id = line->columns[1];
    return weivel_standard_matches_capability_id(*id, strlen(*id)) ||
           contract_refuse_line(state, line, "holds `%s` where a contract's id is needed", *id,
                                "write an id of lowercase words joined by single hyphens or dots, not `%s`");
}

static int read_number(contract_reading *state, const contract_line *line, size_t column, uint32_t *number) {
    return contract_number(line->columns[column], number) ||
           contract_refuse_line(state, line, "holds `%s` where a number is needed", line->columns[column],
                                "write a whole number up to 4294967295, without a sign or a leading zero, not `%s`");
}

int contract_read_revision(contract_reading *state, const contract_line *line, uint32_t *revision) {
    return read_number(state, line, 2, revision) &&
           (*revision > 0 || contract_refuse_line(state, line, "says revision 0, and the first revision is 1", NULL,
                                                  "write the revision the contract is at, from 1"));
}

static int refuse_word(contract_reading *state, const contract_line *line, size_t column, const known_words *known) {
    char *words = known->with_none != NULL ? weivel_standard_format_text("%s", known->with_none)
                                           : weivel_standard_words_but_none(known->words, known->count);
    char *fix = words == NULL ? NULL
                              : weivel_standard_format_text("write one of %s in place of `%%s`, or update the program "
                                                            "that reads the text", words);
    int refused = fix == NULL ? contract_text_out_of_memory(&state->text)
                              : contract_refuse_line(state, line, "holds `%s`, which form 1 does not know there",
                                                     line->columns[column], fix);
    weivel_standard_memory_release(fix);
    weivel_standard_memory_release(words);
    return refused;
}

static int read_word(contract_reading *state, const contract_line *line, size_t column, const known_words *known,
                     uint32_t *number) {
    int is_known = known->read(line->columns[column], number) && (known->with_none != NULL || *number != 0);
    return is_known || refuse_word(state, line, column, known);
}

/** A part names the definition it is of, so one moved below another is found. */
static int belongs_to(contract_reading *state, const contract_line *line, const description_t *description) {
    return strcmp(line->columns[1], description->definition) == 0 ||
           contract_refuse_line(state, line, "belongs to `%s`, and stands below another definition", line->columns[1],
                                "move the line below the definition `%s`");
}

/** A longer list of names is looked up by a hash of each, since comparing every two costs a text of many names dear. */
#define COMPARED_ONE_BY_ONE 16u

/** The names a list held so far: `slots`, a power of two of them, for a long list, and none for a short one. */
typedef struct seen_names {
    const char **slots;
    size_t slot_count;
} seen_names;

static int see_names(contract_reading *state, size_t count, seen_names *seen) {
    void *slots = NULL;
    seen->slots = NULL;
    seen->slot_count = 1;
    if (count <= COMPARED_ONE_BY_ONE) {
        return 1;
    }
    while (seen->slot_count < 2 * count) {
        seen->slot_count *= 2;
    }
    if (!contract_take_items(state, seen->slot_count, sizeof *seen->slots, &slots)) {
        return 0;
    }
    seen->slots = slots;
    return 1;
}

static size_t hash_of(const char *name) {
    uint32_t hash = 2166136261u;
    for (; *name != '\0'; name++) {
        hash = (hash ^ (unsigned char)*name) * 16777619u;
    }
    return hash ^ (hash >> 15);
}

/** Whether one of the `count` items before, each beginning with its name, has `name`, which is seen from now on. */
static int is_seen(const seen_names *seen, const void *items, size_t stride, size_t count, const char *name) {
    size_t at;
    if (seen->slots != NULL) {
        at = hash_of(name) & (seen->slot_count - 1);
        while (seen->slots[at] != NULL) {
            if (strcmp(seen->slots[at], name) == 0) {
                return 1;
            }
            at = (at + 1) & (seen->slot_count - 1);
        }
        seen->slots[at] = name;
        return 0;
    }
    for (at = 0; at < count; at++) {
        if (same_text(*(const char *const *)(const void *)((const char *)items + at * stride), name)) {
            return 1;
        }
    }
    return 0;
}

/* Operations. */

static int read_parameter(contract_reading *state, const contract_line *line, parameter_t *parameter) {
    return contract_read_name(state, line, 1, &parameter->name) && read_word(state, line, 2, &KINDS, &parameter->kind) &&
           read_word(state, line, 3, &ROLES, &parameter->role) &&
           read_word(state, line, 4, &ELEMENTS, &parameter->element) &&
           read_optional_name(state, line, 5, &parameter->type) &&
           read_optional_name(state, line, 6, &parameter->count) &&
           read_optional_name(state, line, 7, &parameter->release);
}

static int read_parameters(contract_reading *state, operation_t *operation) {
    void *items = NULL;
    parameter_t *parameters;
    const contract_line *line;
    size_t count = count_below(state, CONTRACT_WORD_PARAMETER);
    seen_names seen;
    if (!contract_take_items(state, count, sizeof *parameters, &items) || !see_names(state, count, &seen)) {
        return 0;
    }
    parameters = items;
    operation->parameters = parameters;
    while ((line = contract_take_line(state, CONTRACT_WORD_PARAMETER)) != NULL) {
        parameter_t *parameter = &parameters[operation->parameter_count];
        if (!read_parameter(state, line, parameter)) {
            return 0;
        }
        if (is_seen(&seen, parameters, sizeof *parameters, operation->parameter_count, parameter->name)) {
            return contract_refuse_twice(state, line, parameter->name);
        }
        operation->parameter_count++;
    }
    return 1;
}

static int read_copies(contract_reading *state, cancel_t *cancel) {
    void *copies = NULL;
    const contract_line *line;
    if (!contract_take_items(state, count_below(state, CONTRACT_WORD_COPY), sizeof(copy_t), &copies)) {
        return 0;
    }
    cancel->copies = copies;
    while ((line = contract_take_line(state, CONTRACT_WORD_COPY)) != NULL) {
        copy_t *copy = (copy_t *)copies + cancel->copy_count;
        if (!read_path(state, line, 1, &copy->to) || !read_path(state, line, 2, &copy->from)) {
            return 0;
        }
        cancel->copy_count++;
    }
    return 1;
}

/** Room for as many items as the operations from here have lines of `word`. */
static int take_facts(contract_reading *state, contract_word word, size_t size, void **items) {
    return contract_take_items(state, count_through(state, CONTRACT_WORD_OPERATION, word), size, items);
}

static int read_cancel(contract_reading *state, const contract_line *line, const char *operation, cancel_t *cancel) {
    cancel->operation = operation;
    return contract_read_name(state, line, 1, &cancel->cancelled) && read_copies(state, cancel);
}

/** The arrays the facts of a description's operations are gathered into, which the description then points at. */
typedef struct operation_facts {
    void *borrowing;
    void *blocking;
    void *cancels;
} operation_facts;

static int read_facts(contract_reading *state, description_t *description, const operation_facts *facts,
                      const char *operation) {
    const contract_line *line;
    if (contract_take_line(state, CONTRACT_WORD_BORROWS) != NULL) {
        ((const char **)facts->borrowing)[description->borrowing_count++] = operation;
    }
    if (contract_take_line(state, CONTRACT_WORD_BLOCKS) != NULL) {
        ((const char **)facts->blocking)[description->blocking_count++] = operation;
    }
    line = contract_take_line(state, CONTRACT_WORD_CANCELS);
    return line == NULL ||
           read_cancel(state, line, operation, (cancel_t *)facts->cancels + description->cancel_count++);
}

static int read_operation(contract_reading *state, const contract_line *line, const description_t *description,
                          const seen_names *seen, operation_t *operation) {
    if (!belongs_to(state, line, description) || !contract_read_name(state, line, 2, &operation->name) ||
        !read_word(state, line, 3, &RETURNS, &operation->returns)) {
        return 0;
    }
    if (is_seen(seen, description->operations, sizeof *operation, description->operation_count, operation->name)) {
        return contract_refuse_twice(state, line, operation->name);
    }
    return read_parameters(state, operation);
}

static int read_operations(contract_reading *state, description_t *description) {
    void *operations = NULL;
    operation_facts facts = {NULL, NULL, NULL};
    seen_names seen;
    const contract_line *line;
    if (!see_names(state, count_through(state, CONTRACT_WORD_OPERATION, CONTRACT_WORD_OPERATION), &seen) ||
        !take_facts(state, CONTRACT_WORD_OPERATION, sizeof(operation_t), &operations) ||
        !take_facts(state, CONTRACT_WORD_BORROWS, sizeof(const char *), &facts.borrowing) ||
        !take_facts(state, CONTRACT_WORD_BLOCKS, sizeof(const char *), &facts.blocking) ||
        !take_facts(state, CONTRACT_WORD_CANCELS, sizeof(cancel_t), &facts.cancels)) {
        return 0;
    }
    description->operations = operations;
    description->borrowing = facts.borrowing;
    description->blocking = facts.blocking;
    description->cancels = facts.cancels;
    while ((line = contract_take_line(state, CONTRACT_WORD_OPERATION)) != NULL) {
        operation_t *operation = (operation_t *)operations + description->operation_count;
        if (!read_operation(state, line, description, &seen, operation) ||
            !read_facts(state, description, &facts, operation->name)) {
            return 0;
        }
        description->operation_count++;
    }
    return 1;
}

/* Structs. */

static int read_member(contract_reading *state, const contract_line *line, member_t *member) {
    return contract_read_name(state, line, 1, &member->name) && read_word(state, line, 2, &KINDS, &member->kind) &&
           read_word(state, line, 3, &ELEMENTS, &member->element) &&
           read_optional_name(state, line, 4, &member->type) && read_optional_name(state, line, 5, &member->count) &&
           read_optional_name(state, line, 6, &member->release);
}

static int read_members(contract_reading *state, type_t *type) {
    void *items = NULL;
    member_t *members;
    const contract_line *line;
    size_t count = count_below(state, CONTRACT_WORD_MEMBER);
    seen_names seen;
    if (!contract_take_items(state, count, sizeof *members, &items) || !see_names(state, count, &seen)) {
        return 0;
    }
    members = items;
    type->members = members;
    while ((line = contract_take_line(state, CONTRACT_WORD_MEMBER)) != NULL) {
        member_t *member = &members[type->member_count];
        if (!read_member(state, line, member)) {
            return 0;
        }
        if (is_seen(&seen, members, sizeof *members, type->member_count, member->name)) {
            return contract_refuse_twice(state, line, member->name);
        }
        type->member_count++;
    }
    return 1;
}

static int begins_with_its_size(const type_t *type) {
    return type->member_count > 0 && type->members[0].kind == WEIVEL_STANDARD_DESCRIBED_U32 &&
           strcmp(type->members[0].name, "size") == 0;
}

/** Whether a struct is sized can be read off its first member, so a text saying otherwise was put together wrongly. */
static int check_sized(contract_reading *state, const contract_line *line, const type_t *type, int *is_sized) {
    *is_sized = strcmp(line->columns[3], "sized") == 0;
    if (!*is_sized && strcmp(line->columns[3], "unsized") != 0) {
        return contract_refuse_line(state, line, "holds `%s` where `sized` or `unsized` is needed", line->columns[3],
                                    "write `sized` or `unsized`, not `%s`");
    }
    return *is_sized == begins_with_its_size(type) ||
           contract_refuse_line(state, line, "says `%s`, and the struct's first member says otherwise",
                                line->columns[3], "begin a sized struct, and no other, with the member `size` of kind "
                                                  "u32");
}

static int read_first_shape(contract_reading *state, const contract_line *line, type_t *type) {
    uint32_t members = 0;
    int is_sized = 0;
    if (!check_sized(state, line, type, &is_sized) || !read_number(state, line, 4, &members)) {
        return 0;
    }
    type->first_shape = members;
    return (is_sized ? members >= 1 && members <= type->member_count : members == 0) ||
           contract_refuse_line(state, line, "says the first shape holds %s members, which the struct cannot",
                                line->columns[4],
                                "count the members of a sized struct's first shape, and write 0 for an unsized one, "
                                "not `%s`");
}

/** Whether no line of the part just read is left, so what the part counts is not blamed for a line out of place. */
static int ends_here(contract_reading *state) {
    const contract_line *line = contract_next_line(state);
    return line == NULL || line->depth == 0 || contract_refuse_misplaced(state);
}

static int read_struct(contract_reading *state, const contract_line *line, const description_t *description,
                       const seen_names *seen, type_t *type) {
    if (!belongs_to(state, line, description) || !contract_read_name(state, line, 2, &type->name)) {
        return 0;
    }
    if (is_seen(seen, description->types, sizeof *type, description->type_count, type->name)) {
        return contract_refuse_twice(state, line, type->name);
    }
    return read_members(state, type) && ends_here(state) && read_first_shape(state, line, type);
}

static int read_structs(contract_reading *state, description_t *description) {
    size_t count = count_through(state, CONTRACT_WORD_STRUCT, CONTRACT_WORD_STRUCT);
    void *types = NULL;
    seen_names seen;
    const contract_line *line;
    if (count > WEIVEL_STANDARD_CONTRACT_STRUCT_LIMIT) {
        return contract_refuse_line(state, contract_next_line(state), "begins more structs than a definition may hold",
                                    NULL, "split the contract into several");
    }
    if (!contract_take_items(state, count, sizeof(type_t), &types) || !see_names(state, count, &seen)) {
        return 0;
    }
    description->types = types;
    while ((line = contract_take_line(state, CONTRACT_WORD_STRUCT)) != NULL) {
        if (!read_struct(state, line, description, &seen, (type_t *)types + description->type_count)) {
            return 0;
        }
        description->type_count++;
    }
    return 1;
}

/* Enums. */

static int read_entries(contract_reading *state, enum_t *described) {
    void *items = NULL;
    entry_t *entries;
    const contract_line *line;
    size_t count = count_below(state, CONTRACT_WORD_ENTRY);
    seen_names seen;
    if (!contract_take_items(state, count, sizeof *entries, &items) || !see_names(state, count, &seen)) {
        return 0;
    }
    entries = items;
    described->entries = entries;
    while ((line = contract_take_line(state, CONTRACT_WORD_ENTRY)) != NULL) {
        entry_t *entry = &entries[described->entry_count];
        if (!contract_read_name(state, line, 1, &entry->name) || !read_number(state, line, 2, &entry->number)) {
            return 0;
        }
        if (is_seen(&seen, entries, sizeof *entries, described->entry_count, entry->name)) {
            return contract_refuse_twice(state, line, entry->name);
        }
        described->entry_count++;
    }
    return 1;
}

static int read_enum(contract_reading *state, const contract_line *line, const description_t *description,
                     const seen_names *seen, enum_t *described) {
    if (!belongs_to(state, line, description) || !contract_read_name(state, line, 2, &described->name)) {
        return 0;
    }
    if (is_seen(seen, description->enums, sizeof *described, description->enum_count, described->name)) {
        return contract_refuse_twice(state, line, described->name);
    }
    return read_entries(state, described);
}

static int read_enums(contract_reading *state, description_t *description) {
    size_t count = count_through(state, CONTRACT_WORD_ENUM, CONTRACT_WORD_ENUM);
    void *enums = NULL;
    seen_names seen;
    const contract_line *line;
    if (!contract_take_items(state, count, sizeof(enum_t), &enums) || !see_names(state, count, &seen)) {
        return 0;
    }
    description->enums = enums;
    while ((line = contract_take_line(state, CONTRACT_WORD_ENUM)) != NULL) {
        if (!read_enum(state, line, description, &seen, (enum_t *)enums + description->enum_count)) {
            return 0;
        }
        description->enum_count++;
    }
    return 1;
}

/* A definition. */

/** The contract a nested definition was copied from: a plugin is held to its revision. */
static int read_origin(contract_reading *state, contract_definition *definition, int is_nested) {
    const contract_line *line = contract_take_line(state, CONTRACT_WORD_OF);
    if (line == NULL) {
        return 1;
    }
    if (!is_nested) {
        return contract_refuse_line(state, line, "says of which contract the contract's own definition is", NULL,
                                    "write `of` below nested definitions only");
    }
    return contract_read_id(state, line, &definition->origin) &&
           contract_read_revision(state, line, &definition->description->revision);
}

static int holds_every_member_in_first_shape(const description_t *description) {
    size_t at;
    for (at = 0; at < description->type_count; at++) {
        const type_t *type = &description->types[at];
        if (strcmp(type->name, description->definition) == 0) {
            return type->first_shape == type->member_count;
        }
    }
    return 1;
}

static int check_operations_in_first_shape(contract_reading *state, size_t begun,
                                           const contract_definition *definition) {
    const contract_line *line = &state->text.lines[begun];
    size_t counted = definition->operations_in_first_shape;
    if (counted > definition->description->operation_count) {
        return contract_refuse_line(state, line, "says the first shape holds %s operations, more than there are",
                                    line->columns[2], "count the operations of the first shape, not `%s`");
    }
    return counted == 0 || holds_every_member_in_first_shape(definition->description) ||
           contract_refuse_line(state, line, "counts operations into a first shape that ends before them", NULL,
                                "count every member of the definition's struct into its first shape");
}

int contract_read_definition(contract_reading *state, contract_definition *definition, int is_nested) {
    size_t begun = state->at;
    const contract_line *line = contract_take_line(state, CONTRACT_WORD_DEFINITION);
    void *taken = NULL;
    description_t *description;
    uint32_t operations = 0;
    if (line == NULL) {
        return contract_refuse_misplaced(state);
    }
    if (!contract_take_items(state, 1, sizeof *description, &taken)) {
        return 0;
    }
    description = taken;
    description->size = (uint32_t)sizeof *description;
    definition->description = description;
    definition->line = line->number;
    if (!contract_read_name(state, line, 1, &description->definition) || !read_number(state, line, 2, &operations) ||
        !read_origin(state, definition, is_nested) || !read_operations(state, description) ||
        !read_structs(state, description) || !read_enums(state, description)) {
        return 0;
    }
    line = contract_next_line(state);
    if (line != NULL && line->word != CONTRACT_WORD_DEFINITION && line->word != CONTRACT_WORD_CONTRACT) {
        return contract_refuse_misplaced(state);
    }
    definition->operations_in_first_shape = operations;
    definition->lines = state->at - begun;
    return check_operations_in_first_shape(state, begun, definition);
}
