#include "covered.h"

#include <string.h>

typedef weivel_standard_description description_t;
typedef weivel_standard_described_operation operation_t;

covered_table *covered_named(covered_table *tables, const char *name) {
    while (tables != NULL && strcmp(tables->name, name) != 0) {
        tables = tables->next;
    }
    return tables;
}

covered_table *covered_add(arena *from, covered_table **tables, const description_t *description, const char *name,
                           const void *definition) {
    covered_table **last = tables;
    covered_table *made;
    while (*last != NULL && (*last)->description != description) {
        last = &(*last)->next;
    }
    if (*last != NULL) {
        return *last;
    }
    made = arena_take(from, 1, sizeof *made);
    if (made == NULL) {
        return NULL;
    }
    made->description = description;
    made->name = name;
    made->definition = definition;
    made->operations = arena_take(from, description->operation_count, sizeof *made->operations);
    if (made->operations == NULL || weivel_standard_calls_make(description, NULL, &made->calls) != WEIVEL_STATUS_OK) {
        from->failed = 1;
        return NULL;
    }
    *last = made;
    return made;
}

int covered_is_known(const covered_table *table, size_t operation, caller_age age) {
    return age != CALLER_OLDER || table->description->operations[operation].offset <
                                      type_named(table->description, table->description->definition)->first_shape;
}

static void note(arena *from, covered_table *table, size_t operation, const char *path) {
    compared_path *made = arena_take(from, 1, sizeof *made);
    if (made != NULL) {
        made->next = table->compared;
        made->operation = operation;
        made->path = path;
        table->compared = made;
    }
}

void covered_note(arena *from, covered_table *table, size_t operation, const field_list *answers,
                  const weivel_json_value *compared) {
    size_t at;
    size_t member;
    for (at = 0; at < weivel_json_object_size(compared); at++) {
        const char *name = weivel_json_object_key_at(compared, at);
        const weivel_json_value *value = weivel_json_object_value_at(compared, at);
        const field *answer = field_named(answers, name);
        if (weivel_json_kind_of(value) != WEIVEL_JSON_OBJECT || weivel_json_object_size(value) > 0) {
            note(from, table, operation, name);
        }
        for (member = 0; answer->kind == WEIVEL_STANDARD_DESCRIBED_POINTER && member < weivel_json_object_size(value);
             member++) {
            note(from, table, operation, arena_join(from, name, weivel_json_object_key_at(value, member)));
        }
    }
}

/* What the file left out. */

static int has_answers(const operation_t *operation) {
    size_t at;
    for (at = 0; at < operation->parameter_count; at++) {
        if (operation->returns == WEIVEL_STANDARD_DESCRIBED_STATUS &&
            operation->parameters[at].role == WEIVEL_STANDARD_DESCRIBED_ANSWER) {
            return 1;
        }
    }
    return 0;
}

static void add_fault(written_text *faults, const covered_table *table, const operation_t *operation,
                      const char *what) {
    written_put(faults, "%s %s %s\n", table->name, operation->name, what);
}

static void find_left_out(const covered_table *table, caller_age age, written_text *faults) {
    size_t at;
    for (at = 0; at < table->description->operation_count; at++) {
        const covered_operation *covered = &table->operations[at];
        const operation_t *operation = &table->description->operations[at];
        if (!covered_is_known(table, at, age) || covered->is_excused || (covered->is_skipped && !covered->is_called)) {
            continue;
        }
        if (!covered->is_called) {
            add_fault(faults, table, operation,
                      "was never called. Fix: call it, or say why not in a line `uncalled`");
        } else if (age != CALLER_OLDER && !covered->is_compared && has_answers(operation)) {
            add_fault(faults, table, operation,
                      "answers something, and no line that ends `ok` compares it. Fix: write an answer to compare");
        }
    }
}

/* What the author should know. */

static int is_compared(const covered_table *table, size_t operation, const char *parameter, const char *member) {
    const compared_path *path;
    size_t length = strlen(parameter);
    for (path = table->compared; path != NULL; path = path->next) {
        if (path->operation == operation && strncmp(path->path, parameter, length) == 0 &&
            (member == NULL ? path->path[length] == '\0'
                            : path->path[length] == '.' && strcmp(path->path + length + 1, member) == 0)) {
            return 1;
        }
    }
    return 0;
}

static int is_count_or_hidden(const weivel_standard_described_type *type, size_t asked) {
    const weivel_standard_described_member *member = &type->members[asked];
    size_t at;
    for (at = 0; at < type->member_count; at++) {
        if (type->members[at].count != NULL && strcmp(type->members[at].count, member->name) == 0) {
            return 1;
        }
    }
    return (asked == 0 && struct_is_sized(type)) || member->kind == WEIVEL_STANDARD_DESCRIBED_STORAGE;
}

static void print_uncompared(const covered_table *table, size_t operation, FILE *out) {
    const operation_t *described = &table->description->operations[operation];
    size_t at;
    size_t member;
    for (at = 1; at < described->parameter_count; at++) {
        const weivel_standard_described_parameter *answer = &described->parameters[at];
        const weivel_standard_described_type *type =
            answer->element == WEIVEL_STANDARD_DESCRIBED_STRUCT ? type_named(table->description, answer->type) : NULL;
        if (answer->role != WEIVEL_STANDARD_DESCRIBED_ANSWER) {
            continue;
        }
        if (!is_compared(table, operation, answer->name, NULL)) {
            fprintf(out, "never compared: %s %s `%s`\n", table->name, described->name, answer->name);
            continue;
        }
        for (member = 0; type != NULL && member < type->member_count; member++) {
            if (!is_count_or_hidden(type, member) &&
                !is_compared(table, operation, answer->name, type->members[member].name)) {
                fprintf(out, "never compared: %s %s `%s.%s`\n", table->name, described->name, answer->name,
                        type->members[member].name);
            }
        }
    }
}

static int is_same_name(const char *one, const char *other) {
    return one == NULL || other == NULL ? one == other : strcmp(one, other) == 0;
}

/** Whether a caller could take one operation for the other and never crash on it. */
static int are_alike(const operation_t *one, const operation_t *other) {
    size_t at;
    if (one->returns != other->returns || one->parameter_count != other->parameter_count) {
        return 0;
    }
    for (at = 0; at < one->parameter_count; at++) {
        const weivel_standard_described_parameter *first = &one->parameters[at];
        const weivel_standard_described_parameter *second = &other->parameters[at];
        if (first->kind != second->kind || first->role != second->role || first->element != second->element ||
            !is_same_name(first->type, second->type)) {
            return 0;
        }
    }
    return 1;
}

/** Each group of operations alike is printed at its first one. */
static void print_alike(const covered_table *table, size_t operation, FILE *out) {
    const operation_t *operations = table->description->operations;
    size_t at;
    int has_begun = 0;
    for (at = 0; at < operation; at++) {
        if (are_alike(&operations[at], &operations[operation])) {
            return;
        }
    }
    for (at = operation + 1; at < table->description->operation_count; at++) {
        if (operations[operation].returns == WEIVEL_STANDARD_DESCRIBED_STATUS &&
            are_alike(&operations[operation], &operations[at])) {
            if (!has_begun) {
                fprintf(out, "only what your lines compare tells these apart: %s %s", table->name,
                        operations[operation].name);
            }
            fprintf(out, ", %s", operations[at].name);
            has_begun = 1;
        }
    }
    if (has_begun) {
        fprintf(out, "\n");
    }
}

void covered_finish(const covered_table *tables, caller_age age, written_text *faults, FILE *out) {
    size_t at;
    for (; tables != NULL; tables = tables->next) {
        find_left_out(tables, age, faults);
        for (at = 0; age == CALLER_TODAY && at < tables->description->operation_count; at++) {
            if (tables->operations[at].is_compared) {
                print_uncompared(tables, at, out);
            }
            print_alike(tables, at, out);
        }
    }
}

static int has_grown(const description_t *description) {
    size_t at;
    for (at = 0; at < description->type_count; at++) {
        if (description->types[at].first_shape < description->types[at].size) {
            return 1;
        }
    }
    for (at = 0; at < description->definition_count; at++) {
        if (has_grown(description->definitions[at])) {
            return 1;
        }
    }
    return 0;
}

int covered_has_grown(const covered_table *tables) {
    while (tables != NULL && !has_grown(tables->description)) {
        tables = tables->next;
    }
    return tables != NULL;
}

void covered_release(covered_table *tables) {
    for (; tables != NULL; tables = tables->next) {
        weivel_standard_calls_release(tables->calls);
    }
}
