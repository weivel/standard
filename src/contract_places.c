#include "contract_places.h"

#include "report.h"
#include "same_text.h"

#include <stdlib.h>
#include <string.h>

/** A list a path steps into, and the word that begins the line of each of its items. */
typedef struct listed_part {
    const char *name;
    contract_word word;
} listed_part;

static const listed_part LISTED_PARTS[] = {
    {"operations", CONTRACT_WORD_OPERATION}, {"parameters", CONTRACT_WORD_PARAMETER},
    {"types", CONTRACT_WORD_STRUCT},         {"members", CONTRACT_WORD_MEMBER},
    {"enums", CONTRACT_WORD_ENUM},           {"entries", CONTRACT_WORD_ENTRY},
    {"blocking", CONTRACT_WORD_BLOCKS},      {"borrowing", CONTRACT_WORD_BORROWS},
    {"cancels", CONTRACT_WORD_CANCELS},      {"copies", CONTRACT_WORD_COPY}};

/** One step of a path, `name[index]`; `is_indexed` 0 for a last one without an index, which has no line of its own. */
typedef struct path_step {
    const char *name;
    size_t length;
    size_t index;
    int is_indexed;
} path_step;

/** The step `path` begins with, which is answered moved past it. */
static const char *take_step(const char *path, path_step *step) {
    step->name = path;
    step->length = strcspn(path, ".[");
    step->is_indexed = path[step->length] == '[';
    step->index = step->is_indexed ? strtoul(path + step->length + 1, NULL, 10) : 0;
    path += strcspn(path, ".");
    return *path == '.' ? path + 1 : path;
}

static int is_step(const path_step *step, const char *name) {
    return strlen(name) == step->length && strncmp(step->name, name, step->length) == 0;
}

static const listed_part *part_of(const path_step *step) {
    size_t at;
    for (at = 0; at < sizeof LISTED_PARTS / sizeof LISTED_PARTS[0]; at++) {
        if (step->is_indexed && is_step(step, LISTED_PARTS[at].name)) {
            return &LISTED_PARTS[at];
        }
    }
    return NULL;
}

/** The definition of `table` in the contract at `contract`, or `contract` when it holds none. */
static size_t definition_line(const contract_text *text, size_t contract, const char *table) {
    size_t at;
    for (at = contract + 1; at < text->line_count && text->lines[at].word != CONTRACT_WORD_CONTRACT; at++) {
        if (text->lines[at].word == CONTRACT_WORD_DEFINITION && strcmp(text->lines[at].columns[1], table) == 0) {
            return at;
        }
    }
    return contract;
}

/** Whether the line at `at` still belongs to the one at `above`: a definition holds what follows it to the next one. */
static int belongs_to(const contract_text *text, size_t at, size_t above) {
    contract_word word = text->lines[at].word;
    if (text->lines[above].word == CONTRACT_WORD_DEFINITION) {
        return word != CONTRACT_WORD_DEFINITION && word != CONTRACT_WORD_CONTRACT;
    }
    return text->lines[at].depth > text->lines[above].depth;
}

/**
 * Moves `*line` to that of the item numbered `index` among those beginning with `word` below it; 0 when there is none.
 */
static int step_to_item(const contract_text *text, contract_word word, size_t index, size_t *line) {
    size_t above = *line;
    size_t at;
    for (at = above + 1; at < text->line_count && belongs_to(text, at, above); at++) {
        if (text->lines[at].word == word && index-- == 0) {
            *line = at;
            return 1;
        }
    }
    return 0;
}

const contract_line *contract_line_at(const contract_text *text, size_t contract,
                                      const weivel_standard_description *description, const char *path) {
    size_t at = definition_line(text, contract, description->definition);
    while (*path != '\0') {
        path_step step;
        const listed_part *part;
        path = take_step(path, &step);
        part = part_of(&step);
        if (part != NULL && !step_to_item(text, part->word, step.index, &at)) {
            break;
        }
        if (step.is_indexed && is_step(&step, "definitions") && step.index < description->definition_count) {
            description = description->definitions[step.index];
            at = definition_line(text, contract, description->definition);
        }
    }
    return &text->lines[at];
}

/** A column of a parameter's or a member's line that a path ends at under the column's own name. */
static int is_told_by_its_column(const char *key) {
    static const char *const COLUMNS[] = {"kind", "role", "element", "type", "count", "release"};
    size_t at;
    for (at = 0; at < sizeof COLUMNS / sizeof COLUMNS[0]; at++) {
        if (same_text(COLUMNS[at], key)) {
            return 1;
        }
    }
    return 0;
}

static char *named_line_told(const contract_line *line, const char *key) {
    int is_part = line->word == CONTRACT_WORD_OPERATION || line->word == CONTRACT_WORD_STRUCT ||
                  line->word == CONTRACT_WORD_ENUM;
    const char *name = line->columns[is_part ? 2 : 1];
    return is_told_by_its_column(key)
               ? weivel_standard_format_text("the %s of the %s `%s`", key, line->columns[0], name)
               : weivel_standard_format_text("the %s `%s`", line->columns[0], name);
}

char *contract_place_told(const contract_line *line, const char *path) {
    const char *dot = strrchr(path, '.');
    const char *key = dot == NULL ? path : dot + 1;
    switch (line->word) {
    case CONTRACT_WORD_BLOCKS:
    case CONTRACT_WORD_BORROWS:
        return weivel_standard_format_text("the line `%s`", line->columns[0]);
    case CONTRACT_WORD_CANCELS:
        return weivel_standard_format_text("the line `%s %s`", line->columns[0], line->columns[1]);
    case CONTRACT_WORD_COPY:
        return weivel_standard_format_text("the path `%s`", line->columns[same_text(key, "from") ? 2 : 1]);
    default:
        return named_line_told(line, key);
    }
}
