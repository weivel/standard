#include "record.h"

#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "sized.h"

static const char *const KINDS[] = {"none",   "u32",     "u64",        "i64",         "f64",
                                    "size",   "text",    "texts",      "bytes",       "struct",
                                    "pointer", "array",  "value",      "handle",      "context",
                                    "storage", "definition", "description", "described-definition"};
static const char *const ROLES[] = {"none", "input", "answer", "refusal"};
static const char *const RETURNS[] = {"none", "status", "nothing"};

_Static_assert(sizeof KINDS / sizeof KINDS[0] == WEIVEL_STANDARD_DESCRIBED_LAST + 1, "a kind has no word");
_Static_assert(sizeof ROLES / sizeof ROLES[0] == WEIVEL_STANDARD_DESCRIBED_ROLE_LAST + 1, "a role has no word");
_Static_assert(sizeof RETURNS / sizeof RETURNS[0] == WEIVEL_STANDARD_DESCRIBED_RETURN_LAST + 1, "a return has no word");

void record_put(record_text *text, const char *format, ...) {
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

void record_text_release(record_text *text) {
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

static void put_cancels(record_text *text, const weivel_standard_description *description, const char *operation) {
    size_t at;
    size_t copy;
    for (at = 0; at < description->cancel_count; at++) {
        const weivel_standard_described_cancel *cancel = &description->cancels[at];
        if (strcmp(cancel->operation, operation) != 0) {
            continue;
        }
        record_put(text, "  cancels %s", cancel->cancelled);
        for (copy = 0; copy < cancel->copy_count; copy++) {
            record_put(text, " %s=%s", cancel->copies[copy].to, cancel->copies[copy].from);
        }
        record_put(text, "\n");
    }
}

static void put_operation(record_text *text, const weivel_standard_description *description,
                          const weivel_standard_described_operation *operation) {
    size_t at;
    record_put(text, "operation %s %s %s\n", description->definition, operation->name, RETURNS[operation->returns]);
    for (at = 0; at < operation->parameter_count; at++) {
        const weivel_standard_described_parameter *parameter = &operation->parameters[at];
        record_put(text, "  parameter %s %s %s %s %s %s %s\n", parameter->name, KINDS[parameter->kind],
                   ROLES[parameter->role], KINDS[parameter->element], or_dash(parameter->type),
                   or_dash(parameter->count), or_dash(parameter->release));
    }
    if (is_named(description->borrowing, description->borrowing_count, operation->name)) {
        record_put(text, "  borrows\n");
    }
    if (is_named(description->blocking, description->blocking_count, operation->name)) {
        record_put(text, "  blocks\n");
    }
    put_cancels(text, description, operation->name);
}

static int is_sized(const weivel_standard_described_type *type) {
    return type->member_count > 0 && type->members[0].offset == 0 &&
           type->members[0].kind == WEIVEL_STANDARD_DESCRIBED_U32 && strcmp(type->members[0].name, "size") == 0;
}

static size_t members_in_first_shape(const weivel_standard_described_type *type) {
    size_t count = 0;
    while (count < type->member_count &&
           type->members[count].offset + type->members[count].size <= type->first_shape) {
        count++;
    }
    return count;
}

static void put_type(record_text *text, const char *definition, const weivel_standard_described_type *type) {
    size_t at;
    record_put(text, "struct %s %s %s %u\n", definition, type->name, is_sized(type) ? "sized" : "unsized",
               is_sized(type) ? (unsigned)members_in_first_shape(type) : 0u);
    for (at = 0; at < type->member_count; at++) {
        const weivel_standard_described_member *member = &type->members[at];
        record_put(text, "  member %s %s %s %s %s %s\n", member->name, KINDS[member->kind], KINDS[member->element],
                   or_dash(member->type), or_dash(member->count), or_dash(member->release));
    }
}

static void put_enum(record_text *text, const char *definition, const weivel_standard_described_enum *described) {
    size_t at;
    record_put(text, "enum %s %s\n", definition, described->name);
    for (at = 0; at < described->entry_count; at++) {
        record_put(text, "  entry %s %u\n", described->entries[at].name, (unsigned)described->entries[at].number);
    }
}

static size_t operations_in_first_shape(const weivel_standard_description *description) {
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
static int is_put(const record_text *text, size_t begun, const char *definition) {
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

weivel_standard_description record_description(const weivel_standard_description *theirs) {
    weivel_standard_description own;
    weivel_standard_sized_read(&own, sizeof own, theirs);
    return own;
}

static void put_description(record_text *text, size_t begun, const weivel_standard_description *theirs) {
    const weivel_standard_description own = record_description(theirs);
    const weivel_standard_description *description = &own;
    size_t at;
    if (text->failed || is_put(text, begun, description->definition)) {
        return;
    }
    record_put(text, "definition %s %u\n", description->definition, (unsigned)operations_in_first_shape(description));
    for (at = 0; at < description->operation_count; at++) {
        put_operation(text, description, &description->operations[at]);
    }
    for (at = 0; at < description->type_count; at++) {
        put_type(text, description->definition, &description->types[at]);
    }
    for (at = 0; at < description->enum_count; at++) {
        put_enum(text, description->definition, &description->enums[at]);
    }
    for (at = 0; at < description->definition_count; at++) {
        put_description(text, begun, description->definitions[at]);
    }
}

static record_verdict put_described(const record_source *source, const char *id, uint32_t revision, const char *symbol,
                                    record_text *text, record_text *why) {
    const weivel_standard_description *description = source->describe(source->context, symbol);
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    weivel_status status;
    uint32_t described;
    size_t begun = text->length;
    if (description == NULL) {
        record_put(why, "the library exports no `%s` answering a description of %s", symbol, id);
        return RECORD_UNREADABLE;
    }
    status = weivel_standard_description_check(description, &refusal);
    if (status != WEIVEL_STATUS_OK) {
        record_put(why, "the description of %s is refused: %s", id, refusal.detail == NULL ? "" : refusal.detail);
        weivel_standard_refusal_release(&refusal);
        return status == WEIVEL_STATUS_OUT_OF_MEMORY ? RECORD_OUT_OF_MEMORY : RECORD_UNREADABLE;
    }
    described = record_description(description).revision;
    if (described != revision) {
        record_put(why, "%s is declared at revision %u and its header says %u: make `@revision` and the declaration agree",
                   id, (unsigned)revision, (unsigned)described);
        return RECORD_UNREADABLE;
    }
    record_put(text, "contract %s %u\n", id, (unsigned)revision);
    put_description(text, begun, description);
    return RECORD_SAME;
}

static void put_functions(record_text *text, const weivel_standard_library_service *service) {
    size_t at;
    record_put(text, "contract %s %u\n", service->id, (unsigned)service->revision);
    for (at = 0; at < service->function_count; at++) {
        const weivel_standard_library_function *function = &service->functions[at];
        record_put(text, "function %s %s %u\n", function->name,
                   function->kind == WEIVEL_STANDARD_FUNCTION_BYTES ? "bytes" : "definition",
                   (unsigned)function->context);
    }
}

record_verdict record_render(const record_source *source, record_text *text, record_text *why) {
    const weivel_standard_library *library = source->library;
    record_verdict verdict = RECORD_SAME;
    size_t at;
    for (at = 0; verdict == RECORD_SAME && at < library->service_count; at++) {
        const weivel_standard_library_service *service = &library->services[at];
        if (library->descriptions[at] == NULL) {
            put_functions(text, service);
        } else {
            verdict = put_described(source, service->id, service->revision, library->descriptions[at], text, why);
        }
    }
    for (at = 0; verdict == RECORD_SAME && at < library->contract_count; at++) {
        const weivel_standard_library_contract *contract = &library->contracts[at];
        verdict = put_described(source, contract->capability, contract->revision, contract->description, text, why);
    }
    return text->failed || why->failed ? RECORD_OUT_OF_MEMORY : verdict;
}
