#include "record.h"

#include <stdlib.h>
#include <string.h>

#define DAMAGED \
    "the record is damaged, or of an earlier form, so nothing can be compared with it: bring back the one last "       \
    "committed, or, for an earlier form, write it anew with `weivel-record replace` in a commit of its own, once the " \
    "weivel-record that wrote it finds nothing broken"

/** Whole lines, from `start` up to `end`. */
typedef struct span {
    const char *start;
    const char *end;
} span;

/** One word of a line, no NUL after it. */
typedef struct word {
    const char *start;
    size_t length;
} word;

typedef struct comparing {
    const record_source *source;
    written_text *why;
    /** Both texts whole, but for their first and last lines. */
    span before;
    span after;
    /** The contract compared, as it was recorded and as it is, without its own line and any marked one. */
    word id;
    unsigned long revision;
    span recorded;
    span current;
} comparing;

static const char *next_line(const char *line, const char *end) {
    const char *feed = line < end ? memchr(line, '\n', (size_t)(end - line)) : NULL;
    return feed == NULL ? end : feed + 1;
}

/** A line's length without its ending, so a record checked out with either ending reads the same. */
static size_t line_length(const char *line, const char *end) {
    size_t length = (size_t)(next_line(line, end) - line);
    while (length > 0 && (line[length - 1] == '\n' || line[length - 1] == '\r')) {
        length--;
    }
    return length;
}

static int lines_equal(const char *first, const char *first_end, const char *second, const char *second_end) {
    size_t length = line_length(first, first_end);
    return length == line_length(second, second_end) && memcmp(first, second, length) == 0;
}

/** The word at `index` of the line, empty past its last. */
static word word_at(const char *line, const char *end, size_t index) {
    const char *stop = line + line_length(line, end);
    word found = {line, 0};
    for (;;) {
        while (found.start < stop && *found.start == ' ') {
            found.start++;
        }
        found.length = 0;
        while (found.start + found.length < stop && found.start[found.length] != ' ') {
            found.length++;
        }
        if (index == 0) {
            return found;
        }
        index--;
        found.start += found.length;
    }
}

static word word_of(span lines, size_t index) {
    return word_at(lines.start, lines.end, index);
}

static int words_equal(word first, word second) {
    return first.length == second.length && memcmp(first.start, second.start, first.length) == 0;
}

static int word_is(word found, const char *text) {
    return found.length == strlen(text) && memcmp(found.start, text, found.length) == 0;
}

static unsigned long revision_of(const char *line, const char *end) {
    word digits = word_at(line, end, 2);
    return digits.length == 0 ? 0 : strtoul(digits.start, NULL, 10);
}

static int is_indented(const char *line, const char *end) {
    return line < end && *line == ' ';
}

static int is_contract(const char *line, const char *end) {
    return word_is(word_at(line, end, 0), "contract");
}

/** The section at `line`, its own line included. */
static span section_at(const char *line, const char *end) {
    span section = {line, next_line(line, end)};
    while (is_indented(section.end, end)) {
        section.end = next_line(section.end, end);
    }
    return section;
}

/** The sections of the contract whose own line is at `line`. */
static span sections_of(const char *line, const char *end) {
    span sections = {next_line(line, end), next_line(line, end)};
    while (sections.end < end && !is_contract(sections.end, end)) {
        sections.end = next_line(sections.end, end);
    }
    return sections;
}

static const char *find_contract(span record, word id) {
    const char *line;
    for (line = record.start; line < record.end; line = next_line(line, record.end)) {
        if (is_contract(line, record.end) && words_equal(word_at(line, record.end, 1), id)) {
            return line;
        }
    }
    return NULL;
}

/** How many words name a section: a definition and a function by their own name, the rest within a definition. */
static size_t name_words(span section) {
    word kind = word_of(section, 0);
    return word_is(kind, "definition") || word_is(kind, "function") ? 2 : 3;
}

static int names_the_same(span first, span second) {
    size_t count = name_words(first);
    size_t at;
    for (at = 0; at < count; at++) {
        if (!words_equal(word_of(first, at), word_of(second, at))) {
            return 0;
        }
    }
    return 1;
}

static int find_section(span sections, span wanted, span *found) {
    const char *line = sections.start;
    while (line < sections.end) {
        *found = section_at(line, sections.end);
        if (names_the_same(wanted, *found)) {
            return 1;
        }
        line = found->end;
    }
    return 0;
}

/** The number the next contract of the name takes, and into `*base` how much of `id` is the name without its number. */
static unsigned long next_number(word id, size_t *base) {
    size_t digits = 0;
    *base = id.length;
    while (digits < id.length && id.start[id.length - 1 - digits] >= '0' && id.start[id.length - 1 - digits] <= '9') {
        digits++;
    }
    if (digits == 0 || digits + 1 >= id.length || id.start[id.length - 1 - digits] != '.') {
        return 2;
    }
    *base = id.length - digits - 1;
    return strtoul(id.start + *base + 1, NULL, 10) + 1;
}

/** Fills `why` with what breaks at the section and what to do instead. */
static record_verdict breaks(comparing *state, span section, const char *what) {
    word kind = word_of(section, 0);
    word name = word_of(section, name_words(section) - 1);
    size_t base;
    unsigned long number = next_number(state->id, &base);
    written_put(state->why,
               "this breaks what was built with %.*s %lu: the %.*s `%.*s` %s. Leave it as it was recorded and add beside "
               "it, or publish the change as %.*s.%lu",
               (int)state->id.length, state->id.start, state->revision, (int)kind.length, kind.start, (int)name.length,
               name.start, what, (int)base, state->id.start, number);
    return RECORD_BREAKS;
}

static size_t count_lines(span lines) {
    size_t count = 0;
    const char *line;
    for (line = lines.start; line < lines.end; line = next_line(line, lines.end)) {
        count++;
    }
    return count;
}

static span body_of(span section) {
    span body = {next_line(section.start, section.end), section.end};
    return body;
}

/** Whether `lines` begins with every line of `first`. */
static int begins_with(span lines, span first) {
    while (first.start < first.end) {
        if (lines.start >= lines.end || !lines_equal(first.start, first.end, lines.start, lines.end)) {
            return 0;
        }
        first.start = next_line(first.start, first.end);
        lines.start = next_line(lines.start, lines.end);
    }
    return 1;
}

static int spans_equal(span first, span second) {
    return count_lines(first) == count_lines(second) && begins_with(second, first);
}

static int holds_line(span lines, const char *wanted, const char *wanted_end) {
    const char *line;
    for (line = lines.start; line < lines.end; line = next_line(line, lines.end)) {
        if (lines_equal(line, lines.end, wanted, wanted_end)) {
            return 1;
        }
    }
    return 0;
}

/** What an operation's callers and providers were compiled with: its parameters, and whether it lends. */
static int is_promised(const char *line, const char *end) {
    word first = word_at(line, end, 0);
    return word_is(first, "parameter") || word_is(first, "borrows");
}

static const char *next_promise(const char *line, const char *end) {
    while (line < end && !is_promised(line, end)) {
        line = next_line(line, end);
    }
    return line;
}

static int promise_the_same(span first, span second) {
    const char *one = next_promise(first.start, first.end);
    const char *two = next_promise(second.start, second.end);
    while (one < first.end && two < second.end) {
        if (!lines_equal(one, first.end, two, second.end)) {
            return 0;
        }
        one = next_promise(next_line(one, first.end), first.end);
        two = next_promise(next_line(two, second.end), second.end);
    }
    return one >= first.end && two >= second.end;
}

/** The place of an operation among those of its definition, which is its place in the struct. */
static size_t place_of(span sections, span operation) {
    size_t place = 0;
    const char *line = sections.start;
    while (line < operation.start) {
        if (word_is(word_at(line, sections.end, 0), "operation") &&
            words_equal(word_at(line, sections.end, 1), word_of(operation, 1))) {
            place++;
        }
        line = next_line(line, sections.end);
    }
    return place;
}

static record_verdict compare_operation(comparing *state, span recorded, span current) {
    if (place_of(state->recorded, recorded) != place_of(state->current, current)) {
        return breaks(state, recorded, "moved in its definition");
    }
    if (!lines_equal(recorded.start, recorded.end, current.start, current.end) ||
        !promise_the_same(body_of(recorded), body_of(current))) {
        return breaks(state, recorded, "takes or answers something else");
    }
    return RECORD_SAME;
}

/** The words of a member's line and of a parameter's that say what it holds: its kind, its element and its type. */
typedef struct holding_words {
    size_t kind;
    size_t element;
    size_t type;
} holding_words;

/** Whether a member or parameter line holds the struct `name` by value, alone or in an array. */
static int holds_by_value(const char *line, const char *end, word name) {
    static const holding_words member = {2, 3, 4};
    static const holding_words parameter = {2, 4, 5};
    const holding_words *at = word_is(word_at(line, end, 0), "parameter") ? &parameter : &member;
    word kind = word_at(line, end, at->kind);
    return words_equal(word_at(line, end, at->type), name) &&
           (word_is(kind, "struct") ||
            (word_is(kind, "array") && word_is(word_at(line, end, at->element), "struct")));
}

static int is_held_by_value(span sections, word definition, word name) {
    const char *line = sections.start;
    while (line < sections.end) {
        span section = section_at(line, sections.end);
        const char *held = body_of(section).start;
        if ((word_is(word_of(section, 0), "struct") || word_is(word_of(section, 0), "operation")) &&
            words_equal(word_of(section, 1), definition)) {
            for (; held < section.end; held = next_line(held, section.end)) {
                if (holds_by_value(held, section.end, name)) {
                    return 1;
                }
            }
        }
        line = section.end;
    }
    return 0;
}

/** A nested contract may only be a later revision of the one it was, since plugins are held to its number. */
static int keeps_its_origin(span recorded, span current) {
    span before = body_of(recorded);
    span after = body_of(current);
    if (before.start >= before.end) {
        return 1;
    }
    return after.start < after.end && words_equal(word_of(before, 1), word_of(after, 1)) &&
           revision_of(after.start, after.end) >= revision_of(before.start, before.end);
}

static const weivel_standard_described_type *type_within(const weivel_standard_description *theirs, word definition,
                                                         word name) {
    const weivel_standard_description description = written_description(theirs);
    const weivel_standard_described_type *found = NULL;
    size_t at;
    for (at = 0; word_is(definition, description.definition) && at < description.type_count; at++) {
        if (word_is(name, description.types[at].name)) {
            return &description.types[at];
        }
    }
    for (at = 0; found == NULL && at < description.definition_count; at++) {
        found = type_within(description.definitions[at], definition, name);
    }
    return found;
}

static const weivel_standard_description *description_of(const record_source *source, word id) {
    size_t at;
    for (at = 0; at < source->contract_count; at++) {
        if (word_is(id, source->contracts[at].id)) {
            return source->contracts[at].description;
        }
    }
    return NULL;
}

/** The struct asked about, in the description it stands in. */
typedef struct described_struct {
    const weivel_standard_description *description;
    word definition;
    const weivel_standard_described_type *type;
} described_struct;

static size_t widest_alignment(void) {
    return sizeof(double) > sizeof(void *) ? sizeof(double) : sizeof(void *);
}

static size_t alignment_within(const described_struct *held, size_t count);

/** A member's alignment: a scalar's or a pointer's own size, its widest member's for a struct. */
static size_t alignment_of(const described_struct *holder, const weivel_standard_described_member *member) {
    described_struct held = *holder;
    if (member->kind == WEIVEL_STANDARD_DESCRIBED_STRUCT && member->type != NULL) {
        word name = {member->type, strlen(member->type)};
        held.type = type_within(holder->description, holder->definition, name);
        return held.type == NULL ? widest_alignment() : alignment_within(&held, held.type->member_count);
    }
    return member->size < widest_alignment() ? member->size : widest_alignment();
}

/** The alignment of the struct while it had its first `count` members. */
static size_t alignment_within(const described_struct *held, size_t count) {
    size_t alignment = 1;
    size_t at;
    for (at = 0; at < count; at++) {
        size_t own = alignment_of(held, &held->type->members[at]);
        alignment = own > alignment ? own : alignment;
    }
    return alignment;
}

/**
 * Whether the member after the first `count` begins inside the padding that ended the struct while it had only those.
 * The `size` of a struct compiled then covers that padding, so the member would be read from bytes nobody set.
 */
static int begins_in_padding(const described_struct *grown, size_t count) {
    const weivel_standard_described_member *members = grown->type->members;
    size_t alignment;
    size_t end;
    if (count == 0 || count >= grown->type->member_count) {
        return 0;
    }
    alignment = alignment_within(grown, count);
    end = members[count - 1].offset + members[count - 1].size;
    return members[count].offset < (end + alignment - 1) / alignment * alignment;
}

static int grows_into_padding(const comparing *state, span recorded) {
    const weivel_standard_description *description = description_of(state->source, state->id);
    described_struct grown;
    if (description == NULL) {
        return 0;
    }
    grown.description = description;
    grown.definition = word_of(recorded, 1);
    grown.type = type_within(description, grown.definition, word_of(recorded, 2));
    return grown.type != NULL && begins_in_padding(&grown, count_lines(body_of(recorded)));
}

static record_verdict compare_struct(comparing *state, span recorded, span current) {
    if (!lines_equal(recorded.start, recorded.end, current.start, current.end)) {
        return breaks(state, recorded, "has another first shape");
    }
    if (!begins_with(body_of(current), body_of(recorded))) {
        return breaks(state, recorded, "has a member that is gone, moved or of another kind");
    }
    if (count_lines(current) == count_lines(recorded)) {
        return RECORD_SAME;
    }
    if (word_is(word_of(recorded, 3), "unsized")) {
        return breaks(state, recorded, "grew and carries no `size`, so nobody can tell its shapes apart");
    }
    if (is_held_by_value(state->current, word_of(recorded, 1), word_of(recorded, 2))) {
        return breaks(state, recorded, "grew and is held by value or in an array, which moves what follows it");
    }
    if (grows_into_padding(state, recorded)) {
        return breaks(state, recorded, "grew into the padding at its end, which an earlier `size` already covers");
    }
    return RECORD_SAME;
}

static record_verdict compare_enum(comparing *state, span recorded, span current) {
    span entries = body_of(recorded);
    const char *line;
    for (line = entries.start; line < entries.end; line = next_line(line, entries.end)) {
        if (!holds_line(body_of(current), line, entries.end)) {
            return breaks(state, recorded, "has an entry that is gone or numbered otherwise");
        }
    }
    return RECORD_SAME;
}

static record_verdict compare_section(comparing *state, span recorded) {
    word kind = word_of(recorded, 0);
    span current;
    if (!find_section(state->current, recorded, &current)) {
        return breaks(state, recorded, "is gone");
    }
    if (word_is(kind, "operation")) {
        return compare_operation(state, recorded, current);
    }
    if (word_is(kind, "struct")) {
        return compare_struct(state, recorded, current);
    }
    if (word_is(kind, "enum")) {
        return compare_enum(state, recorded, current);
    }
    if (lines_equal(recorded.start, recorded.end, current.start, current.end)) {
        return keeps_its_origin(recorded, current)
                   ? RECORD_SAME
                   : breaks(state, recorded, "is copied from an earlier revision or another contract");
    }
    return breaks(state, recorded,
                  word_is(kind, "definition") ? "has another first shape" : "is of another kind or reads other facts");
}

static int is_answering(const char *line, const char *end) {
    return word_is(word_at(line, end, 0), "answered-by");
}

/** Whether `second` begins with the contract a nested definition was copied from, which `first` does not say. */
static int gains_an_origin(span first, span second) {
    return second.start < second.end && word_is(word_of(second, 0), "of") &&
           !(first.start < first.end && word_is(word_of(first, 0), "of"));
}

/**
 * Whether both say the same but for what only the library's own text says: the function answering the table, and which
 * contract a nested definition is.
 */
static int says_the_same(span first, span second) {
    while (first.start < first.end && second.start < second.end) {
        if (gains_an_origin(first, second)) {
            second.start = next_line(second.start, second.end);
            continue;
        }
        if (!(is_answering(first.start, first.end) && is_answering(second.start, second.end)) &&
            !lines_equal(first.start, first.end, second.start, second.end)) {
            return 0;
        }
        first.start = next_line(first.start, first.end);
        second.start = next_line(second.start, second.end);
    }
    if (gains_an_origin(first, second)) {
        second.start = next_line(second.start, second.end);
    }
    return first.start >= first.end && second.start >= second.end;
}

/** The whole of the contract, its marked lines included. */
static span whole_contract(span text, word id) {
    return sections_of(find_contract(text, id), text.end);
}

static record_verdict compare_revisions(comparing *state, unsigned long now) {
    if (now > state->revision ||
        (now == state->revision &&
         says_the_same(whole_contract(state->before, state->id), whole_contract(state->after, state->id)))) {
        return RECORD_SAME;
    }
    written_put(state->why,
               "%.*s was recorded at revision %lu, differs now and says revision %lu: raise `@revision` in its header and "
               "`revision` in the declaration to %lu",
               (int)state->id.length, state->id.start, state->revision, now, state->revision + 1);
    return RECORD_BREAKS;
}

/** Where a table comes from is who may offer it, so a contract that changes it is another one. */
static record_verdict compare_table(comparing *state) {
    word before = word_of(state->recorded, 0);
    word now = word_of(state->current, 0);
    if (!is_indented(state->recorded.start, state->recorded.end) ||
        !is_indented(state->current.start, state->current.end) || words_equal(before, now)) {
        return RECORD_SAME;
    }
    written_put(state->why,
                "this breaks what was built with %.*s %lu: its table was %.*s and is %.*s. Leave that as it was "
                "recorded, or publish the change under another id",
                (int)state->id.length, state->id.start, state->revision, (int)before.length, before.start,
                (int)now.length, now.start);
    return RECORD_BREAKS;
}

/** Compares the contract whose line is at `line` of what was recorded. */
static record_verdict compare_contract(comparing *state, const char *line, span before, span after) {
    const char *found = find_contract(after, state->id);
    record_verdict verdict = RECORD_SAME;
    const char *at;
    if (found == NULL) {
        written_put(state->why,
                   "%.*s was recorded and the library offers it no more, which ends every plugin built with it: go on "
                   "offering it",
                   (int)state->id.length, state->id.start);
        return RECORD_BREAKS;
    }
    state->revision = revision_of(line, before.end);
    state->recorded = sections_of(line, before.end);
    state->current = sections_of(found, after.end);
    verdict = compare_table(state);
    at = state->recorded.start;
    while (is_indented(at, state->recorded.end)) {
        at = next_line(at, state->recorded.end);
    }
    while (verdict == RECORD_SAME && at < state->recorded.end) {
        span section = section_at(at, state->recorded.end);
        verdict = compare_section(state, section);
        at = section.end;
    }
    return verdict == RECORD_SAME ? compare_revisions(state, revision_of(found, after.end)) : verdict;
}

static int is_one_of(word found, const char *const *words, size_t count) {
    size_t at;
    for (at = 0; at < count; at++) {
        if (word_is(found, words[at])) {
            return 1;
        }
    }
    return 0;
}

/** Whether every line is one a record holds and lies in a contract; any other would be compared with nothing. */
static int is_whole(span record) {
    static const char *const sections[] = {"definition", "operation", "struct", "enum", "function"};
    static const char *const tables[] = {"answered-by", "provided-by-plugins", "made-at-run-time"};
    static const char *const lines[] = {"parameter", "borrows", "blocks", "cancels", "copy", "of", "member", "entry"};
    const char *line = record.start;
    int in_contract = 0;
    int in_section = 0;
    for (; line < record.end; line = next_line(line, record.end)) {
        word first = word_at(line, record.end, 0);
        if (is_indented(line, record.end)) {
            if (!is_one_of(first, in_section ? lines : tables,
                           in_section ? sizeof lines / sizeof lines[0] : sizeof tables / sizeof tables[0])) {
                return 0;
            }
            continue;
        }
        in_section = in_contract && is_one_of(first, sections, sizeof sections / sizeof sections[0]);
        if (!in_section && (!is_contract(line, record.end) || revision_of(line, record.end) == 0)) {
            return 0;
        }
        in_contract = 1;
    }
    return in_contract;
}

/** The lines between the first and the last, into `*body`; 0 for a text that has not both, or not as many. */
static int find_body(const char *text, span *body) {
    span whole = {text, text + strlen(text)};
    const char *line = next_line(whole.start, whole.end);
    unsigned long count = 1;
    if (!word_is(word_of(whole, 0), "weivel-contracts") || !word_is(word_of(whole, 1), "1")) {
        return 0;
    }
    body->start = line;
    while (line < whole.end && !word_is(word_at(line, whole.end, 0), "end")) {
        line = next_line(line, whole.end);
        count++;
    }
    body->end = line;
    return line < whole.end && next_line(line, whole.end) == whole.end &&
           strtoul(word_at(line, whole.end, 1).start, NULL, 10) == count;
}

static size_t spaces_before(const char *line, const char *end) {
    size_t spaces = 0;
    while (line + spaces < end && line[spaces] == ' ') {
        spaces++;
    }
    return spaces;
}

/** The lines without the marked ones and what stands below each, which say nothing that could break a contract. */
static written_text without_marked(span lines) {
    written_text left = {NULL, 0, 0, 0};
    const char *line = lines.start;
    written_put(&left, "%s", "");
    while (line < lines.end) {
        size_t spaces = spaces_before(line, lines.end);
        const char *next = next_line(line, lines.end);
        if (word_is(word_at(line, lines.end, 0), "?")) {
            while (next < lines.end && spaces_before(next, lines.end) > spaces) {
                next = next_line(next, lines.end);
            }
        } else {
            written_put(&left, "%.*s", (int)(next - line), line);
        }
        line = next;
    }
    return left;
}

static span span_of(const written_text *text) {
    span whole = {text->bytes, text->bytes + text->length};
    return whole;
}

static record_verdict compare_contracts(comparing *whole, span before, span after) {
    const char *line;
    if (!is_whole(before)) {
        written_put(whole->why, DAMAGED);
        return RECORD_UNREADABLE;
    }
    for (line = before.start; line < before.end; line = next_line(line, before.end)) {
        comparing state = *whole;
        if (is_contract(line, before.end)) {
            state.id = word_at(line, before.end, 1);
            if (compare_contract(&state, line, before, after) != RECORD_SAME) {
                return RECORD_BREAKS;
            }
        }
    }
    return spans_equal(whole->before, whole->after) ? RECORD_SAME : RECORD_GROWN;
}

record_verdict record_compare(const record_source *source, const char *recorded, const char *current,
                              written_text *why) {
    comparing state;
    written_text before;
    written_text after;
    record_verdict verdict;
    memset(&state, 0, sizeof state);
    state.source = source;
    state.why = why;
    if (!find_body(recorded, &state.before) || !find_body(current, &state.after)) {
        written_put(why, DAMAGED);
        return why->failed ? RECORD_OUT_OF_MEMORY : RECORD_UNREADABLE;
    }
    before = without_marked(state.before);
    after = without_marked(state.after);
    verdict = before.failed || after.failed ? RECORD_OUT_OF_MEMORY
                                            : compare_contracts(&state, span_of(&before), span_of(&after));
    written_release(&before);
    written_release(&after);
    return why->failed ? RECORD_OUT_OF_MEMORY : verdict;
}
