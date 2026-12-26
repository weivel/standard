#include "declared.h"

#include <string.h>

/** What a member and a parameter have in common, as far as C spells it. */
typedef struct spelled_item {
    const char *name;
    uint32_t kind;
    uint32_t role;
    uint32_t element;
    const char *type;
} spelled_item;

/** What a value is spelled as when it is read, up to its name; NULL for a kind spelled with its own type. */
static const char *const PLAIN[WEIVEL_STANDARD_DESCRIBED_LAST + 1] = {
    [WEIVEL_STANDARD_DESCRIBED_U32] = "uint32_t ",
    [WEIVEL_STANDARD_DESCRIBED_U64] = "uint64_t ",
    [WEIVEL_STANDARD_DESCRIBED_I64] = "int64_t ",
    [WEIVEL_STANDARD_DESCRIBED_F64] = "double ",
    [WEIVEL_STANDARD_DESCRIBED_SIZE] = "size_t ",
    [WEIVEL_STANDARD_DESCRIBED_TEXT] = "const char *",
    [WEIVEL_STANDARD_DESCRIBED_TEXTS] = "const char *const *",
    [WEIVEL_STANDARD_DESCRIBED_BYTES] = "const uint8_t *",
    [WEIVEL_STANDARD_DESCRIBED_VALUE] = "weivel_standard_value ",
    [WEIVEL_STANDARD_DESCRIBED_CONTEXT] = "void *",
    [WEIVEL_STANDARD_DESCRIBED_STORAGE] = "void *",
    [WEIVEL_STANDARD_DESCRIBED_DESCRIPTION] = "const weivel_standard_description *",
    [WEIVEL_STANDARD_DESCRIBED_DESCRIBED_DEFINITION] = "const void *",
};

/** The type a pointer or an array points at. */
static void put_element(written_text *text, const spelled_item *item) {
    if (item->type != NULL) {
        written_put(text, "%s *", item->type);
    } else {
        written_put(text, "%s*", PLAIN[item->element]);
    }
}

/** An item as it is read, `const` in front of what it points at when it is an input or a member. */
static void put_type(written_text *text, const spelled_item *item, const char *constant) {
    switch (item->kind) {
    case WEIVEL_STANDARD_DESCRIBED_STRUCT:
        written_put(text, "%s ", item->type);
        break;
    case WEIVEL_STANDARD_DESCRIBED_POINTER:
    case WEIVEL_STANDARD_DESCRIBED_ARRAY:
        written_put(text, "%s", constant);
        put_element(text, item);
        break;
    case WEIVEL_STANDARD_DESCRIBED_HANDLE:
        written_put(text, "%s *", item->type);
        break;
    case WEIVEL_STANDARD_DESCRIBED_DEFINITION:
        written_put(text, "const %s *", item->type);
        break;
    default:
        written_put(text, "%s", PLAIN[item->kind]);
        break;
    }
}

/** An answer is a pointer to what is read, but for a struct and a value tree, which are filled where they stand. */
static void put_item(written_text *text, const spelled_item *item) {
    if (item->role != WEIVEL_STANDARD_DESCRIBED_ANSWER && item->role != WEIVEL_STANDARD_DESCRIBED_REFUSAL) {
        put_type(text, item, "const ");
    } else if (item->kind == WEIVEL_STANDARD_DESCRIBED_POINTER) {
        put_type(text, item, "");
    } else if (item->kind == WEIVEL_STANDARD_DESCRIBED_VALUE) {
        written_put(text, "weivel_standard_value_tree *");
    } else {
        put_type(text, item, "const ");
        written_put(text, "*");
    }
    written_put(text, "%s", item->name);
}

static int is_enum(uint32_t kind, const char *type) {
    return kind == WEIVEL_STANDARD_DESCRIBED_U32 && type != NULL;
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

static void put_cancel(written_text *doc, const weivel_standard_description *description, const char *operation) {
    size_t at;
    size_t copy;
    for (at = 0; at < description->cancel_count; at++) {
        const weivel_standard_described_cancel *cancel = &description->cancels[at];
        if (strcmp(cancel->operation, operation) != 0) {
            continue;
        }
        written_put(doc, "     * @cancels %s", cancel->cancelled);
        for (copy = 0; copy < cancel->copy_count; copy++) {
            written_put(doc, " %s=%s", cancel->copies[copy].to, cancel->copies[copy].from);
        }
        written_put(doc, " and makes it answer soon.\n");
    }
}

static void put_operation_doc(written_text *body, const weivel_standard_description *description,
                              const weivel_standard_described_operation *operation) {
    written_text doc = {NULL, 0, 0, 0};
    size_t at;
    if (is_named(description->blocking, description->blocking_count, operation->name)) {
        written_put(&doc, "     * @blocking until it answers.\n");
    }
    if (is_named(description->borrowing, description->borrowing_count, operation->name)) {
        written_put(&doc, "     * @borrows what it is handed, for the call alone.\n");
    }
    put_cancel(&doc, description, operation->name);
    for (at = 0; at < operation->parameter_count; at++) {
        const weivel_standard_described_parameter *parameter = &operation->parameters[at];
        if (is_enum(parameter->kind, parameter->type)) {
            written_put(&doc, "     * @param %s a %s.\n", parameter->name, parameter->type);
        }
    }
    if (doc.length > 0) {
        written_put(body, "    /**\n%s     */\n", doc.bytes);
    }
    body->failed = body->failed || doc.failed;
    written_release(&doc);
}

static void put_operation(written_text *body, const weivel_standard_description *description,
                          const weivel_standard_described_operation *operation, const char *status) {
    size_t at;
    put_operation_doc(body, description, operation);
    written_put(body, "    %s (*%s)(",
                operation->returns == WEIVEL_STANDARD_DESCRIBED_NOTHING ? "void" : status, operation->name);
    for (at = 0; at < operation->parameter_count; at++) {
        const weivel_standard_described_parameter *parameter = &operation->parameters[at];
        const spelled_item item = {parameter->name, parameter->kind, parameter->role, parameter->element,
                                   parameter->type};
        written_put(body, "%s", at == 0 ? "" : ", ");
        put_item(body, &item);
    }
    written_put(body, ");\n");
}

static void put_member(written_text *body, const weivel_standard_described_member *member) {
    const spelled_item item = {member->name, member->kind, WEIVEL_STANDARD_DESCRIBED_NO_ROLE, member->element,
                               member->type};
    if (is_enum(member->kind, member->type)) {
        written_put(body, "    /** A %s. */\n", member->type);
    }
    written_put(body, "    ");
    put_item(body, &item);
    written_put(body, ";\n");
}

/** The last member or operation of the first shape, which the doc names. */
static const char *last_of_first_shape(const weivel_standard_description *description,
                                       const weivel_standard_described_type *type, int is_definition) {
    size_t operations = is_definition ? written_operations_in_first_shape(description) : 0;
    size_t members = written_members_in_first_shape(type);
    if (operations > 0) {
        return description->operations[operations - 1].name;
    }
    return members > 0 ? type->members[members - 1].name : NULL;
}

void declare_struct(declared_text *declared, const weivel_standard_description *description,
                    const weivel_standard_described_type *type, const char *name, const char *status) {
    int is_definition = strcmp(type->name, description->definition) == 0;
    const char *last = last_of_first_shape(description, type, is_definition);
    size_t at;
    if (last != NULL) {
        written_put(&declared->doc, "First shape ends at `%s`.", last);
    }
    if (is_definition && description->revision != 0) {
        written_put(&declared->doc, " @revision %u", (unsigned)description->revision);
    }
    written_put(&declared->body, "typedef struct %s {\n", name);
    for (at = 0; at < type->member_count; at++) {
        put_member(&declared->body, &type->members[at]);
    }
    for (at = 0; is_definition && at < description->operation_count; at++) {
        put_operation(&declared->body, description, &description->operations[at], status);
    }
    written_put(&declared->body, "} %s;\n", name);
}

void declare_enum(declared_text *declared, const weivel_standard_described_enum *described) {
    size_t at;
    written_put(&declared->body, "typedef enum %s {\n", described->name);
    for (at = 0; at < described->entry_count; at++) {
        written_put(&declared->body, "    %s = %u%s\n", described->entries[at].name,
                    (unsigned)described->entries[at].number, at + 1 < described->entry_count ? "," : "");
    }
    written_put(&declared->body, "} %s;\n", described->name);
}

static int is_same_text(const written_text *one, const written_text *other) {
    return one->length == other->length && (one->length == 0 || memcmp(one->bytes, other->bytes, one->length) == 0);
}

int declared_is_same(const declared_text *one, const declared_text *other) {
    return is_same_text(&one->doc, &other->doc) && is_same_text(&one->body, &other->body);
}

void declared_release(declared_text *declared) {
    written_release(&declared->doc);
    written_release(&declared->body);
}

/* Reserved names. */

/** What a made header names itself begins like this, in small letters or in capitals. */
static int is_of_a_made_header(const char *name) {
    static const char SMALL[] = "weivel_contract";
    static const char CAPITAL[] = "WEIVEL_CONTRACT";
    return strncmp(name, SMALL, sizeof SMALL - 1) == 0 || strncmp(name, CAPITAL, sizeof CAPITAL - 1) == 0;
}

int declared_is_reserved(const char *name) {
    static const char *const OF_C[] = {
        "auto", "break", "case", "char", "const", "continue", "default", "do", "double", "else", "enum", "extern",
        "float", "for", "goto", "if", "inline", "int", "long", "register", "restrict", "return", "short", "signed",
        "sizeof", "static", "struct", "switch", "typedef", "union", "unsigned", "void", "volatile", "while",
        "_Alignas", "_Alignof", "_Atomic", "_Bool", "_Complex", "_Generic", "_Imaginary", "_Noreturn",
        "_Static_assert", "_Thread_local", "typeof", "typeof_unqual"};
    static const char *const OF_CPP[] = {
        "alignas", "alignof", "and", "and_eq", "asm", "bitand", "bitor", "bool", "catch", "char8_t", "char16_t",
        "char32_t", "class", "co_await", "co_return", "co_yield", "compl", "concept", "const_cast", "consteval",
        "constexpr", "constinit", "decltype", "delete", "dynamic_cast", "explicit", "export", "false", "friend",
        "mutable", "namespace", "new", "noexcept", "not", "not_eq", "nullptr", "operator", "or", "or_eq", "private",
        "protected", "public", "reinterpret_cast", "requires", "static_assert", "static_cast", "template", "this",
        "thread_local", "throw", "true", "try", "typeid", "typename", "using", "virtual", "wchar_t", "xor", "xor_eq"};
    static const char *const OF_THE_HEADERS[] = {
        "NULL", "offsetof", "size_t", "ptrdiff_t", "max_align_t", "int8_t", "int16_t", "int32_t", "int64_t",
        "uint8_t", "uint16_t", "uint32_t", "uint64_t", "intptr_t", "uintptr_t", "intmax_t", "uintmax_t",
        "weivel_status", "weivel_standard_value", "weivel_standard_value_tree", "weivel_standard_description"};
    return is_of_a_made_header(name) || is_named(OF_C, sizeof OF_C / sizeof OF_C[0], name) ||
           is_named(OF_CPP, sizeof OF_CPP / sizeof OF_CPP[0], name) ||
           is_named(OF_THE_HEADERS, sizeof OF_THE_HEADERS / sizeof OF_THE_HEADERS[0], name);
}

static const char *reserved_in_type(const weivel_standard_described_type *type) {
    size_t at;
    if (declared_is_reserved(type->name)) {
        return type->name;
    }
    for (at = 0; at < type->member_count; at++) {
        if (declared_is_reserved(type->members[at].name)) {
            return type->members[at].name;
        }
    }
    return NULL;
}

static const char *reserved_in_operation(const weivel_standard_described_operation *operation) {
    size_t at;
    if (declared_is_reserved(operation->name)) {
        return operation->name;
    }
    for (at = 0; at < operation->parameter_count; at++) {
        if (declared_is_reserved(operation->parameters[at].name)) {
            return operation->parameters[at].name;
        }
    }
    return NULL;
}

static const char *reserved_in_enum(const weivel_standard_described_enum *described) {
    size_t at;
    if (declared_is_reserved(described->name)) {
        return described->name;
    }
    for (at = 0; at < described->entry_count; at++) {
        if (declared_is_reserved(described->entries[at].name)) {
            return described->entries[at].name;
        }
    }
    return NULL;
}

const char *declared_reserved_name(const weivel_standard_description *description) {
    const char *found = NULL;
    size_t at;
    for (at = 0; found == NULL && at < description->type_count; at++) {
        found = reserved_in_type(&description->types[at]);
    }
    for (at = 0; found == NULL && at < description->operation_count; at++) {
        found = reserved_in_operation(&description->operations[at]);
    }
    for (at = 0; found == NULL && at < description->enum_count; at++) {
        found = reserved_in_enum(&description->enums[at]);
    }
    return found;
}
