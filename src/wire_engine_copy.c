#include "wire_engine_internal.h"

#include "allocation.h"

#include <string.h>

/**
 * @file
 * A deep copy of a description laid out from bytes, which lives in the block of the part that carried it: a stand-in
 * made by it outlives that part, so the engine keeps its own copy until destroy.
 */

static char *copy_text(const char *text, int *failed) {
    char *copy;
    size_t length;
    if (text == NULL) {
        return NULL;
    }
    length = strlen(text) + 1;
    copy = weivel_standard_memory_allocate(length);
    if (copy == NULL) {
        *failed = 1;
        return NULL;
    }
    memcpy(copy, text, length);
    return copy;
}

static void *copy_array(const void *from, size_t count, size_t element, int *failed) {
    void *copy;
    if (count == 0 || from == NULL) {
        return NULL;
    }
    copy = weivel_standard_memory_allocate(count * element);
    if (copy == NULL) {
        *failed = 1;
        return NULL;
    }
    memcpy(copy, from, count * element);
    return copy;
}

static const char *const *copy_names(const char *const *names, size_t count, int *failed) {
    const char **copy = copy_array(names, count, sizeof *names, failed);
    size_t at;
    for (at = 0; copy != NULL && at < count; at++) {
        copy[at] = copy_text(names[at], failed);
    }
    return copy;
}

static void free_names(const char *const *names, size_t count) {
    size_t at;
    for (at = 0; names != NULL && at < count; at++) {
        weivel_standard_memory_release((void *)names[at]);
    }
    weivel_standard_memory_release((void *)names);
}

static void copy_types(weivel_standard_description *copy, int *failed) {
    weivel_standard_described_type *types = copy_array(copy->types, copy->type_count, sizeof *types, failed);
    size_t at;
    copy->types = types;
    for (at = 0; types != NULL && at < copy->type_count; at++) {
        weivel_standard_described_member *members =
            copy_array(types[at].members, types[at].member_count, sizeof *members, failed);
        size_t member;
        types[at].name = copy_text(types[at].name, failed);
        types[at].members = members;
        for (member = 0; members != NULL && member < types[at].member_count; member++) {
            members[member].name = copy_text(members[member].name, failed);
            members[member].type = copy_text(members[member].type, failed);
            members[member].count = copy_text(members[member].count, failed);
            members[member].release = copy_text(members[member].release, failed);
        }
    }
    if (types == NULL) {
        copy->type_count = 0;
    }
}

static void copy_enums(weivel_standard_description *copy, int *failed) {
    weivel_standard_described_enum *enums = copy_array(copy->enums, copy->enum_count, sizeof *enums, failed);
    size_t at;
    copy->enums = enums;
    for (at = 0; enums != NULL && at < copy->enum_count; at++) {
        weivel_standard_described_enum_entry *entries =
            copy_array(enums[at].entries, enums[at].entry_count, sizeof *entries, failed);
        size_t entry;
        enums[at].name = copy_text(enums[at].name, failed);
        enums[at].entries = entries;
        for (entry = 0; entries != NULL && entry < enums[at].entry_count; entry++) {
            entries[entry].name = copy_text(entries[entry].name, failed);
        }
    }
    if (enums == NULL) {
        copy->enum_count = 0;
    }
}

static void copy_operations(weivel_standard_description *copy, int *failed) {
    weivel_standard_described_operation *operations =
        copy_array(copy->operations, copy->operation_count, sizeof *operations, failed);
    size_t at;
    copy->operations = operations;
    for (at = 0; operations != NULL && at < copy->operation_count; at++) {
        weivel_standard_described_parameter *parameters =
            copy_array(operations[at].parameters, operations[at].parameter_count, sizeof *parameters, failed);
        size_t parameter;
        operations[at].name = copy_text(operations[at].name, failed);
        operations[at].parameters = parameters;
        for (parameter = 0; parameters != NULL && parameter < operations[at].parameter_count; parameter++) {
            parameters[parameter].name = copy_text(parameters[parameter].name, failed);
            parameters[parameter].type = copy_text(parameters[parameter].type, failed);
            parameters[parameter].count = copy_text(parameters[parameter].count, failed);
            parameters[parameter].release = copy_text(parameters[parameter].release, failed);
        }
    }
    if (operations == NULL) {
        copy->operation_count = 0;
    }
}

static void copy_cancels(weivel_standard_description *copy, int *failed) {
    weivel_standard_described_cancel *cancels = copy_array(copy->cancels, copy->cancel_count, sizeof *cancels, failed);
    size_t at;
    copy->cancels = cancels;
    for (at = 0; cancels != NULL && at < copy->cancel_count; at++) {
        weivel_standard_described_copy *copies =
            copy_array(cancels[at].copies, cancels[at].copy_count, sizeof *copies, failed);
        size_t item;
        cancels[at].operation = copy_text(cancels[at].operation, failed);
        cancels[at].cancelled = copy_text(cancels[at].cancelled, failed);
        cancels[at].copies = copies;
        for (item = 0; copies != NULL && item < cancels[at].copy_count; item++) {
            copies[item].to = copy_text(copies[item].to, failed);
            copies[item].from = copy_text(copies[item].from, failed);
        }
        if (copies == NULL) {
            cancels[at].copy_count = 0;
        }
    }
    if (cancels == NULL) {
        copy->cancel_count = 0;
    }
}

static void free_cancels(const weivel_standard_described_cancel *cancels, size_t count) {
    size_t at;
    size_t item;
    for (at = 0; cancels != NULL && at < count; at++) {
        for (item = 0; cancels[at].copies != NULL && item < cancels[at].copy_count; item++) {
            weivel_standard_memory_release((void *)cancels[at].copies[item].to);
            weivel_standard_memory_release((void *)cancels[at].copies[item].from);
        }
        weivel_standard_memory_release((void *)cancels[at].copies);
        weivel_standard_memory_release((void *)cancels[at].operation);
        weivel_standard_memory_release((void *)cancels[at].cancelled);
    }
    weivel_standard_memory_release((void *)cancels);
}

weivel_standard_description *engine_description_copy(const weivel_standard_description *description) {
    weivel_standard_description *copy = weivel_standard_memory_allocate(sizeof *copy);
    const weivel_standard_description **nested;
    int failed = 0;
    size_t at;
    if (copy == NULL) {
        return NULL;
    }
    memset(copy, 0, sizeof *copy);
    memcpy(copy, description, description->size < sizeof *copy ? description->size : sizeof *copy);
    copy->size = (uint32_t)sizeof *copy;
    copy->answered_by = NULL;
    copy->definition = copy_text(description->definition, &failed);
    copy_types(copy, &failed);
    copy_enums(copy, &failed);
    copy_operations(copy, &failed);
    copy->blocking = copy_names(copy->blocking, copy->blocking_count, &failed);
    copy->borrowing = copy_names(copy->borrowing, copy->borrowing_count, &failed);
    copy_cancels(copy, &failed);
    nested = copy_array(copy->definitions, copy->definition_count, sizeof *nested, &failed);
    for (at = 0; nested != NULL && at < copy->definition_count; at++) {
        nested[at] = engine_description_copy(copy->definitions[at]);
        failed |= nested[at] == NULL;
    }
    copy->definitions = nested;
    if (failed) {
        engine_description_free(copy);
        return NULL;
    }
    return copy;
}

void engine_description_free(weivel_standard_description *description) {
    size_t at;
    if (description == NULL) {
        return;
    }
    for (at = 0; description->types != NULL && at < description->type_count; at++) {
        const weivel_standard_described_type *type = &description->types[at];
        size_t member;
        for (member = 0; type->members != NULL && member < type->member_count; member++) {
            weivel_standard_memory_release((void *)type->members[member].name);
            weivel_standard_memory_release((void *)type->members[member].type);
            weivel_standard_memory_release((void *)type->members[member].count);
            weivel_standard_memory_release((void *)type->members[member].release);
        }
        weivel_standard_memory_release((void *)type->members);
        weivel_standard_memory_release((void *)type->name);
    }
    weivel_standard_memory_release((void *)description->types);
    for (at = 0; description->enums != NULL && at < description->enum_count; at++) {
        size_t entry;
        for (entry = 0; description->enums[at].entries != NULL && entry < description->enums[at].entry_count;
             entry++) {
            weivel_standard_memory_release((void *)description->enums[at].entries[entry].name);
        }
        weivel_standard_memory_release((void *)description->enums[at].entries);
        weivel_standard_memory_release((void *)description->enums[at].name);
    }
    weivel_standard_memory_release((void *)description->enums);
    for (at = 0; description->operations != NULL && at < description->operation_count; at++) {
        const weivel_standard_described_operation *operation = &description->operations[at];
        size_t parameter;
        for (parameter = 0; operation->parameters != NULL && parameter < operation->parameter_count; parameter++) {
            weivel_standard_memory_release((void *)operation->parameters[parameter].name);
            weivel_standard_memory_release((void *)operation->parameters[parameter].type);
            weivel_standard_memory_release((void *)operation->parameters[parameter].count);
            weivel_standard_memory_release((void *)operation->parameters[parameter].release);
        }
        weivel_standard_memory_release((void *)operation->parameters);
        weivel_standard_memory_release((void *)operation->name);
    }
    weivel_standard_memory_release((void *)description->operations);
    free_names(description->blocking, description->blocking_count);
    free_names(description->borrowing, description->borrowing_count);
    free_cancels(description->cancels, description->cancel_count);
    for (at = 0; description->definitions != NULL && at < description->definition_count; at++) {
        engine_description_free((weivel_standard_description *)description->definitions[at]);
    }
    weivel_standard_memory_release((void *)description->definitions);
    weivel_standard_memory_release((void *)description->definition);
    weivel_standard_memory_release(description);
}
