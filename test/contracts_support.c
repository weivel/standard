#if defined(_MSC_VER)
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "contracts_support.h"

#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define PATH_ROOM 512
#define TEXT_ROOM (256 * 1024)

/** Two descriptions being compared, and how many fields differed. */
typedef struct comparing {
    const char *where;
    int differences;
} comparing;

char *contracts_fixture(const char *name) {
    char path[PATH_ROOM];
    char *text = calloc(TEXT_ROOM, 1);
    size_t length = 0;
    FILE *file;
    snprintf(path, sizeof path, "%s/%s", WEIVEL_CONTRACTS_FIXTURES, name);
    file = fopen(path, "rb");
    if (file != NULL && text != NULL) {
        length = fread(text, 1, TEXT_ROOM, file);
        fclose(file);
    }
    if (length == 0 || length == TEXT_ROOM) {
        fprintf(stderr, "cannot read %s whole\n", path);
        exit(1);
    }
    return text;
}

static void make_room(built_text *text, size_t more) {
    if (text->length + more + 1 > text->room) {
        text->room = (text->length + more + 1) * 2;
        text->bytes = realloc(text->bytes, text->room);
    }
    if (text->bytes == NULL) {
        fprintf(stderr, "out of memory building a text\n");
        exit(1);
    }
}

built_text built_begin(const char *lines) {
    built_text text = {NULL, 0, 0};
    built_add(&text, "%s", lines);
    return text;
}

void built_add(built_text *text, const char *format, ...) {
    va_list arguments;
    int length;
    va_start(arguments, format);
    length = vsnprintf(NULL, 0, format, arguments);
    va_end(arguments);
    make_room(text, (size_t)length);
    va_start(arguments, format);
    vsnprintf(text->bytes + text->length, (size_t)length + 1, format, arguments);
    va_end(arguments);
    text->length += (size_t)length;
}

const char *built_end(built_text *text) {
    unsigned long lines = 0;
    size_t at;
    for (at = 0; at < text->length; at++) {
        lines += text->bytes[at] == '\n';
    }
    built_add(text, "end %lu\n", lines);
    return text->bytes;
}

void built_release(built_text *text) {
    free(text->bytes);
    memset(text, 0, sizeof *text);
}

static void differ(comparing *state, const char *part, const char *name, const char *field) {
    fprintf(stderr, "%s: %s %s differs in %s\n", state->where, part, name == NULL ? "" : name, field);
    state->differences++;
}

static void same_number(comparing *state, const char *part, const char *name, const char *field, size_t one,
                        size_t other) {
    if (one != other) {
        differ(state, part, name, field);
        fprintf(stderr, "    %lu, and %lu\n", (unsigned long)one, (unsigned long)other);
    }
}

static void same_text(comparing *state, const char *part, const char *name, const char *field, const char *one,
                      const char *other) {
    if (one != other && (one == NULL || other == NULL || strcmp(one, other) != 0)) {
        differ(state, part, name, field);
        fprintf(stderr, "    %s, and %s\n", one == NULL ? "none" : one, other == NULL ? "none" : other);
    }
}

/** Whether both lists are as long, and both NULL when they are empty. */
static int same_list(comparing *state, const char *part, const char *name, const char *field, const void *one,
                     size_t one_count, const void *other, size_t other_count) {
    same_number(state, part, name, field, one_count, other_count);
    if ((one == NULL) != (other == NULL)) {
        differ(state, part, name, field);
    }
    return one_count == other_count && one != NULL && other != NULL;
}

static void same_member(comparing *state, const char *type, const weivel_standard_described_member *one,
                        const weivel_standard_described_member *other) {
    char member[PATH_ROOM];
    snprintf(member, sizeof member, "%s.%s", type, one->name);
    same_text(state, "member", member, "name", one->name, other->name);
    same_number(state, "member", member, "offset", one->offset, other->offset);
    same_number(state, "member", member, "size", one->size, other->size);
    same_number(state, "member", member, "kind", one->kind, other->kind);
    same_number(state, "member", member, "element", one->element, other->element);
    same_text(state, "member", member, "type", one->type, other->type);
    same_text(state, "member", member, "count", one->count, other->count);
    same_text(state, "member", member, "release", one->release, other->release);
}

static void same_type(comparing *state, const weivel_standard_described_type *one,
                      const weivel_standard_described_type *other) {
    size_t at;
    same_text(state, "struct", one->name, "name", one->name, other->name);
    same_number(state, "struct", one->name, "size", one->size, other->size);
    same_number(state, "struct", one->name, "first shape", one->first_shape, other->first_shape);
    if (same_list(state, "struct", one->name, "members", one->members, one->member_count, other->members,
                  other->member_count)) {
        for (at = 0; at < one->member_count; at++) {
            same_member(state, one->name, &one->members[at], &other->members[at]);
        }
    }
}

static void same_enum(comparing *state, const weivel_standard_described_enum *one,
                      const weivel_standard_described_enum *other) {
    size_t at;
    same_text(state, "enum", one->name, "name", one->name, other->name);
    if (same_list(state, "enum", one->name, "entries", one->entries, one->entry_count, other->entries,
                  other->entry_count)) {
        for (at = 0; at < one->entry_count; at++) {
            same_text(state, "enum", one->name, "an entry's name", one->entries[at].name, other->entries[at].name);
            same_number(state, "enum", one->name, "an entry's number", one->entries[at].number,
                        other->entries[at].number);
        }
    }
}

static void same_parameter(comparing *state, const char *operation, const weivel_standard_described_parameter *one,
                           const weivel_standard_described_parameter *other) {
    char parameter[PATH_ROOM];
    snprintf(parameter, sizeof parameter, "%s(%s)", operation, one->name);
    same_text(state, "parameter", parameter, "name", one->name, other->name);
    same_number(state, "parameter", parameter, "kind", one->kind, other->kind);
    same_number(state, "parameter", parameter, "role", one->role, other->role);
    same_number(state, "parameter", parameter, "element", one->element, other->element);
    same_text(state, "parameter", parameter, "type", one->type, other->type);
    same_text(state, "parameter", parameter, "count", one->count, other->count);
    same_text(state, "parameter", parameter, "release", one->release, other->release);
}

static void same_operation(comparing *state, const weivel_standard_described_operation *one,
                           const weivel_standard_described_operation *other) {
    size_t at;
    same_text(state, "operation", one->name, "name", one->name, other->name);
    same_number(state, "operation", one->name, "offset", one->offset, other->offset);
    same_number(state, "operation", one->name, "return", one->returns, other->returns);
    if (same_list(state, "operation", one->name, "parameters", one->parameters, one->parameter_count,
                  other->parameters, other->parameter_count)) {
        for (at = 0; at < one->parameter_count; at++) {
            same_parameter(state, one->name, &one->parameters[at], &other->parameters[at]);
        }
    }
}

static void same_names(comparing *state, const char *field, const char *const *one, size_t one_count,
                       const char *const *other, size_t other_count) {
    size_t at;
    if (same_list(state, "the list", NULL, field, one, one_count, other, other_count)) {
        for (at = 0; at < one_count; at++) {
            same_text(state, "the list", NULL, field, one[at], other[at]);
        }
    }
}

static void same_cancel(comparing *state, const weivel_standard_described_cancel *one,
                        const weivel_standard_described_cancel *other) {
    size_t at;
    same_text(state, "cancel", one->operation, "operation", one->operation, other->operation);
    same_text(state, "cancel", one->operation, "cancelled", one->cancelled, other->cancelled);
    if (same_list(state, "cancel", one->operation, "copies", one->copies, one->copy_count, other->copies,
                  other->copy_count)) {
        for (at = 0; at < one->copy_count; at++) {
            same_text(state, "cancel", one->operation, "a copy's to", one->copies[at].to, other->copies[at].to);
            same_text(state, "cancel", one->operation, "a copy's from", one->copies[at].from, other->copies[at].from);
        }
    }
}

static void same_parts(comparing *state, const weivel_standard_description *one,
                       const weivel_standard_description *other) {
    const char *definition = one->definition;
    size_t at;
    if (same_list(state, "definition", definition, "types", one->types, one->type_count, other->types,
                  other->type_count)) {
        for (at = 0; at < one->type_count; at++) {
            same_type(state, &one->types[at], &other->types[at]);
        }
    }
    if (same_list(state, "definition", definition, "enums", one->enums, one->enum_count, other->enums,
                  other->enum_count)) {
        for (at = 0; at < one->enum_count; at++) {
            same_enum(state, &one->enums[at], &other->enums[at]);
        }
    }
    if (same_list(state, "definition", definition, "operations", one->operations, one->operation_count,
                  other->operations, other->operation_count)) {
        for (at = 0; at < one->operation_count; at++) {
            same_operation(state, &one->operations[at], &other->operations[at]);
        }
    }
    if (same_list(state, "definition", definition, "cancels", one->cancels, one->cancel_count, other->cancels,
                  other->cancel_count)) {
        for (at = 0; at < one->cancel_count; at++) {
            same_cancel(state, &one->cancels[at], &other->cancels[at]);
        }
    }
}

static int same_nested(const char *where, const weivel_standard_description *one,
                       const weivel_standard_description *other) {
    if (one->answered_by != other->answered_by) {
        fprintf(stderr, "%s: the nested %s differs in the function answering it\n", where, one->definition);
        return 0;
    }
    return contracts_same_description(where, one, other);
}

int contracts_same_description(const char *where, const weivel_standard_description *one,
                               const weivel_standard_description *other) {
    comparing state = {where, 0};
    int same = 1;
    size_t at;
    same_number(&state, "definition", one->definition, "size", one->size, other->size);
    same_text(&state, "definition", one->definition, "name", one->definition, other->definition);
    same_number(&state, "definition", one->definition, "revision", one->revision, other->revision);
    same_parts(&state, one, other);
    same_names(&state, "blocking", one->blocking, one->blocking_count, other->blocking, other->blocking_count);
    same_names(&state, "borrowing", one->borrowing, one->borrowing_count, other->borrowing, other->borrowing_count);
    if (same_list(&state, "definition", one->definition, "definitions", one->definitions, one->definition_count,
                  other->definitions, other->definition_count)) {
        for (at = 0; at < one->definition_count; at++) {
            same = same_nested(where, one->definitions[at], other->definitions[at]) && same;
        }
    }
    return state.differences == 0 && same;
}
