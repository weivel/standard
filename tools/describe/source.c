#include "source.h"

#include <string.h>

#define BYTES_A_LINE 24

/** A path as every compiler reads it alike, since both separators are one on Windows. */
static void put_include(written_text *source, const char *path) {
    written_put(source, "#include \"");
    for (; *path != '\0'; path++) {
#if defined(_WIN32)
        written_put(source, "%c", *path == '\\' ? '/' : *path);
#else
        written_put(source, "%c", *path);
#endif
    }
    written_put(source, "\"\n");
}

/** @implNote As numbers and not as a string, whose length a compiler may bound far below a large library's text. */
static void put_bytes(written_text *source, const char *text) {
    size_t length = strlen(text) + 1;
    size_t at;
    for (at = 0; at < length; at++) {
        written_put(source, "%s%u,", at % BYTES_A_LINE == 0 ? "\n    " : " ", (unsigned)(unsigned char)text[at]);
    }
}

void source_embed(const char *text, const source_function *function, written_text *source) {
    const char *macro = function->export_macro == NULL ? "" : function->export_macro;
    const char *space = function->export_macro == NULL ? "" : " ";
    written_put(source, "/* Written by weivel-describe: the text of the contracts, and the function answering it. */\n\n");
    if (function->include != NULL) {
        put_include(source, function->include);
        written_put(source, "\n");
    }
    written_put(source, "static const unsigned char TEXT[] = {");
    put_bytes(source, text);
    written_put(source, "\n};\n\n%s%sconst char *%s(void);\n\nconst char *%s(void) {\n", macro, space, function->name,
                function->name);
    written_put(source, "    return (const char *)TEXT;\n}\n");
}

static void put_type(written_text *source, const weivel_standard_described_type *type) {
    size_t at;
    written_put(source, "    printf(\"struct %s %%lu\\n\", (unsigned long)sizeof(%s));\n", type->name, type->name);
    for (at = 0; at < type->member_count; at++) {
        const char *member = type->members[at].name;
        written_put(source,
                    "    printf(\"member %s %s %%lu %%lu\\n\", (unsigned long)offsetof(%s, %s),\n"
                    "           (unsigned long)sizeof(((%s *)0)->%s));\n",
                    type->name, member, type->name, member, type->name, member);
    }
}

static void put_enum(written_text *source, const weivel_standard_described_enum *described) {
    size_t at;
    for (at = 0; at < described->entry_count; at++) {
        const char *entry = described->entries[at].name;
        written_put(source, "    printf(\"entry %s %s %%lu\\n\", (unsigned long)%s);\n", described->name, entry, entry);
    }
}

static void put_definition(written_text *source, const weivel_standard_description *description) {
    size_t at;
    for (at = 0; at < description->type_count; at++) {
        put_type(source, &description->types[at]);
    }
    for (at = 0; at < description->enum_count; at++) {
        put_enum(source, &description->enums[at]);
    }
    for (at = 0; at < description->operation_count; at++) {
        const char *operation = description->operations[at].name;
        written_put(source, "    printf(\"operation %s %s %%lu\\n\", (unsigned long)offsetof(%s, %s));\n",
                    description->definition, operation, description->definition, operation);
    }
    for (at = 0; at < description->definition_count; at++) {
        if (description->definitions[at]->revision == 0) {
            put_definition(source, description->definitions[at]);
        }
    }
}

void source_offsets(const weivel_standard_contracts *contracts, const char *const *headers, size_t header_count,
                    written_text *source) {
    size_t count = 0;
    const weivel_standard_contract *all = weivel_standard_contracts_all(contracts, &count);
    size_t at;
    written_put(source, "/* Written by weivel-describe: prints where the compiler put what the text describes. */\n\n"
                        "#include <stddef.h>\n#include <stdio.h>\n\n");
    for (at = 0; at < header_count; at++) {
        put_include(source, headers[at]);
    }
    written_put(source, "\nint main(void) {\n");
    for (at = 0; at < count; at++) {
        put_definition(source, all[at].description);
    }
    written_put(source, "    return 0;\n}\n");
}
