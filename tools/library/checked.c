#include "checked.h"

#include <string.h>

#include "declared.h"
#include "weivel/core.h"

static char in_a_name(char character) {
    return character == '.' || character == '-' ? '_' : character;
}

void checked_put_macro(written_text *text, const char *id) {
    written_put(text, "WEIVEL_CONTRACTS_");
    for (; *id != '\0'; id++) {
        written_put(text, "%c", *id >= 'a' && *id <= 'z' ? *id - 'a' + 'A' : in_a_name(*id));
    }
}

/** The name the made header gives its own spelling of `type`, into the empty `name`. */
static void put_own_name(written_text *name, const char *id, const char *type) {
    written_put(name, "weivel_contracts_");
    for (; *id != '\0'; id++) {
        written_put(name, "%c", in_a_name(*id));
    }
    written_put(name, "_%s", type);
}

static void put_assert(written_text *text, const char *id) {
    checked_put_macro(text, id);
    written_put(text, "_ASSERT");
}

void checked_begin(written_text *text, const char *id) {
    written_put(text, "\n#ifdef __cplusplus\n#define ");
    put_assert(text, id);
    written_put(text, " static_assert\n#else\n#define ");
    put_assert(text, id);
    written_put(text, " _Static_assert\n#endif\n");
}

void checked_end(written_text *text, const char *id) {
    written_put(text, "\n#undef ");
    put_assert(text, id);
    written_put(text, "\n");
}

static void put_same_size(written_text *text, const char *id, const char *type, const char *own) {
    put_assert(text, id);
    written_put(text, "(sizeof(%s) == sizeof(%s),\n    \"%s has another size than its contract says\");\n", type, own,
                type);
}

static void put_same_member(written_text *text, const char *id, const char *type, const char *own, const char *member) {
    put_assert(text, id);
    written_put(text, "(offsetof(%s, %s) == offsetof(%s, %s) &&\n", type, member, own, member);
    written_put(text, "    sizeof(((%s *)0)->%s) == sizeof(((%s *)0)->%s),\n", type, member, own, member);
    written_put(text, "    \"%s.%s has another place or size than its contract says\");\n", type, member);
}

static void put_comparisons(written_text *text, const char *id, const weivel_standard_description *description,
                            const weivel_standard_described_type *type, const char *own) {
    int is_definition = strcmp(type->name, description->definition) == 0;
    size_t at;
    for (at = 0; at < type->member_count; at++) {
        put_same_member(text, id, type->name, own, type->members[at].name);
    }
    for (at = 0; is_definition && at < description->operation_count; at++) {
        put_same_member(text, id, type->name, own, description->operations[at].name);
    }
    put_same_size(text, id, type->name, own);
}

void checked_struct(written_text *text, const char *id, const weivel_standard_description *description,
                    const weivel_standard_described_type *type, const char *status) {
    written_text own = {NULL, 0, 0, 0};
    declared_text spelled;
    memset(&spelled, 0, sizeof spelled);
    put_own_name(&own, id, type->name);
    if (!own.failed) {
        declare_struct(&spelled, description, type, own.bytes, status);
    }
    text->failed = text->failed || own.failed || spelled.doc.failed || spelled.body.failed;
    if (!text->failed) {
        written_put(text, "\n/** `%s` as its contract says it.%s%s */\n%s", type->name,
                    spelled.doc.length == 0 ? "" : " ", spelled.doc.length == 0 ? "" : spelled.doc.bytes,
                    spelled.body.bytes);
        put_comparisons(text, id, description, type, own.bytes);
    }
    declared_release(&spelled);
    written_release(&own);
}

void checked_enum(written_text *text, const char *id, const weivel_standard_described_enum *described) {
    size_t at;
    written_put(text, "\n");
    for (at = 0; at < described->entry_count; at++) {
        const weivel_standard_described_enum_entry *entry = &described->entries[at];
        put_assert(text, id);
        written_put(text, "(%s + 0u == %uu, \"%s has another number than its contract says\");\n", entry->name,
                    (unsigned)entry->number, entry->name);
    }
}

void checked_status(written_text *text, const char *id, const char *status) {
    written_text own = {NULL, 0, 0, 0};
    put_own_name(&own, id, "status");
    text->failed = text->failed || own.failed;
    if (!text->failed) {
        written_put(text, "\ntypedef enum %s {\n    ", own.bytes);
        checked_put_macro(text, id);
        written_put(text, "_FIRST_STATUS = %d,\n    ", (int)WEIVEL_STATUS_OK);
        checked_put_macro(text, id);
        written_put(text, "_LAST_STATUS = %d\n} %s;\n", (int)WEIVEL_STATUS_OUT_OF_MEMORY, own.bytes);
        put_same_size(text, id, status, own.bytes);
    }
    written_release(&own);
}
