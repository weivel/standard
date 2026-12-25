#include "given.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

#include "heard.h"
#include "weivel/value.h"

#define EXACT_LIMIT 9007199254740992.0

static int give_field(giving *state, const field_list *fields, const field *into, const weivel_json_value *value,
                      const char *path);

int give_refuse(giving *state, const char *path, const char *what, const char *fix) {
    if (!state->from->failed) {
        written_put(state->why, "line %lu: `%s` %s. Fix: %s", (unsigned long)state->line, path, what, fix);
    }
    return 0;
}

static int is_null(const weivel_json_value *value) {
    return weivel_json_kind_of(value) == WEIVEL_JSON_NULL;
}

/* Names. */

kept_name *name_kept(kept_name *names, const char *name) {
    while (names != NULL && strcmp(names->name, name) != 0) {
        names = names->next;
    }
    return names;
}

kept_name *give_use(giving *state, const char *path, const char *name) {
    kept_name *found = name_kept(*state->names, name);
    if (found == NULL || found->line == state->line) {
        give_refuse(state, path, "uses a name no line before it gives", "let an earlier line's answer give it");
        return NULL;
    }
    if (found->is_dead) {
        give_refuse(state, path, "uses a name after the line that released it", "use it before, or give a new name");
        return NULL;
    }
    state->is_skipped |= found->is_skipped;
    return found;
}

static int use_name(giving *state, const field_list *fields, const field *into, const char *name, const char *path) {
    int is_handle = into->kind == WEIVEL_STANDARD_DESCRIBED_HANDLE;
    kept_name *found = give_use(state, path, name);
    name_use *use;
    if (found == NULL) {
        return 0;
    }
    if (is_handle ? found->handle == NULL || strcmp(found->handle, into->type) != 0
                  : found->definition != nested_named(fields->description, into->type)) {
        return give_refuse(state, path, "uses a name that stands for something else", "use a name given by an answer "
                                                                                      "of the same type");
    }
    use = arena_take(state->from, 1, sizeof *use);
    if (use != NULL) {
        use->next = state->uses;
        use->place = into->place;
        use->name = found;
        state->uses = use;
    }
    return use != NULL;
}

static int keep_name(giving *state, const field_list *fields, const field *into, const char *name, const char *path) {
    kept_name *made;
    if (name_kept(*state->names, name) != NULL) {
        return give_refuse(state, path, "gives a name that is given already", "give each name once in a file");
    }
    made = arena_take(state->from, 1, sizeof *made);
    if (made != NULL) {
        made->next = *state->names;
        made->name = name;
        made->line = state->line;
        made->is_skipped = state->is_skipped || into->is_past;
        if (into->kind == WEIVEL_STANDARD_DESCRIBED_HANDLE) {
            made->handle = into->type;
        } else {
            made->definition = nested_named(fields->description, into->type);
        }
        *state->names = made;
    }
    return made != NULL;
}

/** A handle, or a table the library is handed or answers. */
static int give_reference(giving *state, const field_list *fields, const field *into, const weivel_json_value *value,
                          const char *path) {
    const char *name = weivel_json_as_string(value);
    if (is_null(value)) {
        return 1;
    }
    if (name != NULL && name[0] == '$' && name[1] != '\0') {
        return state->is_expected ? keep_name(state, fields, into, name, path)
                                  : use_name(state, fields, into, name, path);
    }
    if (into->kind == WEIVEL_STANDARD_DESCRIBED_DEFINITION && !state->is_expected &&
        weivel_json_kind_of(value) == WEIVEL_JSON_ARRAY) {
        return heard_table_make(state, nested_named(fields->description, into->type), value, path, into->place);
    }
    return give_refuse(state, path, "is a handle or a table",
                       "write a name as \"$name\", null for none, or for a table handed in the list of calls it hears");
}

/* Numbers. */

static int is_whole_kind(uint32_t kind) {
    return kind == WEIVEL_STANDARD_DESCRIBED_U32 || kind == WEIVEL_STANDARD_DESCRIBED_U64 ||
           kind == WEIVEL_STANDARD_DESCRIBED_I64 || kind == WEIVEL_STANDARD_DESCRIBED_SIZE;
}

static uint64_t most_of(uint32_t kind, int is_negative) {
    switch (kind) {
    case WEIVEL_STANDARD_DESCRIBED_U32:
        return is_negative ? 0 : UINT32_MAX;
    case WEIVEL_STANDARD_DESCRIBED_I64:
        return is_negative ? (uint64_t)INT64_MAX + 1 : (uint64_t)INT64_MAX;
    case WEIVEL_STANDARD_DESCRIBED_SIZE:
        return is_negative ? 0 : SIZE_MAX;
    default:
        return is_negative ? 0 : UINT64_MAX;
    }
}

/** Digits with no sign but `-`, as they are written, no zero before them; 0 when it is no such number. */
static int read_digits(const char *text, int *is_negative, uint64_t *magnitude) {
    *is_negative = text[0] == '-';
    text += *is_negative;
    *magnitude = 0;
    if (text[0] == '\0' || (text[0] == '0' && text[1] != '\0')) {
        return 0;
    }
    for (; *text != '\0'; text++) {
        uint64_t digit = (uint64_t)(*text - '0');
        if (*text < '0' || *text > '9' || *magnitude > (UINT64_MAX - digit) / 10) {
            return 0;
        }
        *magnitude = *magnitude * 10 + digit;
    }
    return 1;
}

static void put_whole(const field *into, int is_negative, uint64_t magnitude) {
    uint64_t wide = is_negative ? 0 - magnitude : magnitude;
    uint32_t narrow = (uint32_t)magnitude;
    size_t size = (size_t)magnitude;
    if (into->kind == WEIVEL_STANDARD_DESCRIBED_U32) {
        memcpy(into->place, &narrow, sizeof narrow);
    } else if (into->kind == WEIVEL_STANDARD_DESCRIBED_SIZE) {
        memcpy(into->place, &size, sizeof size);
    } else {
        memcpy(into->place, &wide, sizeof wide);
    }
}

static int give_enum(giving *state, const field_list *fields, const field *into, const char *name, const char *path) {
    size_t at;
    size_t entry;
    for (at = 0; at < fields->description->enum_count; at++) {
        const weivel_standard_described_enum *described = &fields->description->enums[at];
        for (entry = 0; strcmp(described->name, into->type) == 0 && entry < described->entry_count; entry++) {
            if (strcmp(described->entries[entry].name, name) == 0) {
                put_whole(into, 0, described->entries[entry].number);
                return 1;
            }
        }
    }
    return give_refuse(state, path, "names no entry of its enum", "write an entry's name, or its number");
}

static int give_whole(giving *state, const field_list *fields, const field *into, const weivel_json_value *value,
                      const char *path) {
    const char *text = weivel_json_as_string(value);
    double number = 0;
    int is_negative = 0;
    uint64_t magnitude = 0;
    if (text != NULL && into->kind == WEIVEL_STANDARD_DESCRIBED_U32 && into->type != NULL) {
        return give_enum(state, fields, into, text, path);
    }
    if (text == NULL && weivel_json_as_double(value, &number)) {
        if (fabs(number) > EXACT_LIMIT) {
            return give_refuse(state, path, "is past 2^53, where a JSON number is no longer exact",
                               "write the number as a text, in double quotes");
        }
        is_negative = number < 0;
        magnitude = (uint64_t)fabs(number);
    }
    if ((text == NULL ? weivel_json_kind_of(value) != WEIVEL_JSON_NUMBER || floor(number) != number
                      : !read_digits(text, &is_negative, &magnitude)) ||
        magnitude > most_of(into->kind, is_negative)) {
        return give_refuse(state, path, "is not a number its kind holds", "write a whole number in its range");
    }
    put_whole(into, is_negative, magnitude);
    return 1;
}

static int give_real(giving *state, const field *into, const weivel_json_value *value, const char *path) {
    const char *text = weivel_json_as_string(value);
    double number = 0;
    if (text != NULL && strcmp(text, "nan") == 0) {
        number = NAN;
    } else if (text != NULL && strcmp(text, "inf") == 0) {
        number = INFINITY;
    } else if (text != NULL && strcmp(text, "-inf") == 0) {
        number = -INFINITY;
    } else if (!weivel_json_as_double(value, &number)) {
        return give_refuse(state, path, "is not a number", "write a number, or \"nan\", \"inf\" or \"-inf\"");
    }
    memcpy(into->place, &number, sizeof number);
    return 1;
}

/* Texts and arrays. */

static int give_text(giving *state, const char **place, const weivel_json_value *value, const char *path) {
    const char *text = weivel_json_as_string(value);
    if (text == NULL || strlen(text) != weivel_json_string_length(value)) {
        return give_refuse(state, path, "is not a text without a NUL", "write it in double quotes");
    }
    *place = text;
    return 1;
}

static int give_byte(giving *state, uint8_t *place, const weivel_json_value *value, const char *path) {
    double number = -1;
    if (!weivel_json_as_double(value, &number) || number < 0 || number > 255 || floor(number) != number) {
        return give_refuse(state, path, "is not a byte", "write a whole number from 0 to 255");
    }
    *place = (uint8_t)number;
    return 1;
}

static size_t item_size(const field_list *fields, const field *into) {
    if (into->kind == WEIVEL_STANDARD_DESCRIBED_ARRAY) {
        return element_size(fields->description, into->element, into->type);
    }
    return into->kind == WEIVEL_STANDARD_DESCRIBED_BYTES ? 1 : sizeof(const char *);
}

static int give_items(giving *state, const field_list *fields, const field *into, const weivel_json_value *value,
                      const char *path) {
    size_t count = weivel_json_array_length(value);
    size_t size = item_size(fields, into);
    const field *counted = field_named(fields, into->count);
    unsigned char *items;
    size_t at;
    if (weivel_json_kind_of(value) != WEIVEL_JSON_ARRAY) {
        return give_refuse(state, path, "is not a list", "write its items in square brackets");
    }
    items = arena_take(state->from, count, size);
    for (at = 0; items != NULL && at < count; at++) {
        const weivel_json_value *item = weivel_json_array_at(value, at);
        const char *item_path = arena_item(state->from, path, at);
        void *place = items + at * size;
        field element = field_of_element(into, place);
        if (into->kind == WEIVEL_STANDARD_DESCRIBED_TEXTS    ? !give_text(state, place, item, item_path)
            : into->kind == WEIVEL_STANDARD_DESCRIBED_BYTES ? !give_byte(state, place, item, item_path)
                                                             : !give_field(state, fields, &element, item, item_path)) {
            return 0;
        }
    }
    memcpy(into->place, &items, sizeof items);
    memcpy(counted->place, &count, sizeof count);
    return items != NULL;
}

/* Values. */

int json_is_none(const weivel_json_value *value) {
    int is_none = 0;
    return weivel_json_object_size(value) == 1 &&
           weivel_json_as_bool(weivel_json_object_get(value, "$none"), &is_none) && is_none;
}

static int give_node(giving *state, weivel_standard_value *node, const weivel_json_value *value, const char *path);

static int give_node_text(giving *state, const char **text, size_t *length, const char *given, const char *path) {
    int is_whole = given != NULL;
    *text = given;
    *length = is_whole ? strlen(given) : 0;
    return is_whole || give_refuse(state, path, "is not a text without a NUL", "write it in double quotes");
}

static int give_list(giving *state, weivel_standard_value *node, const weivel_json_value *value, const char *path) {
    weivel_standard_value *items = arena_take(state->from, weivel_json_array_length(value), sizeof *items);
    node->kind = WEIVEL_STANDARD_VALUE_LIST;
    node->items = items;
    node->count = weivel_json_array_length(value);
    for (size_t at = 0; items != NULL && at < node->count; at++) {
        if (!give_node(state, &items[at], weivel_json_array_at(value, at), arena_item(state->from, path, at))) {
            return 0;
        }
    }
    return items != NULL;
}

static int give_record(giving *state, weivel_standard_value *node, const weivel_json_value *value, const char *path) {
    weivel_standard_entry *entries = arena_take(state->from, weivel_json_object_size(value), sizeof *entries);
    node->kind = WEIVEL_STANDARD_VALUE_RECORD;
    node->entries = entries;
    node->count = weivel_json_object_size(value);
    for (size_t at = 0; entries != NULL && at < node->count; at++) {
        const char *key = weivel_json_object_key_at(value, at);
        const char *step = arena_join(state->from, path, key);
        if (!give_node_text(state, &entries[at].key, &entries[at].key_length, key, step) ||
            !give_node(state, &entries[at].value, weivel_json_object_value_at(value, at), step)) {
            return 0;
        }
    }
    return entries != NULL;
}

static int give_node(giving *state, weivel_standard_value *node, const weivel_json_value *value, const char *path) {
    int is_true = 0;
    if (json_is_none(value)) {
        return give_refuse(state, path, "is no value where one must stand", "write a value, null included");
    }
    switch (weivel_json_kind_of(value)) {
    case WEIVEL_JSON_BOOL:
        weivel_json_as_bool(value, &is_true);
        node->kind = WEIVEL_STANDARD_VALUE_BOOLEAN;
        node->boolean = (uint32_t)is_true;
        return 1;
    case WEIVEL_JSON_NUMBER:
        node->kind = WEIVEL_STANDARD_VALUE_NUMBER;
        weivel_json_as_double(value, &node->number);
        return fabs(node->number) <= EXACT_LIMIT || floor(node->number) != node->number ||
               give_refuse(state, path, "is past 2^53, and a value holds no such whole number exactly",
                           "write a smaller number, or a text");
    case WEIVEL_JSON_STRING:
        node->kind = WEIVEL_STANDARD_VALUE_TEXT;
        return give_text(state, &node->text, value, path) &&
               give_node_text(state, &node->text, &node->length, node->text, path);
    case WEIVEL_JSON_ARRAY:
        return give_list(state, node, value, path);
    case WEIVEL_JSON_OBJECT:
        return give_record(state, node, value, path);
    default:
        node->kind = WEIVEL_STANDARD_VALUE_NULL;
        return 1;
    }
}

/* Structs, and any field. */

static int give_struct(giving *state, const field_list *fields, const field *into, void *base,
                       const weivel_json_value *value, const char *path) {
    field_list members;
    if (weivel_json_kind_of(value) != WEIVEL_JSON_OBJECT) {
        return give_refuse(state, path, "is not a struct", "write its members as {\"name\": value}");
    }
    return fields_of_struct(state->from, fields->description, type_named(fields->description, into->type), base,
                            state->age, &members) &&
           give_fields(state, &members, value, path);
}

static int give_held_struct(giving *state, const field_list *fields, const field *into, const weivel_json_value *value,
                            const char *path) {
    const weivel_standard_described_type *type = type_named(fields->description, into->type);
    uint32_t size = (uint32_t)(state->age == CALLER_OLDER ? type->first_shape : type->size);
    if (struct_is_sized(type)) {
        memcpy(into->place, &size, sizeof size);
    }
    return give_struct(state, fields, into, into->place, value, path);
}

static int give_pointer(giving *state, const field_list *fields, const field *into, const weivel_json_value *value,
                        const char *path) {
    void *made;
    if (into->element == WEIVEL_STANDARD_DESCRIBED_VALUE) {
        if (json_is_none(value)) {
            return 1;
        }
        made = arena_take(state->from, 1, sizeof(weivel_standard_value));
        memcpy(into->place, &made, sizeof made);
        return made != NULL && give_node(state, made, value, path);
    }
    if (is_null(value)) {
        return 1;
    }
    made = struct_empty(state->from, type_named(fields->description, into->type), state->age);
    memcpy(into->place, &made, sizeof made);
    return made != NULL && give_struct(state, fields, into, made, value, path);
}

static int give_field(giving *state, const field_list *fields, const field *into, const weivel_json_value *value,
                      const char *path) {
    if (is_whole_kind(into->kind)) {
        return give_whole(state, fields, into, value, path);
    }
    switch (into->kind) {
    case WEIVEL_STANDARD_DESCRIBED_F64:
        return give_real(state, into, value, path);
    case WEIVEL_STANDARD_DESCRIBED_TEXT:
        return is_null(value) || give_text(state, into->place, value, path);
    case WEIVEL_STANDARD_DESCRIBED_TEXTS:
    case WEIVEL_STANDARD_DESCRIBED_BYTES:
    case WEIVEL_STANDARD_DESCRIBED_ARRAY:
        return is_null(value) || give_items(state, fields, into, value, path);
    case WEIVEL_STANDARD_DESCRIBED_STRUCT:
        return give_held_struct(state, fields, into, value, path);
    case WEIVEL_STANDARD_DESCRIBED_POINTER:
        return give_pointer(state, fields, into, value, path);
    case WEIVEL_STANDARD_DESCRIBED_VALUE:
        return json_is_none(value) || give_node(state, into->place, value, path);
    case WEIVEL_STANDARD_DESCRIBED_HANDLE:
    case WEIVEL_STANDARD_DESCRIBED_DEFINITION:
        return give_reference(state, fields, into, value, path);
    default:
        return give_refuse(state, path, "is a table known only while the program runs, or its description",
                           "leave it out: a calls file cannot reach what it holds");
    }
}

/** An answer among the inputs says only that NULL is handed in for it. */
static int give_no_place(giving *state, const field *into, const weivel_json_value *value, const char *path) {
    if (!is_null(value)) {
        return give_refuse(state, path, "is an answer or a refusal",
                           "write what it holds after the status, or null here to hand in NULL for it");
    }
    *into->handed = NULL;
    return 1;
}

int give_fields(giving *state, const field_list *fields, const weivel_json_value *object, const char *path) {
    size_t at;
    for (at = 0; at < weivel_json_object_size(object); at++) {
        const char *name = weivel_json_object_key_at(object, at);
        const weivel_json_value *value = weivel_json_object_value_at(object, at);
        const field *into = field_named(fields, name);
        const char *step = arena_join(state->from, path, name);
        int is_answer = into != NULL && into->role != 0 && into->role != WEIVEL_STANDARD_DESCRIBED_INPUT;
        if (into == NULL || (state->is_expected && into->role == WEIVEL_STANDARD_DESCRIBED_INPUT)) {
            return give_refuse(state, step, "is no name that can stand there", "write a name of the contract's text");
        }
        if (field_is_hidden(fields, into) || (field_is_count(fields, into) && !state->is_expected)) {
            return give_refuse(state, step, "is filled by itself", "leave it out");
        }
        state->is_skipped |= into->is_past && !state->is_expected;
        if (is_answer && !state->is_expected ? !give_no_place(state, into, value, step)
                                             : !give_field(state, fields, into, value, step)) {
            return 0;
        }
    }
    return !state->from->failed;
}

int give_checks_inputs(giving *state, const field_list *parameters, const weivel_json_value *inputs) {
    size_t at;
    for (at = 0; at < parameters->count; at++) {
        const field *asked = &parameters->fields[at];
        size_t given;
        int is_given = asked->role != WEIVEL_STANDARD_DESCRIBED_INPUT || field_is_count(parameters, asked);
        for (given = 0; !is_given && given < weivel_json_object_size(inputs); given++) {
            is_given = strcmp(weivel_json_object_key_at(inputs, given), asked->name) == 0;
        }
        if (!is_given) {
            return give_refuse(state, asked->name, "is an input the line does not give",
                               "write it, with null for none");
        }
    }
    return 1;
}
