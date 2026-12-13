#include <string.h>

#include "reading.h"
#include "tokens.h"

#define KIND(name) WEIVEL_STANDARD_DESCRIBED_##name

/** What a `@cancels` tag says: the operation it names, pointing into the doc, and its `to=from` pairs, owned. */
typedef struct cancels_tag {
    const char *name;
    size_t name_length;
    describe_copy *pairs;
    size_t pair_count;
} cancels_tag;

/** Every path of a scalar or a text a cancelling operation takes, in parameter and member order. */
typedef struct leaf_list {
    char **paths;
    size_t count;
} leaf_list;

/** The structs a walk through a cancel's inputs stands in, innermost first, so a struct reaching itself ends it. */
typedef struct struct_trail {
    const describe_type *type;
    const struct struct_trail *outer;
} struct_trail;

/** `reached` lists the structs the cancelling operation's inputs reach, each at most once, so the walk stays linear. */
typedef struct cancelling {
    const describe_model *model;
    describe_refusal *refusal;
    const describe_type *definition;
    describe_operation *operation;
    const describe_type **reached;
    size_t reached_count;
} cancelling;

static int is_name_character(char character) {
    return (character >= 'a' && character <= 'z') || (character >= 'A' && character <= 'Z') ||
           (character >= '0' && character <= '9') || character == '_';
}

static int is_path_character(char character) {
    return is_name_character(character) || character == '.';
}

/** What follows the doc's `@cancels` tag, a tag of its own as `carries_tag` reads one; NULL when it carries none. */
static const char *after_tag(const char *doc) {
    static const char tag[] = "@cancels";
    size_t length = sizeof tag - 1;
    size_t at;
    for (at = 0; doc != NULL && doc[at] != '\0'; at++) {
        if (doc[at] == '@' && (at == 0 || doc[at - 1] == ' ') && strncmp(doc + at, tag, length) == 0 &&
            (doc[at + length] == ' ' || doc[at + length] == '\0')) {
            return doc + at + length;
        }
    }
    return NULL;
}

static char *copy_span(const char *start, size_t length) {
    char *copy = weivel_standard_memory_allocate(length + 1);
    if (copy != NULL) {
        memcpy(copy, start, length);
        copy[length] = '\0';
    }
    return copy;
}

static void release_pairs(describe_copy *pairs, size_t count) {
    size_t at;
    for (at = 0; at < count; at++) {
        weivel_standard_memory_release(pairs[at].to);
        weivel_standard_memory_release(pairs[at].from);
    }
    weivel_standard_memory_release(pairs);
}

static void release_leaves(leaf_list *leaves) {
    size_t at;
    for (at = 0; at < leaves->count; at++) {
        weivel_standard_memory_release(leaves->paths[at]);
    }
    weivel_standard_memory_release(leaves->paths);
}

static describe_outcome refuse_here(const cancelling *state, const char *format, const char *first,
                                    const char *second, const char *third) {
    const describe_operation *operation = state->operation;
    return describe_refuse(state->refusal, operation->where.file, operation->where.line, format, operation->name,
                           first, second, third);
}

/** Reads one `to=from` word of `length` characters at `word` into the tag's pairs. */
static describe_outcome read_pair(const cancelling *state, cancels_tag *tag, const char *word, size_t length) {
    const char *equals = memchr(word, '=', length);
    size_t to_length = (size_t)(equals - word);
    size_t at;
    describe_copy *pair;
    char *spelled;
    describe_outcome outcome;
    for (at = 0; at < length; at++) {
        if (word[at] != '=' && !is_path_character(word[at])) {
            break;
        }
    }
    if (at < length || to_length == 0 || to_length + 1 == length || memchr(equals + 1, '=', length - to_length - 1)) {
        spelled = copy_span(word, length);
        if (spelled == NULL) {
            return DESCRIBE_OUT_OF_MEMORY;
        }
        outcome = refuse_here(state, "the operation `%s` is tagged `@cancels` with `%s`, which is no `<to>=<from>` pair",
                              spelled, "", "");
        weivel_standard_memory_release(spelled);
        return outcome;
    }
    DESCRIBE_APPEND(tag->pairs, tag->pair_count, pair);
    if (pair == NULL || (pair->to = copy_span(word, to_length)) == NULL ||
        (pair->from = copy_span(equals + 1, length - to_length - 1)) == NULL) {
        return DESCRIBE_OUT_OF_MEMORY;
    }
    return DESCRIBE_DONE;
}

/** Reads the operation a tag names and the pairs after it, which end at the first word holding no `=`. */
static describe_outcome read_tag(const cancelling *state, const char *after, cancels_tag *tag) {
    const char *word = after;
    describe_outcome outcome = DESCRIBE_DONE;
    while (*word == ' ') {
        word++;
    }
    tag->name = word;
    while (is_name_character(word[tag->name_length])) {
        tag->name_length++;
    }
    if (tag->name_length == 0 || (word[tag->name_length] != ' ' && word[tag->name_length] != '\0')) {
        return refuse_here(state, "the operation `%s` is tagged `@cancels` and names no operation after it; write "
                                  "`@cancels <operation>`",
                           "", "", "");
    }
    word += tag->name_length;
    for (;;) {
        size_t length = 0;
        while (*word == ' ') {
            word++;
        }
        while (word[length] != ' ' && word[length] != '\0') {
            length++;
        }
        if (length == 0 || memchr(word, '=', length) == NULL) {
            return outcome;
        }
        outcome = read_pair(state, tag, word, length);
        if (outcome != DESCRIBE_DONE) {
            return outcome;
        }
        word += length;
    }
}

static int is_copied_kind(uint32_t kind) {
    return (kind >= KIND(U32) && kind <= KIND(SIZE)) || kind == KIND(TEXT);
}

static int points_at_a_struct(const describe_item *item) {
    return item->kind == KIND(POINTER) && item->element == KIND(STRUCT);
}

static int is_leading_size(const describe_type *type, size_t at) {
    return type->sized && at == 0;
}

static int is_on_trail(const struct_trail *trail, const describe_type *type) {
    for (; trail != NULL; trail = trail->outer) {
        if (trail->type == type) {
            return 1;
        }
    }
    return 0;
}

static char *joined(const char *prefix, const char *name) {
    size_t length = strlen(prefix);
    size_t name_length = strlen(name);
    char *path = weivel_standard_memory_allocate(length + name_length + 2);
    if (path != NULL) {
        memcpy(path, prefix, length);
        path[length] = '.';
        memcpy(path + length + 1, name, name_length + 1);
    }
    return path;
}

static describe_outcome add_leaf(leaf_list *leaves, char *path) {
    char **slot;
    if (path == NULL) {
        return DESCRIBE_OUT_OF_MEMORY;
    }
    DESCRIBE_APPEND(leaves->paths, leaves->count, slot);
    if (slot == NULL) {
        weivel_standard_memory_release(path);
        return DESCRIBE_OUT_OF_MEMORY;
    }
    *slot = path;
    return DESCRIBE_DONE;
}

static describe_outcome refuse_uncopiable(const cancelling *state, const char *path) {
    return refuse_here(state,
                       "the operation `%s` is tagged `@cancels` and takes `%s`, which no copy can fill; a cancel "
                       "takes only scalars, texts and pointers to structs of them, no struct reaching itself",
                       path, "", "");
}

static int is_reached(const cancelling *state, const describe_type *type) {
    size_t at;
    for (at = 0; at < state->reached_count; at++) {
        if (state->reached[at] == type) {
            return 1;
        }
    }
    return 0;
}

static describe_outcome collect_item(cancelling *state, leaf_list *leaves, const describe_item *item, char *path,
                                     const struct_trail *trail);

static describe_outcome collect_struct(cancelling *state, leaf_list *leaves, const describe_type *type,
                                       const char *prefix, const struct_trail *outer) {
    struct_trail trail;
    const describe_type **slot;
    describe_outcome outcome = DESCRIBE_DONE;
    size_t at;
    if (type == NULL || is_on_trail(outer, type)) {
        return refuse_uncopiable(state, prefix);
    }
    if (is_reached(state, type)) {
        return refuse_here(state,
                           "the operation `%s` is tagged `@cancels` and reaches the struct `%s` again at `%s`; a "
                           "cancel's inputs reach each struct once",
                           type->name, prefix, "");
    }
    DESCRIBE_APPEND(state->reached, state->reached_count, slot);
    if (slot == NULL) {
        return DESCRIBE_OUT_OF_MEMORY;
    }
    *slot = type;
    trail.type = type;
    trail.outer = outer;
    for (at = 0; outcome == DESCRIBE_DONE && at < type->member_count; at++) {
        if (!is_leading_size(type, at)) {
            outcome = collect_item(state, leaves, &type->members[at], joined(prefix, type->members[at].name), &trail);
        }
    }
    return outcome;
}

/** Adds the leaves `item`, named by `path`, which this takes, holds to `leaves`. */
static describe_outcome collect_item(cancelling *state, leaf_list *leaves, const describe_item *item, char *path,
                                     const struct_trail *trail) {
    describe_outcome outcome;
    if (path == NULL) {
        return DESCRIBE_OUT_OF_MEMORY;
    }
    if (is_copied_kind(item->kind)) {
        return add_leaf(leaves, path);
    }
    outcome = points_at_a_struct(item)
                  ? collect_struct(state, leaves, describe_model_type(state->model, item->type), path, trail)
                  : refuse_uncopiable(state, path);
    weivel_standard_memory_release(path);
    return outcome;
}

static describe_outcome collect_inputs(cancelling *state, leaf_list *leaves) {
    const describe_operation *operation = state->operation;
    describe_outcome outcome = DESCRIBE_DONE;
    size_t at;
    for (at = 1; outcome == DESCRIBE_DONE && at < operation->parameter_count; at++) {
        const describe_item *parameter = &operation->parameters[at];
        if (parameter->role == KIND(INPUT)) {
            outcome = collect_item(state, leaves, parameter, describe_copy_text(parameter->name), NULL);
        }
    }
    return outcome;
}

static size_t segment_length(const char *segment) {
    const char *dot = strchr(segment, '.');
    return dot == NULL ? strlen(segment) : (size_t)(dot - segment);
}

static int names_segment(const char *name, const char *segment, size_t length) {
    return strlen(name) == length && strncmp(name, segment, length) == 0;
}

static const describe_item *input_named(const describe_operation *operation, const char *segment, size_t length) {
    size_t at;
    for (at = 1; at < operation->parameter_count; at++) {
        if (operation->parameters[at].role == KIND(INPUT) &&
            names_segment(operation->parameters[at].name, segment, length)) {
            return &operation->parameters[at];
        }
    }
    return NULL;
}

static const describe_item *member_named(const describe_type *type, const char *segment, size_t length) {
    size_t at;
    for (at = 0; type != NULL && at < type->member_count; at++) {
        if (!is_leading_size(type, at) && names_segment(type->members[at].name, segment, length)) {
            return &type->members[at];
        }
    }
    return NULL;
}

/** The scalar or text `path` names in the inputs of `operation`, or NULL. */
static const describe_item *leaf_at(const describe_model *model, const describe_operation *operation,
                                    const char *path) {
    size_t length = segment_length(path);
    const describe_item *item = input_named(operation, path, length);
    while (item != NULL && path[length] == '.') {
        if (!points_at_a_struct(item)) {
            return NULL;
        }
        path += length + 1;
        length = segment_length(path);
        item = member_named(describe_model_type(model, item->type), path, length);
    }
    return item != NULL && is_copied_kind(item->kind) ? item : NULL;
}

static int same_type(const char *one, const char *other) {
    return (one == NULL && other == NULL) || (one != NULL && other != NULL && strcmp(one, other) == 0);
}

static const describe_copy *pair_to(const cancels_tag *tag, const char *path) {
    size_t at;
    for (at = 0; at < tag->pair_count; at++) {
        if (strcmp(tag->pairs[at].to, path) == 0) {
            return &tag->pairs[at];
        }
    }
    return NULL;
}

/** Every pair fills a leaf the operation takes, each leaf at most once. */
static describe_outcome check_pairs(const cancelling *state, const cancels_tag *tag, const leaf_list *leaves) {
    size_t at;
    size_t before;
    for (at = 0; at < tag->pair_count; at++) {
        const char *to = tag->pairs[at].to;
        int found = 0;
        for (before = 0; before < leaves->count && !found; before++) {
            found = strcmp(leaves->paths[before], to) == 0;
        }
        if (!found) {
            return refuse_here(state, "the operation `%s` is tagged `@cancels` with `%s=%s`, and `%s` is no scalar or "
                                      "text it takes",
                               to, tag->pairs[at].from, to);
        }
        for (before = 0; before < at; before++) {
            if (strcmp(tag->pairs[before].to, to) == 0) {
                return refuse_here(state, "the operation `%s` is tagged `@cancels` and fills `%s` twice", to, "",
                                   "");
            }
        }
    }
    return DESCRIBE_DONE;
}

/** The copy of one leaf: from the path a pair names for it, or from the same path of the cancelled operation. */
static describe_outcome copy_leaf(const cancelling *state, const describe_operation *cancelled, const cancels_tag *tag,
                                  const char *path, describe_copy *copy) {
    const describe_copy *pair = pair_to(tag, path);
    const char *from = pair == NULL ? path : pair->from;
    const describe_item *filled = leaf_at(state->model, state->operation, path);
    const describe_item *read = leaf_at(state->model, cancelled, from);
    if (read == NULL) {
        return refuse_here(state, "the operation `%s` is tagged `@cancels`, and `%s` copies `%s`, which `%s` takes as "
                                  "no scalar or text; name what fills it with `<to>=<from>`",
                           path, from, cancelled->name);
    }
    if (read->kind != filled->kind || !same_type(read->type, filled->type)) {
        return refuse_here(state, "the operation `%s` is tagged `@cancels`, and `%s` copies `%s` of `%s`, which is of "
                                  "another kind or type",
                           path, from, cancelled->name);
    }
    copy->to = describe_copy_text(path);
    copy->from = describe_copy_text(from);
    return copy->to == NULL || copy->from == NULL ? DESCRIBE_OUT_OF_MEMORY : DESCRIBE_DONE;
}

static describe_outcome resolve_copies(const cancelling *state, const describe_operation *cancelled,
                                       const cancels_tag *tag, const leaf_list *leaves) {
    describe_operation *operation = state->operation;
    describe_outcome outcome = check_pairs(state, tag, leaves);
    size_t at;
    if (outcome != DESCRIBE_DONE || leaves->count == 0) {
        return outcome;
    }
    operation->copies = weivel_standard_memory_allocate_zeroed(leaves->count, sizeof *operation->copies);
    if (operation->copies == NULL) {
        return DESCRIBE_OUT_OF_MEMORY;
    }
    operation->copy_count = leaves->count;
    for (at = 0; outcome == DESCRIBE_DONE && at < leaves->count; at++) {
        outcome = copy_leaf(state, cancelled, tag, leaves->paths[at], &operation->copies[at]);
    }
    return outcome;
}

/** The operation a tag names: one of this definition, never a release, and never the cancelling one. */
static describe_outcome find_cancelled(const cancelling *state, const cancels_tag *tag,
                                       const describe_operation **cancelled) {
    describe_operation *operation = state->operation;
    size_t at;
    operation->cancelled = copy_span(tag->name, tag->name_length);
    if (operation->cancelled == NULL) {
        return DESCRIBE_OUT_OF_MEMORY;
    }
    *cancelled = describe_type_operation(state->definition, operation->cancelled);
    if (*cancelled == NULL) {
        return refuse_here(state, "the operation `%s` is tagged `@cancels %s`, and `%s` has no operation `%s`",
                           operation->cancelled, state->definition->name, operation->cancelled);
    }
    if (*cancelled == operation) {
        return refuse_here(state, "the operation `%s` is tagged `@cancels %s`, and an operation never cancels itself",
                           operation->cancelled, "", "");
    }
    if ((*cancelled)->returns == KIND(NOTHING)) {
        return refuse_here(state, "the operation `%s` is tagged `@cancels %s`, which is a release, never a running "
                                  "call",
                           operation->cancelled, "", "");
    }
    for (at = 0; at < state->definition->operation_count; at++) {
        const describe_operation *other = &state->definition->operations[at];
        if (other != operation && other->cancelled != NULL && strcmp(other->cancelled, operation->cancelled) == 0) {
            return refuse_here(state, "the operation `%s` is tagged `@cancels %s`, which `%s` cancels already, and a "
                                      "running call is cancelled by one operation at most",
                               operation->cancelled, other->name, "");
        }
    }
    return DESCRIBE_DONE;
}

static describe_outcome refuse_misplaced_tag(const cancelling *state) {
    const describe_operation *operation = state->operation;
    if (operation->returns == KIND(NOTHING)) {
        return refuse_here(state, "the release `%s` is tagged `@cancels`, and a release cancels nothing; take the tag "
                                  "off it",
                           "", "", "");
    }
    if (operation->blocking) {
        return refuse_here(state, "the operation `%s` is tagged `@cancels` and `@blocking`, and a drop runs a cancel "
                                  "without waiting; take one tag off it",
                           "", "", "");
    }
    return DESCRIBE_DONE;
}

static describe_outcome resolve_operation_cancels(cancelling *state, const char *after) {
    cancels_tag tag;
    leaf_list leaves;
    const describe_operation *cancelled = NULL;
    describe_outcome outcome = refuse_misplaced_tag(state);
    memset(&tag, 0, sizeof tag);
    memset(&leaves, 0, sizeof leaves);
    if (outcome == DESCRIBE_DONE && after_tag(after) != NULL) {
        outcome = refuse_here(state, "the operation `%s` is tagged `@cancels` twice, and an operation cancels at most "
                                     "one; keep one tag",
                              "", "", "");
    }
    if (outcome == DESCRIBE_DONE) {
        outcome = read_tag(state, after, &tag);
    }
    if (outcome == DESCRIBE_DONE) {
        outcome = find_cancelled(state, &tag, &cancelled);
    }
    if (outcome == DESCRIBE_DONE) {
        outcome = collect_inputs(state, &leaves);
    }
    if (outcome == DESCRIBE_DONE) {
        outcome = resolve_copies(state, cancelled, &tag, &leaves);
    }
    release_pairs(tag.pairs, tag.pair_count);
    release_leaves(&leaves);
    weivel_standard_memory_release(state->reached);
    state->reached = NULL;
    state->reached_count = 0;
    return outcome;
}

describe_outcome describe_resolve_cancels(describe_model *model, describe_refusal *refusal) {
    cancelling state;
    describe_outcome outcome = DESCRIBE_DONE;
    size_t type;
    size_t at;
    memset(&state, 0, sizeof state);
    state.model = model;
    state.refusal = refusal;
    for (type = 0; outcome == DESCRIBE_DONE && type < model->type_count; type++) {
        state.definition = &model->types[type];
        for (at = 0; outcome == DESCRIBE_DONE && at < model->types[type].operation_count; at++) {
            const char *after = after_tag(model->types[type].operations[at].doc);
            state.operation = &model->types[type].operations[at];
            if (after != NULL) {
                outcome = resolve_operation_cancels(&state, after);
            }
        }
    }
    return outcome;
}
