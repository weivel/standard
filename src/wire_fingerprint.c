#include "hmac.h"
#include "report.h"
#include "wire_bytes.h"

#include "weivel/wire.h"

#include <string.h>

/** Marks a NULL text, which no text's length can be, so NULL and "" hash apart. */
#define ABSENT_TEXT 0xFFFFFFFFu

static void add_number(weivel_standard_sha256_context *context, uint64_t number) {
    uint8_t encoded[8];
    wire_put_u64(encoded, number);
    weivel_standard_sha256_add(context, encoded, sizeof encoded);
}

static void add_text(weivel_standard_sha256_context *context, const char *text) {
    size_t length = text == NULL ? 0 : strlen(text);
    add_number(context, text == NULL ? ABSENT_TEXT : length);
    weivel_standard_sha256_add(context, text, length);
}

static void add_member(weivel_standard_sha256_context *context, const weivel_standard_described_member *member) {
    add_text(context, member->name);
    add_number(context, member->kind);
    add_number(context, member->element);
    add_text(context, member->type);
    add_text(context, member->count);
    add_text(context, member->release);
}

static void add_types(weivel_standard_sha256_context *context, const weivel_standard_description *description) {
    size_t type;
    size_t member;
    add_number(context, description->type_count);
    for (type = 0; type < description->type_count; type++) {
        add_text(context, description->types[type].name);
        add_number(context, description->types[type].member_count);
        for (member = 0; member < description->types[type].member_count; member++) {
            add_member(context, &description->types[type].members[member]);
        }
    }
}

static void add_enums(weivel_standard_sha256_context *context, const weivel_standard_description *description) {
    size_t number;
    size_t entry;
    add_number(context, description->enum_count);
    for (number = 0; number < description->enum_count; number++) {
        add_text(context, description->enums[number].name);
        add_number(context, description->enums[number].entry_count);
        for (entry = 0; entry < description->enums[number].entry_count; entry++) {
            add_text(context, description->enums[number].entries[entry].name);
            add_number(context, description->enums[number].entries[entry].number);
        }
    }
}

static void add_operations(weivel_standard_sha256_context *context, const weivel_standard_description *description) {
    size_t operation;
    size_t at;
    add_number(context, description->operation_count);
    for (operation = 0; operation < description->operation_count; operation++) {
        const weivel_standard_described_operation *described = &description->operations[operation];
        add_text(context, described->name);
        add_number(context, described->returns);
        add_number(context, described->parameter_count);
        for (at = 0; at < described->parameter_count; at++) {
            const weivel_standard_described_parameter *parameter = &described->parameters[at];
            add_text(context, parameter->name);
            add_number(context, parameter->kind);
            add_number(context, parameter->role);
            add_number(context, parameter->element);
            add_text(context, parameter->type);
            add_text(context, parameter->count);
            add_text(context, parameter->release);
        }
    }
}

weivel_status weivel_standard_wire_fingerprint(const weivel_standard_description *description,
                                               uint8_t out[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES],
                                               weivel_standard_refusal *refusal) {
    weivel_standard_sha256_context context;
    weivel_status status;
    if (refusal != NULL && weivel_standard_refusal_is_unusable(refusal)) {
        return WEIVEL_STATUS_MALFORMED;
    }
    if (out == NULL) {
        return weivel_standard_refuse_call(refusal, "where to write the fingerprint is NULL",
                                           "pass 32 bytes to write it into");
    }
    status = weivel_standard_description_check(description, refusal);
    if (status != WEIVEL_STATUS_OK) {
        return status;
    }
    weivel_standard_sha256_begin(&context);
    add_text(&context, "weivel wire contract 1");
    add_text(&context, description->definition);
    add_types(&context, description);
    add_enums(&context, description);
    add_operations(&context, description);
    weivel_standard_sha256_finish(&context, out);
    return WEIVEL_STATUS_OK;
}
