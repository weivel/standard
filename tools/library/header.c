#include "library.h"

#include <string.h>

#include "allocation.h"
#include "checked.h"
#include "contract_origins.h"
#include "declared.h"
#include "patterns.h"

#include "weivel/descriptions.h"

/** What operations answer unless the request names another type. */
#define OWN_STATUS "weivel_status"

typedef enum name_kind { NAME_OF_STRUCT, NAME_OF_ENUM, NAME_OF_ENTRY, NAME_OF_HANDLE } name_kind;

/** One name the header declares, all of them in C's one space of names. */
typedef struct declared_name {
    const char *name;
    name_kind kind;
    declared_text text;
    /** The other header declaring it, NULL for one this header declares. */
    const char *include;
    int is_used;
    /** Left to its header by the request, so what that declares is held to the text. */
    int is_left;
    /** The id of the contract a definition is, NULL for any other struct. */
    const char *contract;
    const weivel_standard_description *description;
    const weivel_standard_described_type *type;
    const weivel_standard_described_enum *enumeration;
    /** The structs it needs, `need_count` of the list's from `first_need` on. */
    size_t first_need;
    size_t need_count;
    size_t next_need;
    /** The last search that came through here, so none goes in a circle. */
    size_t searched;
    int is_placed;
    int is_forward;
} declared_name;

/** A struct another needs: whole before it when held by value, by name alone when it is pointed at. */
typedef struct struct_need {
    size_t name;
    int is_held;
} struct_need;

typedef struct header_making {
    const weivel_standard_contracts *contracts;
    const header_request *request;
    written_text *why;
    declared_name *names;
    size_t count;
    size_t room;
    struct_need *needs;
    size_t need_count;
    size_t need_room;
    /** The names in the order they are declared, and the ones a walk stands on. */
    size_t *order;
    size_t placed;
    size_t *path;
    size_t searches;
} header_making;

static int out_of_memory(header_making *state) {
    state->why->failed = 1;
    return 0;
}

/** Room for one more of `count` items of `size` bytes; 0 when memory ran out. */
static int make_room(header_making *state, void **items, size_t *room, size_t count, size_t size) {
    size_t wanted = *room == 0 ? 64 : *room * 2;
    void *grown;
    if (count < *room) {
        return 1;
    }
    grown = weivel_standard_memory_reallocate(*items, wanted * size);
    if (grown == NULL) {
        return out_of_memory(state);
    }
    *items = grown;
    *room = wanted;
    return 1;
}

/* Every name. */

static declared_name *find_name(const header_making *state, const char *name) {
    size_t at;
    for (at = 0; at < state->count; at++) {
        if (strcmp(state->names[at].name, name) == 0) {
            return &state->names[at];
        }
    }
    return NULL;
}

/** Takes over the texts of `name`, which one that stands there already must say as well. */
static int add_name(header_making *state, declared_name *name) {
    declared_name *there = find_name(state, name->name);
    int is_same;
    if (name->text.doc.failed || name->text.body.failed) {
        declared_release(&name->text);
        return out_of_memory(state);
    }
    if (there == NULL) {
        if (!make_room(state, (void **)&state->names, &state->room, state->count, sizeof *state->names)) {
            declared_release(&name->text);
            return 0;
        }
        state->names[state->count++] = *name;
        return 1;
    }
    is_same = there->kind == name->kind && declared_is_same(&there->text, &name->text);
    declared_release(&name->text);
    there->is_used = there->is_used || name->include == NULL;
    if (!is_same) {
        written_put(state->why, "the name `%s` stands for two things, and a C header declares it once. Fix: give one of "
                    "them another name, or copy a struct of another library as it is there",
                    name->name);
    }
    return is_same;
}

static int add_handle(header_making *state, const char *name, const char *include) {
    declared_name handle;
    memset(&handle, 0, sizeof handle);
    handle.name = name;
    handle.kind = NAME_OF_HANDLE;
    handle.include = include;
    return add_name(state, &handle);
}

static int add_struct(header_making *state, const weivel_standard_description *description,
                      const weivel_standard_described_type *type, const char *contract, const char *include) {
    declared_name named;
    size_t at;
    memset(&named, 0, sizeof named);
    named.name = type->name;
    named.kind = NAME_OF_STRUCT;
    named.include = include;
    named.contract = strcmp(type->name, description->definition) == 0 ? contract : NULL;
    named.description = description;
    named.type = type;
    declare_struct(&named.text, description, type, type->name, OWN_STATUS);
    if (!add_name(state, &named)) {
        return 0;
    }
    for (at = 0; at < type->member_count; at++) {
        if (type->members[at].kind == WEIVEL_STANDARD_DESCRIBED_HANDLE &&
            !add_handle(state, type->members[at].type, include)) {
            return 0;
        }
    }
    return 1;
}

static int add_enum(header_making *state, const weivel_standard_described_enum *described, const char *include) {
    declared_name named;
    size_t at;
    memset(&named, 0, sizeof named);
    named.name = described->name;
    named.kind = NAME_OF_ENUM;
    named.include = include;
    named.enumeration = described;
    declare_enum(&named.text, described);
    if (!add_name(state, &named)) {
        return 0;
    }
    for (at = 0; at < described->entry_count; at++) {
        declared_name entry;
        memset(&entry, 0, sizeof entry);
        entry.name = described->entries[at].name;
        entry.kind = NAME_OF_ENTRY;
        entry.include = include;
        written_put(&entry.text.body, "%s", described->name);
        if (!add_name(state, &entry)) {
            return 0;
        }
    }
    return 1;
}

static int add_handles_of_operations(header_making *state, const weivel_standard_description *description,
                                     const char *include) {
    size_t operation;
    size_t at;
    for (operation = 0; operation < description->operation_count; operation++) {
        const weivel_standard_described_operation *described = &description->operations[operation];
        for (at = 0; at < described->parameter_count; at++) {
            if (described->parameters[at].kind == WEIVEL_STANDARD_DESCRIBED_HANDLE &&
                !add_handle(state, described->parameters[at].type, include)) {
                return 0;
            }
        }
    }
    return 1;
}

static int add_description(header_making *state, const weivel_standard_description *description, const char *contract,
                           const char *include) {
    const char *reserved = declared_reserved_name(description);
    size_t at;
    if (reserved != NULL) {
        written_put(state->why, "`%s` is a word of C, of C++ or of the standard's headers, and `%s` gives it to "
                    "something else. Fix: give it another name",
                    reserved, description->definition);
        return 0;
    }
    for (at = 0; at < description->type_count; at++) {
        if (!add_struct(state, description, &description->types[at], contract, include)) {
            return 0;
        }
    }
    for (at = 0; at < description->enum_count; at++) {
        if (!add_enum(state, &description->enums[at], include)) {
            return 0;
        }
    }
    for (at = 0; at < description->definition_count; at++) {
        const weivel_standard_description *nested = description->definitions[at];
        const char *origin = include == NULL ? weivel_standard_contract_origin(state->contracts, nested) : NULL;
        if (!add_description(state, nested, origin, include)) {
            return 0;
        }
    }
    return add_handles_of_operations(state, description, include);
}

static int add_standards_names(header_making *state) {
    if (weivel_standard_config_description() == NULL) {
        return out_of_memory(state);
    }
    return add_description(state, weivel_standard_config_description(), NULL, "weivel/services.h") &&
           add_description(state, weivel_standard_secrets_description(), NULL, "weivel/services.h") &&
           add_description(state, weivel_standard_paths_description(), NULL, "weivel/services.h") &&
           add_description(state, weivel_standard_log_description(), NULL, "weivel/services.h") &&
           add_description(state, weivel_standard_events_description(), NULL, "weivel/events.h");
}

static int add_every_name(header_making *state) {
    size_t count = 0;
    const weivel_standard_contract *all = weivel_standard_contracts_all(state->contracts, &count);
    size_t at;
    if (!add_standards_names(state)) {
        return 0;
    }
    for (at = 0; at < count; at++) {
        if (!add_description(state, all[at].description, all[at].id, NULL)) {
            return 0;
        }
    }
    return 1;
}

/* What other headers declare. */

static int refuse_header(header_making *state, const declared_elsewhere *named) {
    written_put(state->why,
                "`%s` is no header an #include can name. Fix: write its path as it stands between the quotes, with `/` "
                "between folders",
                named->header);
    return 0;
}

static int is_header(const char *header) {
    size_t at;
    for (at = 0; header[at] != '\0'; at++) {
        if ((unsigned char)header[at] < 0x20 || header[at] == '"' || header[at] == '\\') {
            return 0;
        }
    }
    return at > 0;
}

/** Leaves the type to its header, once, and never one the standard's headers declare. */
static int leave_type(header_making *state, const declared_elsewhere *named) {
    declared_name *name = find_name(state, named->type);
    if (!is_header(named->header)) {
        return refuse_header(state, named);
    }
    if (name == NULL || name->kind == NAME_OF_ENTRY || (name->include != NULL && !name->is_used)) {
        written_put(state->why, "no contract names a type `%s`. Fix: name a struct, an enum or a handle of the text",
                    named->type);
        return 0;
    }
    if (name->include != NULL) {
        written_put(state->why, "`%s` comes from \"%s\" already. Fix: name the type once, and none of the standard's",
                    named->type, name->include);
        return 0;
    }
    name->include = named->header;
    name->is_used = 1;
    name->is_left = 1;
    return 1;
}

/** An enum stays, since a struct holds its number as a uint32_t and the header declaring the struct may not know it. */
static size_t take_along(header_making *state, const char *type, const char *include, size_t *waiting, size_t count) {
    declared_name *name = type == NULL ? NULL : find_name(state, type);
    if (name != NULL && name->include == NULL && name->kind != NAME_OF_ENUM) {
        name->include = include;
        name->is_left = 1;
        waiting[count++] = (size_t)(name - state->names);
    }
    return count;
}

/** The type of a member is that of its struct but for a described definition, which names the member beside it. */
static size_t take_members_along(header_making *state, const declared_name *name, size_t *waiting, size_t count) {
    size_t at;
    for (at = 0; at < name->type->member_count; at++) {
        const weivel_standard_described_member *member = &name->type->members[at];
        if (member->kind != WEIVEL_STANDARD_DESCRIBED_DESCRIBED_DEFINITION) {
            count = take_along(state, member->type, name->include, waiting, count);
        }
    }
    return count;
}

static size_t take_operations_along(header_making *state, const declared_name *name, size_t *waiting, size_t count) {
    const weivel_standard_description *description = name->description;
    size_t operation;
    size_t at;
    if (strcmp(name->name, description->definition) != 0) {
        return count;
    }
    for (operation = 0; operation < description->operation_count; operation++) {
        const weivel_standard_described_operation *described = &description->operations[operation];
        for (at = 0; at < described->parameter_count; at++) {
            count = take_along(state, described->parameters[at].type, name->include, waiting, count);
        }
    }
    return count;
}

/** Leaves to its header every struct and handle the one named is made of, but for one named with a header itself. */
static void leave_what_it_is_made_of(header_making *state, const char *type, size_t *waiting) {
    size_t count = 0;
    waiting[count++] = (size_t)(find_name(state, type) - state->names);
    while (count > 0) {
        const declared_name *name = &state->names[waiting[--count]];
        if (name->kind == NAME_OF_STRUCT) {
            count = take_members_along(state, name, waiting, count);
            count = take_operations_along(state, name, waiting, count);
        }
    }
}

/** An enum of the text may be the status when the request leaves it to a header too. */
static int is_name_of_the_text(const header_making *state, const char *type) {
    const declared_name *name = find_name(state, type);
    return name != NULL && !(name->is_left && name->kind == NAME_OF_ENUM);
}

static int check_status(header_making *state) {
    const declared_elsewhere *status = &state->request->status;
    if (status->type == NULL) {
        return 1;
    }
    if (!is_header(status->header)) {
        return refuse_header(state, status);
    }
    if (!weivel_standard_matches_identifier(status->type, strlen(status->type))) {
        written_put(state->why, "`%s` is no name of a type. Fix: name the type operations answer", status->type);
        return 0;
    }
    if (declared_is_reserved(status->type)) {
        written_put(state->why, "`%s` is a word of C, of C++ or of the standard's headers, and no status of your own. "
                    "Fix: name the type your header declares, or leave `--status` out to answer `weivel_status`",
                    status->type);
        return 0;
    }
    if (is_name_of_the_text(state, status->type)) {
        written_put(state->why, "`%s` is declared by a contract or by the standard, and is no status. Fix: name the "
                    "type your header declares for what operations answer",
                    status->type);
        return 0;
    }
    return 1;
}

static int leave_every_type(header_making *state) {
    const header_request *request = state->request;
    size_t *waiting;
    size_t at;
    for (at = 0; at < request->type_count; at++) {
        if (!leave_type(state, &request->types[at])) {
            return 0;
        }
    }
    waiting = weivel_standard_memory_allocate_zeroed(state->count + 1, sizeof *waiting);
    if (waiting == NULL) {
        return out_of_memory(state);
    }
    for (at = 0; at < request->type_count; at++) {
        leave_what_it_is_made_of(state, request->types[at].type, waiting);
    }
    weivel_standard_memory_release(waiting);
    return check_status(state);
}

/* What each struct needs. */

static int add_need(header_making *state, uint32_t kind, uint32_t element, const char *type) {
    int is_held = kind == WEIVEL_STANDARD_DESCRIBED_STRUCT;
    if (type == NULL || (!is_held && kind != WEIVEL_STANDARD_DESCRIBED_DEFINITION &&
                         element != WEIVEL_STANDARD_DESCRIBED_STRUCT)) {
        return 1;
    }
    if (!make_room(state, (void **)&state->needs, &state->need_room, state->need_count, sizeof *state->needs)) {
        return 0;
    }
    state->needs[state->need_count].name = (size_t)(find_name(state, type) - state->names);
    state->needs[state->need_count++].is_held = is_held;
    return 1;
}

static int add_needs_of(header_making *state, declared_name *name) {
    const weivel_standard_description *description = name->description;
    size_t operation;
    size_t at;
    name->first_need = state->need_count;
    for (at = 0; at < name->type->member_count; at++) {
        const weivel_standard_described_member *member = &name->type->members[at];
        if (!add_need(state, member->kind, member->element, member->type)) {
            return 0;
        }
    }
    for (operation = 0; strcmp(name->name, description->definition) == 0 && operation < description->operation_count;
         operation++) {
        const weivel_standard_described_operation *described = &description->operations[operation];
        for (at = 0; at < described->parameter_count; at++) {
            const weivel_standard_described_parameter *parameter = &described->parameters[at];
            if (!add_need(state, parameter->kind, parameter->element, parameter->type)) {
                return 0;
            }
        }
    }
    name->need_count = state->need_count - name->first_need;
    return 1;
}

static int add_every_need(header_making *state) {
    size_t at;
    for (at = 0; at < state->count; at++) {
        if (state->names[at].kind == NAME_OF_STRUCT && !add_needs_of(state, &state->names[at])) {
            return 0;
        }
    }
    return 1;
}

/* The order. */

/** Whether `from` needs `wanted`, however far, so the two are of one ring when `wanted` needs `from`. */
static int needs(header_making *state, size_t from, size_t wanted, size_t *waiting) {
    size_t count = 0;
    size_t search = ++state->searches;
    waiting[count++] = from;
    state->names[from].searched = search;
    while (count > 0) {
        const declared_name *name = &state->names[waiting[--count]];
        size_t at;
        if (name == &state->names[wanted]) {
            return 1;
        }
        for (at = 0; at < name->need_count; at++) {
            declared_name *needed = &state->names[state->needs[name->first_need + at].name];
            if (needed->searched != search) {
                needed->searched = search;
                waiting[count++] = (size_t)(needed - state->names);
            }
        }
    }
    return 0;
}

/**
 * The next struct to stand before `name`, or the list's count when every one does. One of the same ring that is only
 * pointed at stands anywhere, declared ahead by its name, so what is left has an order: no struct holds itself.
 */
static size_t next_before(header_making *state, size_t name, size_t *waiting) {
    declared_name *placing = &state->names[name];
    while (placing->next_need < placing->need_count) {
        const struct_need *need = &state->needs[placing->first_need + placing->next_need++];
        declared_name *needed = &state->names[need->name];
        if (needed->is_placed || need->name == name) {
            continue;
        }
        if (!need->is_held && needs(state, need->name, name, waiting)) {
            needed->is_forward = 1;
        } else {
            return need->name;
        }
    }
    return state->count;
}

/** Places a struct and all it needs before it, walking without recursion since a chain is as long as a text. */
static void place(header_making *state, size_t name, size_t *waiting) {
    size_t depth = 0;
    state->path[depth++] = name;
    while (depth > 0) {
        size_t standing = state->path[depth - 1];
        size_t before = next_before(state, standing, waiting);
        if (before < state->count) {
            state->path[depth++] = before;
        } else {
            state->names[standing].is_placed = 1;
            state->order[state->placed++] = standing;
            depth--;
        }
    }
}

static int place_every_struct(header_making *state) {
    size_t *waiting = weivel_standard_memory_allocate_zeroed(state->count + 1, sizeof *waiting);
    size_t at;
    state->order = weivel_standard_memory_allocate_zeroed(state->count + 1, sizeof *state->order);
    state->path = weivel_standard_memory_allocate_zeroed(state->count + 1, sizeof *state->path);
    if (waiting == NULL || state->order == NULL || state->path == NULL) {
        weivel_standard_memory_release(waiting);
        return out_of_memory(state);
    }
    for (at = 0; at < state->count; at++) {
        if (state->names[at].kind == NAME_OF_STRUCT && !state->names[at].is_placed) {
            place(state, at, waiting);
        }
    }
    weivel_standard_memory_release(waiting);
    return 1;
}

/* The header. */

static int is_own(const declared_name *name, name_kind kind) {
    return name->kind == kind && name->include == NULL;
}

static int uses_include(const header_making *state, const char *include) {
    size_t at;
    for (at = 0; at < state->count; at++) {
        if (state->names[at].is_used && state->names[at].include != NULL &&
            strcmp(state->names[at].include, include) == 0) {
            return 1;
        }
    }
    return 0;
}

/** Whether a struct the header spells holds `type`: one of its own, or the copy of one left to another header. */
static int spells(const header_making *state, const char *type) {
    size_t at;
    for (at = 0; at < state->count; at++) {
        const declared_name *name = &state->names[at];
        int is_spelled = name->kind == NAME_OF_STRUCT && (name->include == NULL || name->is_left);
        if (is_spelled && strstr(name->text.body.bytes, type) != NULL) {
            return 1;
        }
    }
    return 0;
}

static void put_include(written_text *text, const char *include, int is_needed) {
    if (is_needed) {
        written_put(text, "#include \"%s\"\n", include);
    }
}

/** The headers of the request in its order, the status's last, each once. */
static void put_requested_includes(const header_making *state, written_text *text) {
    const header_request *request = state->request;
    size_t at;
    for (at = 0; at <= request->type_count; at++) {
        const char *header = at < request->type_count ? request->types[at].header : request->status.header;
        size_t before = 0;
        while (header != NULL && before < at && strcmp(request->types[before].header, header) != 0) {
            before++;
        }
        put_include(text, header, header != NULL && before == at);
    }
}

static void put_guard(written_text *text, const char *directive, const char *id) {
    written_put(text, "%s ", directive);
    checked_put_macro(text, id);
    written_put(text, "_H\n");
}

static void put_beginning(const header_making *state, written_text *text) {
    size_t count = 0;
    const char *id = weivel_standard_contracts_all(state->contracts, &count)[0].id;
    put_guard(text, "#ifndef", id);
    put_guard(text, "#define", id);
    written_put(text, "\n#include <stddef.h>\n#include <stdint.h>\n\n");
    put_include(text, "weivel/core.h", state->request->status.type == NULL);
    put_include(text, "weivel/description.h", spells(state, "weivel_standard_description "));
    put_include(text, "weivel/events.h", uses_include(state, "weivel/events.h"));
    put_include(text, "weivel/services.h", uses_include(state, "weivel/services.h"));
    put_include(text, "weivel/value.h", spells(state, "weivel_standard_value"));
    put_requested_includes(state, text);
}

/** Holds what the headers of the request declare to what the text says of it. */
static void put_checks(const header_making *state, written_text *text) {
    size_t count = 0;
    const char *id = weivel_standard_contracts_all(state->contracts, &count)[0].id;
    const char *status = state->request->status.type;
    size_t at;
    if (status == NULL && state->request->type_count == 0) {
        return;
    }
    checked_begin(text, id);
    if (status != NULL) {
        checked_status(text, id, status);
    }
    for (at = 0; at < state->count; at++) {
        const declared_name *name = &state->names[at];
        if (name->is_left && name->kind == NAME_OF_ENUM) {
            checked_enum(text, id, name->enumeration);
        } else if (name->is_left && name->kind == NAME_OF_STRUCT) {
            checked_struct(text, id, name->description, name->type, status == NULL ? OWN_STATUS : status);
        }
    }
    checked_end(text, id);
}

static void put_ahead(const header_making *state, written_text *text) {
    const char *before = "\n";
    size_t at;
    for (at = 0; at < state->count; at++) {
        const declared_name *name = &state->names[at];
        if (is_own(name, NAME_OF_HANDLE) || (is_own(name, NAME_OF_STRUCT) && name->is_forward)) {
            written_put(text, "%stypedef struct %s %s;\n", before, name->name, name->name);
            before = "";
        }
    }
}

/** A struct is compared with its other copies while it answers weivel's status, and spelled anew with another. */
static void put_body(const header_making *state, written_text *text, const declared_name *name) {
    const char *status = state->request->status.type;
    declared_text spelled;
    if (name->kind != NAME_OF_STRUCT || status == NULL) {
        written_put(text, "%s", name->text.body.bytes);
        return;
    }
    memset(&spelled, 0, sizeof spelled);
    declare_struct(&spelled, name->description, name->type, name->name, status);
    text->failed = text->failed || spelled.doc.failed || spelled.body.failed;
    if (!text->failed) {
        written_put(text, "%s", spelled.body.bytes);
    }
    declared_release(&spelled);
}

static void put_declaration(const header_making *state, written_text *text, const declared_name *name) {
    written_put(text, "\n");
    if (name->contract != NULL) {
        written_put(text, "/** The contract `%s`. %s */\n", name->contract, name->text.doc.bytes);
    } else if (name->text.doc.length > 0) {
        written_put(text, "/** %s */\n", name->text.doc.bytes);
    }
    put_body(state, text, name);
}

static void put_header(const header_making *state, written_text *text) {
    size_t at;
    put_beginning(state, text);
    put_checks(state, text);
    put_ahead(state, text);
    for (at = 0; at < state->count; at++) {
        if (is_own(&state->names[at], NAME_OF_ENUM)) {
            put_declaration(state, text, &state->names[at]);
        }
    }
    for (at = 0; at < state->placed; at++) {
        if (is_own(&state->names[state->order[at]], NAME_OF_STRUCT)) {
            put_declaration(state, text, &state->names[state->order[at]]);
        }
    }
    written_put(text, "\n#endif\n");
}

static void release_making(header_making *state) {
    size_t at;
    for (at = 0; at < state->count; at++) {
        declared_release(&state->names[at].text);
    }
    weivel_standard_memory_release(state->names);
    weivel_standard_memory_release(state->needs);
    weivel_standard_memory_release(state->order);
    weivel_standard_memory_release(state->path);
}

int library_header(const weivel_standard_contracts *contracts, const header_request *request, written_text *text,
                   written_text *why) {
    header_making state;
    int is_made;
    memset(&state, 0, sizeof state);
    state.contracts = contracts;
    state.request = request;
    state.why = why;
    is_made = add_every_name(&state) && leave_every_type(&state) && add_every_need(&state) &&
              place_every_struct(&state);
    if (is_made) {
        put_header(&state, text);
        why->failed = why->failed || text->failed;
    }
    release_making(&state);
    return is_made && !why->failed;
}
