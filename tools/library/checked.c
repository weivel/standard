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

static void put_id(written_text *text, const char *id) {
    for (; *id != '\0'; id++) {
        written_put(text, "%c", in_a_name(*id));
    }
}

/** The name the made header gives its own spelling of `type`, into the empty `name`. */
static void put_own_name(written_text *name, const char *id, const char *type) {
    written_put(name, "weivel_contracts_");
    put_id(name, id);
    written_put(name, "_%s", type);
}

/** A name for what the made header adds that is no copy of a type, none of which begins with `weivel_contract_`. */
static void put_added_name(written_text *name, const char *id, const char *what) {
    written_put(name, "weivel_contract_%s_", what);
    put_id(name, id);
}

/** `directive`, then the macro of the header's own that ends with `name`. */
static void put_directive(written_text *text, const char *directive, const char *id, const char *name) {
    written_put(text, "#%s ", directive);
    checked_put_macro(text, id);
    written_put(text, "_%s", name);
}

static void put_use(written_text *text, const char *id, const char *name) {
    checked_put_macro(text, id);
    written_put(text, "_%s(", name);
}

/** The macros that differ between the languages, where C++ takes a member's size without a cast. */
static void put_macros(written_text *text, const char *id) {
    written_put(text, "\n#if defined(__cplusplus)\n");
    put_directive(text, "define", id, "ASSERT static_assert\n");
    put_directive(text, "define", id, "SIZE(type, member) sizeof(type::member)\n");
    put_directive(text, "define", id, "ALIGNMENT(type) alignof(type)\n");
    written_put(text, "#elif defined(_MSC_VER) && !defined(__STDC_VERSION__)\n"
                      "#error \"this header checks itself, which takes C11: compile with /std:c11 or later\"\n#else\n");
    put_directive(text, "define", id, "ASSERT _Static_assert\n");
    put_directive(text, "define", id, "SIZE(type, member) sizeof(((type *)0)->member)\n");
    put_directive(text, "define", id, "ALIGNMENT(type) _Alignof(type)\n");
    written_put(text, "#endif\n");
}

/** The check that `type` behind a `char` stands where it does unpacked, by a struct named after `what`. */
static void put_unpacked(written_text *text, const char *id, const char *what, const char *type) {
    put_use(text, id, "PACKING");
    put_added_name(text, id, what);
    written_put(text, ", %s);\n", type);
    put_use(text, id, "ASSERT");
    written_put(text, "offsetof(struct ");
    put_added_name(text, id, what);
    written_put(text, ", second) == ");
    put_use(text, id, "ALIGNMENT");
    written_put(text, "%s),\n    \"structs are packed here, by a #pragma pack without its end or by the compiler's "
                      "options\");\n", type);
}

/**
 * Packing in force would lay out the header's own spellings as it does the types they are compared with.
 *
 * @implNote The struct stands in a macro, since weivel-describe reads no member of the type `char`. A `long long` shows
 * a pack of 4 where pointers have 4 bytes. i386 outside Windows aligns no member to more than 4, so that pack changes
 * nothing there, and GCC before 8 states 8 for the type all the same.
 */
static void put_packing(written_text *text, const char *id) {
    put_directive(text, "define", id, "PACKING(name, type) struct name { char first; type second; }\n");
    put_unpacked(text, id, "packing", "void *");
    written_put(text, "#if defined(_WIN32) || !defined(__i386__)\n");
    put_unpacked(text, id, "wide_packing", "long long");
    written_put(text, "#endif\n");
}

void checked_begin(written_text *text, const char *id) {
    put_macros(text, id);
    put_packing(text, id);
}

void checked_end(written_text *text, const char *id) {
    written_put(text, "\n");
    put_directive(text, "undef", id, "ASSERT\n");
    put_directive(text, "undef", id, "SIZE\n");
    put_directive(text, "undef", id, "ALIGNMENT\n");
    put_directive(text, "undef", id, "PACKING\n");
}

static void put_same_size(written_text *text, const char *id, const char *type, const char *own) {
    put_use(text, id, "ASSERT");
    written_put(text, "sizeof(%s) == sizeof(%s),\n    \"%s has another size than its contract says\");\n", type, own,
                type);
}

static void put_same_member(written_text *text, const char *id, const char *type, const char *own, const char *member) {
    put_use(text, id, "ASSERT");
    written_put(text, "offsetof(%s, %s) == offsetof(%s, %s) &&\n    ", type, member, own, member);
    put_use(text, id, "SIZE");
    written_put(text, "%s, %s) == ", type, member);
    put_use(text, id, "SIZE");
    written_put(text, "%s, %s),\n", own, member);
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
        put_use(text, id, "ASSERT");
        written_put(text, "%s + 0u == %uu, \"%s has another number than its contract says\");\n", entry->name,
                    (unsigned)entry->number, entry->name);
    }
}

void checked_status(written_text *text, const char *id, const char *status) {
    written_text own = {NULL, 0, 0, 0};
    put_added_name(&own, id, "status");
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
