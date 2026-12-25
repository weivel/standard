#include "written.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "contract_words.h"
#include "sized.h"

void written_put(written_text *text, const char *format, ...) {
    va_list arguments;
    int length;
    size_t needed;
    if (text->failed) {
        return;
    }
    va_start(arguments, format);
    length = vsnprintf(NULL, 0, format, arguments);
    va_end(arguments);
    needed = text->length + (size_t)(length < 0 ? 0 : length) + 1;
    if (needed > text->capacity) {
        char *grown = weivel_standard_memory_reallocate(text->bytes, needed * 2);
        if (grown != NULL) {
            text->bytes = grown;
            text->capacity = needed * 2;
        }
    }
    if (length < 0 || needed > text->capacity) {
        text->failed = 1;
        return;
    }
    va_start(arguments, format);
    vsnprintf(text->bytes + text->length, text->capacity - text->length, format, arguments);
    va_end(arguments);
    text->length += (size_t)length;
}

void written_release(written_text *text) {
    weivel_standard_memory_release(text->bytes);
    memset(text, 0, sizeof *text);
}

static const char *or_dash(const char *text) {
    return text == NULL ? "-" : text;
}

static int is_named(const char *const *names, size_t count, const char *name) {
    size_t at;
    for (at = 0; at < count; at++) {
        if (strcmp(names[at], name) == 0) {
            return 1;
        }
    }
    return 0;
}

static void put_cancels(written_text *text, const weivel_standard_description *description, const char *operation) {
    size_t at;
    size_t copy;
    for (at = 0; at < description->cancel_count; at++) {
        const weivel_standard_described_cancel *cancel = &description->cancels[at];
        if (strcmp(cancel->operation, operation) != 0) {
            continue;
        }
        written_put(text, "  cancels %s\n", cancel->cancelled);
        for (copy = 0; copy < cancel->copy_count; copy++) {
            written_put(text, "    copy %s %s\n", cancel->copies[copy].to, cancel->copies[copy].from);
        }
    }
}

static void put_operation(written_text *text, const weivel_standard_description *description,
                          const weivel_standard_described_operation *operation) {
    size_t at;
    written_put(text, "operation %s %s %s\n", description->definition, operation->name,
               weivel_standard_return_words[operation->returns]);
    for (at = 0; at < operation->parameter_count; at++) {
        const weivel_standard_described_parameter *parameter = &operation->parameters[at];
        written_put(text, "  parameter %s %s %s %s %s %s %s\n", parameter->name,
                   weivel_standard_kind_words[parameter->kind], weivel_standard_role_words[parameter->role],
                   weivel_standard_kind_words[parameter->element], or_dash(parameter->type),
                   or_dash(parameter->count), or_dash(parameter->release));
    }
    if (is_named(description->borrowing, description->borrowing_count, operation->name)) {
        written_put(text, "  borrows\n");
    }
    if (is_named(description->blocking, description->blocking_count, operation->name)) {
        written_put(text, "  blocks\n");
    }
    put_cancels(text, description, operation->name);
}

static int is_sized(const weivel_standard_described_type *type) {
    return type->member_count > 0 && type->members[0].offset == 0 &&
           type->members[0].kind == WEIVEL_STANDARD_DESCRIBED_U32 && strcmp(type->members[0].name, "size") == 0;
}

size_t written_members_in_first_shape(const weivel_standard_described_type *type) {
    size_t count = 0;
    while (is_sized(type) && count < type->member_count &&
           type->members[count].offset + type->members[count].size <= type->first_shape) {
        count++;
    }
    return count;
}

static void put_type(written_text *text, const char *definition, const weivel_standard_described_type *type) {
    size_t at;
    written_put(text, "struct %s %s %s %u\n", definition, type->name, is_sized(type) ? "sized" : "unsized",
                (unsigned)written_members_in_first_shape(type));
    for (at = 0; at < type->member_count; at++) {
        const weivel_standard_described_member *member = &type->members[at];
        written_put(text, "  member %s %s %s %s %s %s\n", member->name,
                   weivel_standard_kind_words[member->kind], weivel_standard_kind_words[member->element],
                   or_dash(member->type), or_dash(member->count), or_dash(member->release));
    }
}

static void put_enum(written_text *text, const char *definition, const weivel_standard_described_enum *described) {
    size_t at;
    written_put(text, "enum %s %s\n", definition, described->name);
    for (at = 0; at < described->entry_count; at++) {
        written_put(text, "  entry %s %u\n", described->entries[at].name, (unsigned)described->entries[at].number);
    }
}

size_t written_operations_in_first_shape(const weivel_standard_description *description) {
    size_t first_shape = 0;
    size_t count = 0;
    size_t at;
    for (at = 0; at < description->type_count; at++) {
        if (strcmp(description->types[at].name, description->definition) == 0) {
            first_shape = description->types[at].first_shape;
        }
    }
    while (count < description->operation_count &&
           description->operations[count].offset + sizeof(void (*)(void)) <= first_shape) {
        count++;
    }
    return count;
}

/** Whether the contract begun at `begun` holds `definition` already, reached through another member. */
static int is_put(const written_text *text, size_t begun, const char *definition) {
    const char *found = text->bytes == NULL ? NULL : text->bytes + begun;
    size_t length = strlen(definition);
    while (found != NULL && (found = strstr(found, "\ndefinition ")) != NULL) {
        found += strlen("\ndefinition ");
        if (strncmp(found, definition, length) == 0 && found[length] == ' ') {
            return 1;
        }
    }
    return 0;
}

weivel_standard_description written_description(const weivel_standard_description *theirs) {
    weivel_standard_description own;
    weivel_standard_sized_read(&own, sizeof own, theirs);
    return own;
}

/** Where a contract is being written: from which byte on, and who names the contracts its nested definitions are. */
typedef struct writing {
    written_text *text;
    size_t begun;
    written_origin origin;
    void *context;
    const char *unnamed;
} writing;

static void put_origin(writing *state, const weivel_standard_description *theirs, const char *definition,
                       uint32_t revision) {
    const char *id = state->origin == NULL ? NULL : state->origin(state->context, theirs);
    if (id != NULL) {
        written_put(state->text, "  of %s %u\n", id, (unsigned)revision);
    } else if (revision != 0 && state->unnamed == NULL) {
        state->unnamed = definition;
    }
}

static void put_description(writing *state, const weivel_standard_description *theirs, int is_nested) {
    const weivel_standard_description own = written_description(theirs);
    written_text *text = state->text;
    size_t at;
    if (text->failed || is_put(text, state->begun, own.definition)) {
        return;
    }
    written_put(text, "definition %s %u\n", own.definition, (unsigned)written_operations_in_first_shape(&own));
    if (is_nested) {
        put_origin(state, theirs, own.definition, own.revision);
    }
    for (at = 0; at < own.operation_count; at++) {
        put_operation(text, &own, &own.operations[at]);
    }
    for (at = 0; at < own.type_count; at++) {
        put_type(text, own.definition, &own.types[at]);
    }
    for (at = 0; at < own.enum_count; at++) {
        put_enum(text, own.definition, &own.enums[at]);
    }
    for (at = 0; at < own.definition_count; at++) {
        put_description(state, own.definitions[at], 1);
    }
}

static void put_table(written_text *text, const weivel_standard_contract *contract) {
    if (contract->table == WEIVEL_STANDARD_CONTRACT_ANSWERED) {
        written_put(text, "  answered-by %s\n", contract->answered_by);
    } else {
        written_put(text, contract->table == WEIVEL_STANDARD_CONTRACT_MADE_AT_RUN_TIME ? "  made-at-run-time\n"
                                                                                       : "  provided-by-plugins\n");
    }
}

void written_begin(written_text *text) {
    written_put(text, "weivel-contracts 1\n");
}

const char *written_contract(written_text *text, const weivel_standard_contract *contract, written_origin origin,
                             void *context) {
    writing state = {text, text->length, origin, context, NULL};
    written_put(text, "contract %s %u\n", contract->id, (unsigned)contract->revision);
    put_table(text, contract);
    put_description(&state, contract->description, 0);
    return state.unnamed;
}

void written_end(written_text *text) {
    unsigned long lines = 0;
    size_t at;
    for (at = 0; at < text->length; at++) {
        lines += text->bytes[at] == '\n';
    }
    written_put(text, "end %lu\n", lines);
}
