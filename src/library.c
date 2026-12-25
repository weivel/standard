#include "weivel/library.h"

#include "weivel/json.h"

#include "allocation.h"
#include "patterns.h"
#include "report.h"
#include "sized.h"

#include <string.h>

typedef weivel_standard_field_path field_path;
typedef weivel_standard_refusal_texts refusal_texts;

/** `is_described` is whether the declaration names, in `describedBy`, the text its tables are described in. */
typedef struct checking {
    weivel_standard_refusal *refusal;
    weivel_status status;
    int is_described;
} checking;

typedef int (*text_rule)(const char *text, size_t length);

/** A string field and its rule: `broken` completes "<field> ..." when the rule refuses, `fix` is the schema's. */
typedef struct text_field {
    const char *key;
    text_rule rule;
    const char *broken;
    const char *fix;
} text_field;

#define LIBRARY_FIRST_SHAPE (offsetof(weivel_standard_library, storage) + sizeof(void *))

typedef struct library_storage {
    weivel_json_value *document;
    weivel_standard_library_service *services;
    weivel_standard_library_function *functions;
    const char **descriptions;
    weivel_standard_library_contract *contracts;
    weivel_standard_library_made *made_at_run_time;
} library_storage;

typedef struct context_name {
    const char *name;
    uint32_t fact;
} context_name;

typedef struct kind_name {
    const char *name;
    uint32_t kind;
} kind_name;

static const kind_name KIND_NAMES[] = {{"bytes", WEIVEL_STANDARD_FUNCTION_BYTES},
                                       {"definition", WEIVEL_STANDARD_FUNCTION_DEFINITION}};

static const context_name CONTEXT_NAMES[] = {{"environment", WEIVEL_STANDARD_CONTEXT_ENVIRONMENT},
                                             {"home", WEIVEL_STANDARD_CONTEXT_HOME},
                                             {"arguments", WEIVEL_STANDARD_CONTEXT_ARGUMENTS}};

#define COUNT_OF(array) (sizeof(array) / sizeof((array)[0]))

static int is_lowercase_or_digit(char byte) {
    return (byte >= 'a' && byte <= 'z') || (byte >= '0' && byte <= '9');
}

static int is_letter_or_digit(char byte) {
    return is_lowercase_or_digit(byte) || (byte >= 'A' && byte <= 'Z');
}

static int matches_function_name(const char *text, size_t length) {
    size_t at;
    if (length == 0 || text[0] < 'a' || text[0] > 'z') {
        return 0;
    }
    for (at = 1; at < length; at++) {
        if (!is_letter_or_digit(text[at])) {
            return 0;
        }
    }
    return 1;
}

static int is_not_empty(const char *text, size_t length) {
    (void)text;
    return length > 0;
}

static const text_field IMPORT_NAME = {"importName", weivel_standard_matches_import_name,
                                       "is not lowercase words joined by single hyphens or dots, or names a Windows "
                                       "device",
                                       "use lowercase words joined by single hyphens or dots that do not begin with a "
                                       "Windows device name such as \"con\" or \"com1\", for example \"echo\""};
static const text_field VERSION = {"version", is_not_empty, "is empty",
                                   "set \"version\" to the library's version, for example \"0.1.0\""};
static const text_field RELEASE = {"release", weivel_standard_matches_identifier, "is not a C identifier",
                                   "name the exported release function as a C identifier, for example "
                                   "\"echo_release\""};
static const text_field SERVICE_ID = {"id", weivel_standard_matches_service_id, "is not lowercase words joined by single hyphens or dots",
                                      "use lowercase words joined by single hyphens or dots, for example \"echo\" "
                                      "or \"weivel.host\""};
static const text_field FUNCTION_NAME = {"name", matches_function_name,
                                         "does not start with a lowercase letter and hold letters and digits only",
                                         "start \"name\" with a lowercase letter and use letters and digits only, for "
                                         "example \"repeat\""};
static const text_field FUNCTION_SYMBOL = {"symbol", weivel_standard_matches_identifier, "is not a C identifier",
                                           "use a C identifier for the exported symbol, for example \"echo_repeat\""};
static const text_field DESCRIPTION = {"description", weivel_standard_matches_identifier, "is not a C identifier",
                                       "use a C identifier for the exported symbol answering the description, for "
                                       "example \"echo_description\""};

static const text_field DESCRIBED_BY = {"describedBy", weivel_standard_matches_identifier, "is not a C identifier",
                                        "use a C identifier for the exported function answering the text of the "
                                        "library's contracts, for example \"echo_contracts\""};

static const text_field CAPABILITY = {"capability", weivel_standard_matches_capability_id,
                                      "is not lowercase words joined by single hyphens or dots",
                                      "use lowercase words joined by single hyphens or dots, for example "
                                      "\"echo.provider\""};

#define MADE_AT_RUN_TIME "madeAtRunTime"

static const char *subject_of(const char *path) {
    return path[0] == '\0' ? "the declaration" : path;
}

/** `fix` may hold one %s, which names the field. */
static int refuse(checking *state, uint32_t code, const field_path *path, const char *what, const char *fix) {
    refusal_texts texts = {NULL, NULL, NULL};
    if (state->refusal == NULL) {
        state->status = WEIVEL_STATUS_REFUSED;
        return 0;
    }
    texts.path = weivel_standard_path_text(path);
    if (texts.path != NULL) {
        texts.detail = weivel_standard_format_text("%s %s", subject_of(texts.path), what);
        texts.fix = weivel_standard_format_text(fix, subject_of(texts.path));
    }
    state->status =
        weivel_standard_fill_refusal(state->refusal, code, texts) ? WEIVEL_STATUS_REFUSED : WEIVEL_STATUS_OUT_OF_MEMORY;
    return 0;
}

static int refuse_wrong_type(checking *state, const weivel_json_value *value, const field_path *path,
                             const char *expected) {
    refusal_texts texts = {NULL, NULL, NULL};
    if (state->refusal == NULL) {
        state->status = WEIVEL_STATUS_REFUSED;
        return 0;
    }
    texts.path = weivel_standard_path_text(path);
    if (texts.path != NULL) {
        texts.detail = weivel_standard_format_text("%s is %s, where %s is needed", subject_of(texts.path),
                                                   weivel_standard_kind_phrase(value), expected);
        texts.fix = weivel_standard_format_text("write %s as %s", subject_of(texts.path), expected);
    }
    state->status = weivel_standard_fill_refusal(state->refusal, WEIVEL_STANDARD_REFUSAL_WRONG_TYPE, texts)
                        ? WEIVEL_STATUS_REFUSED
                        : WEIVEL_STATUS_OUT_OF_MEMORY;
    return 0;
}

static int refuse_missing(checking *state, const field_path *path) {
    return refuse(state, WEIVEL_STANDARD_REFUSAL_MISSING_FIELD, path, "is missing, and a declaration requires it",
                  "add %s");
}

static int check_object(checking *state, const weivel_json_value *value, const field_path *path) {
    return weivel_json_kind_of(value) == WEIVEL_JSON_OBJECT || refuse_wrong_type(state, value, path, "an object");
}

static int check_string(checking *state, const weivel_json_value *value, const field_path *path) {
    const char *text = weivel_json_as_string(value);
    if (text == NULL) {
        return refuse_wrong_type(state, value, path, "a string");
    }
    if (strlen(text) != weivel_json_string_length(value)) {
        return refuse(state, WEIVEL_STANDARD_REFUSAL_UNREPRESENTABLE, path,
                      "holds a NUL character, which a C string cannot carry", "remove the NUL character from %s");
    }
    return 1;
}

static int check_text_field(checking *state, const weivel_json_value *object, const field_path *parent,
                            const text_field *field) {
    const weivel_json_value *value = weivel_json_object_get(object, field->key);
    field_path path = {parent, field->key, 0};
    if (value == NULL) {
        return refuse_missing(state, &path);
    }
    if (!check_string(state, value, &path)) {
        return 0;
    }
    if (!field->rule(weivel_json_as_string(value), weivel_json_string_length(value))) {
        return refuse(state, WEIVEL_STANDARD_REFUSAL_INVALID_VALUE, &path, field->broken, field->fix);
    }
    return 1;
}

typedef int (*item_check)(checking *state, const weivel_json_value *item, const field_path *path);

/** A required array of at least one item, each passing `check`. */
static int check_list(checking *state, const weivel_json_value *object, const field_path *parent, const char *key,
                      item_check check) {
    const weivel_json_value *value = weivel_json_object_get(object, key);
    field_path path = {parent, key, 0};
    size_t at;
    if (value == NULL) {
        return refuse_missing(state, &path);
    }
    if (weivel_json_kind_of(value) != WEIVEL_JSON_ARRAY) {
        return refuse_wrong_type(state, value, &path, "an array");
    }
    if (weivel_json_array_length(value) == 0) {
        return refuse(state, WEIVEL_STANDARD_REFUSAL_INVALID_VALUE, &path, "is empty, and needs at least one item",
                      "list at least one item in %s");
    }
    for (at = 0; at < weivel_json_array_length(value); at++) {
        field_path item = {&path, NULL, at};
        if (!check(state, weivel_json_array_at(value, at), &item)) {
            return 0;
        }
    }
    return 1;
}

/** The weivel_standard_function_kind `name` stands for, 0 for none. */
static uint32_t kind_named(const char *name) {
    size_t at;
    for (at = 0; at < COUNT_OF(KIND_NAMES); at++) {
        if (strcmp(name, KIND_NAMES[at].name) == 0) {
            return KIND_NAMES[at].kind;
        }
    }
    return 0;
}

/** The kind of a function, or of a service, whose `kind` has passed its check. */
static uint32_t kind_of(const weivel_json_value *function) {
    return kind_named(weivel_json_as_string(weivel_json_object_get(function, "kind")));
}

/** A service that states its own `kind` serves a table, whose function stands in the text `describedBy` answers. */
static int serves_a_table(const weivel_json_value *service) {
    return weivel_json_object_get(service, "kind") != NULL;
}

static int check_kind(checking *state, const weivel_json_value *function, const field_path *parent) {
    const weivel_json_value *value = weivel_json_object_get(function, "kind");
    field_path path = {parent, "kind", 0};
    if (value == NULL) {
        return refuse_missing(state, &path);
    }
    if (!check_string(state, value, &path)) {
        return 0;
    }
    if (kind_named(weivel_json_as_string(value)) == 0) {
        return refuse(state, WEIVEL_STANDARD_REFUSAL_INVALID_VALUE, &path, "is not \"bytes\" or \"definition\"",
                      "set \"kind\" to \"bytes\" or \"definition\"");
    }
    return 1;
}

static int is_definition(const weivel_json_value *function) {
    return kind_of(function) == WEIVEL_STANDARD_FUNCTION_DEFINITION;
}

static uint32_t context_fact_of(const char *name) {
    size_t at;
    for (at = 0; at < COUNT_OF(CONTEXT_NAMES); at++) {
        if (strcmp(name, CONTEXT_NAMES[at].name) == 0) {
            return CONTEXT_NAMES[at].fact;
        }
    }
    return 0;
}

static int check_context(checking *state, const weivel_json_value *function, const field_path *parent) {
    const weivel_json_value *value = weivel_json_object_get(function, "context");
    field_path path = {parent, "context", 0};
    uint32_t seen = 0;
    size_t at;
    if (value == NULL) {
        return 1;
    }
    if (weivel_json_kind_of(value) != WEIVEL_JSON_ARRAY) {
        return refuse_wrong_type(state, value, &path, "an array");
    }
    if (weivel_json_array_length(value) == 0) {
        return refuse(state, WEIVEL_STANDARD_REFUSAL_INVALID_VALUE, &path, "is empty",
                      "list the facts the function reads, or remove %s");
    }
    for (at = 0; at < weivel_json_array_length(value); at++) {
        field_path item = {&path, NULL, at};
        uint32_t fact;
        if (!check_string(state, weivel_json_array_at(value, at), &item)) {
            return 0;
        }
        fact = context_fact_of(weivel_json_as_string(weivel_json_array_at(value, at)));
        if (fact == 0) {
            return refuse(state, WEIVEL_STANDARD_REFUSAL_INVALID_VALUE, &item,
                          "is not \"environment\", \"home\" or \"arguments\"",
                          "list only \"environment\", \"home\" and \"arguments\" in \"context\"");
        }
        if ((seen & fact) != 0) {
            return refuse(state, WEIVEL_STANDARD_REFUSAL_DUPLICATE, &item, "repeats a fact listed before it",
                          "list each fact once in \"context\"");
        }
        seen |= fact;
    }
    return 1;
}

/** A definition carries its context inside its own struct, so it reads no facts of the calling process. */
static int check_definition_context(checking *state, const weivel_json_value *function, const field_path *parent) {
    field_path path = {parent, "context", 0};
    if (!is_definition(function) || weivel_json_object_get(function, "context") == NULL) {
        return 1;
    }
    return refuse(state, WEIVEL_STANDARD_REFUSAL_CONFLICTING_FIELD, &path,
                  "sits beside the kind \"definition\", whose context is inside its own struct",
                  "remove %s from the definition");
}

static int check_function(checking *state, const weivel_json_value *function, const field_path *path) {
    return check_object(state, function, path) &&
           check_text_field(state, function, path, &FUNCTION_NAME) &&
           check_text_field(state, function, path, &FUNCTION_SYMBOL) && check_kind(state, function, path) &&
           check_definition_context(state, function, path) && check_context(state, function, path);
}

/** Refuses, at the function that brings them together, a definition beside any other function of its service. */
static int check_definition_alone(checking *state, const weivel_json_value *service, const field_path *parent) {
    const weivel_json_value *functions = weivel_json_object_get(service, "functions");
    field_path path = {parent, "functions", 0};
    int definition_seen = is_definition(weivel_json_array_at(functions, 0));
    size_t at;
    for (at = 1; at < weivel_json_array_length(functions); at++) {
        field_path item = {&path, NULL, at};
        definition_seen = definition_seen || is_definition(weivel_json_array_at(functions, at));
        if (definition_seen) {
            return refuse(state, WEIVEL_STANDARD_REFUSAL_CONFLICTING_FIELD, &item,
                          "sits beside a definition, which must be its service's only function",
                          "declare a definition as the only function of its service, and move %s to another service");
        }
    }
    return 1;
}

/** What the text `describedBy` answers says stands in the declaration no second time. */
static int check_said_once(checking *state, const weivel_json_value *object, const char *key, const field_path *parent) {
    field_path path = {parent, key, 0};
    return !state->is_described || weivel_json_object_get(object, key) == NULL ||
           refuse(state, WEIVEL_STANDARD_REFUSAL_CONFLICTING_FIELD, &path,
                  "sits beside \"describedBy\", whose text says what it says", "remove %s");
}

/** A description describes a definition, so only a service whose one function is a definition declares one. */
static int check_description(checking *state, const weivel_json_value *service, const field_path *parent) {
    const weivel_json_value *functions = weivel_json_object_get(service, "functions");
    field_path path = {parent, DESCRIPTION.key, 0};
    if (weivel_json_object_get(service, DESCRIPTION.key) == NULL) {
        return 1;
    }
    if (!check_text_field(state, service, parent, &DESCRIPTION)) {
        return 0;
    }
    return is_definition(weivel_json_array_at(functions, 0)) ||
           refuse(state, WEIVEL_STANDARD_REFUSAL_CONFLICTING_FIELD, &path,
                  "sits beside functions that are not a definition, and only a definition is described",
                  "remove %s, or declare the service's definition as its only function");
}

/** The revision `object` states, 0 when it is no whole number from 1 to 4294967295. */
static uint32_t revision_of(const weivel_json_value *object) {
    int64_t revision = 0;
    const weivel_json_value *value = weivel_json_object_get(object, "revision");
    return weivel_json_as_int64(value, &revision) && revision >= 1 && revision <= UINT32_MAX ? (uint32_t)revision : 0;
}

static int check_revision(checking *state, const weivel_json_value *object, const field_path *parent) {
    const weivel_json_value *value = weivel_json_object_get(object, "revision");
    field_path path = {parent, "revision", 0};
    if (value == NULL) {
        return refuse_missing(state, &path);
    }
    if (weivel_json_kind_of(value) != WEIVEL_JSON_NUMBER) {
        return refuse_wrong_type(state, value, &path, "a whole number");
    }
    return revision_of(object) != 0 ||
           refuse(state, WEIVEL_STANDARD_REFUSAL_INVALID_VALUE, &path, "is no whole number from 1 to 4294967295",
                  "set %s to the revision the header's `@revision` states, for example 1");
}

static int is_host_only(const weivel_json_value *service) {
    int host_only = 0;
    return weivel_json_as_bool(weivel_json_object_get(service, "hostOnly"), &host_only) && host_only;
}

static int check_host_only(checking *state, const weivel_json_value *service, const field_path *parent) {
    const weivel_json_value *value = weivel_json_object_get(service, "hostOnly");
    field_path path = {parent, "hostOnly", 0};
    return value == NULL || weivel_json_kind_of(value) == WEIVEL_JSON_BOOL ||
           refuse_wrong_type(state, value, &path, "true or false");
}

static int check_table_kind(checking *state, const weivel_json_value *service, const field_path *parent) {
    const weivel_json_value *kind = weivel_json_object_get(service, "kind");
    field_path path = {parent, "kind", 0};
    if (!check_string(state, kind, &path)) {
        return 0;
    }
    return kind_of(service) == WEIVEL_STANDARD_FUNCTION_DEFINITION ||
           refuse(state, WEIVEL_STANDARD_REFUSAL_INVALID_VALUE, &path, "is not \"definition\"",
                  "set %s to \"definition\", or remove it from a service that lists its functions");
}

/** A service of one table names nothing more, since its function and its shape stand in the library's text. */
static int check_table_service(checking *state, const weivel_json_value *service, const field_path *parent) {
    field_path functions = {parent, "functions", 0};
    field_path described_by = {NULL, DESCRIBED_BY.key, 0};
    if (!check_table_kind(state, service, parent)) {
        return 0;
    }
    if (weivel_json_object_get(service, "functions") != NULL) {
        return refuse(state, WEIVEL_STANDARD_REFUSAL_CONFLICTING_FIELD, &functions,
                      "sits beside the kind \"definition\", whose one function the library's text names", "remove %s");
    }
    if (!state->is_described) {
        return refuse(state, WEIVEL_STANDARD_REFUSAL_MISSING_FIELD, &described_by,
                      "is missing, and a declaration of a service of the kind \"definition\" requires it",
                      "name in %s the exported function answering the text of the library's contracts");
    }
    return check_said_once(state, service, DESCRIPTION.key, parent);
}

/** Beside a text the declaration lists bytes functions alone, since a table's function stands in the text. */
static int check_lists_no_table(checking *state, const weivel_json_value *service, const field_path *parent) {
    field_path functions = {parent, "functions", 0};
    const weivel_json_value *listed = weivel_json_object_get(service, "functions");
    return !state->is_described || !is_definition(weivel_json_array_at(listed, 0)) ||
           refuse(state, WEIVEL_STANDARD_REFUSAL_CONFLICTING_FIELD, &functions,
                  "lists the function of a definition beside \"describedBy\", whose text names it",
                  "state \"kind\": \"definition\" in the service and remove %s");
}

static int check_listed_service(checking *state, const weivel_json_value *service, const field_path *path) {
    return check_list(state, service, path, "functions", check_function) &&
           check_definition_alone(state, service, path) && check_lists_no_table(state, service, path) &&
           check_said_once(state, service, DESCRIPTION.key, path) && check_description(state, service, path);
}

static int check_service(checking *state, const weivel_json_value *service, const field_path *path) {
    return check_object(state, service, path) && check_text_field(state, service, path, &SERVICE_ID) &&
           (serves_a_table(service) ? check_table_service(state, service, path)
                                    : check_listed_service(state, service, path)) &&
           check_revision(state, service, path) && check_host_only(state, service, path);
}

static int declares_only_definitions(const weivel_json_value *root) {
    const weivel_json_value *services = weivel_json_object_get(root, "services");
    size_t at;
    for (at = 0; at < weivel_json_array_length(services); at++) {
        const weivel_json_value *service = weivel_json_array_at(services, at);
        const weivel_json_value *functions = weivel_json_object_get(service, "functions");
        if (!serves_a_table(service) && !is_definition(weivel_json_array_at(functions, 0))) {
            return 0;
        }
    }
    return 1;
}

static int check_release_if_present(checking *state, const weivel_json_value *root) {
    return weivel_json_object_get(root, RELEASE.key) == NULL || check_text_field(state, root, NULL, &RELEASE);
}

/** A definition carries its own release, so only a library declaring a bytes function needs the symbol. */
static int check_release_needed(checking *state, const weivel_json_value *root) {
    field_path path = {NULL, "release", 0};
    return weivel_json_object_get(root, RELEASE.key) != NULL || declares_only_definitions(root) ||
           refuse_missing(state, &path);
}

static int check_contract(checking *state, const weivel_json_value *contract, const field_path *path) {
    return check_object(state, contract, path) && check_text_field(state, contract, path, &CAPABILITY) &&
           (state->is_described ? check_said_once(state, contract, DESCRIPTION.key, path)
                                : check_text_field(state, contract, path, &DESCRIPTION)) &&
           check_revision(state, contract, path);
}

static const char *capability_at(const weivel_json_value *contracts, size_t at) {
    return weivel_json_as_string(weivel_json_object_get(weivel_json_array_at(contracts, at), CAPABILITY.key));
}

static int is_published_before(const weivel_json_value *contracts, size_t at) {
    size_t before;
    for (before = 0; before < at; before++) {
        if (strcmp(capability_at(contracts, before), capability_at(contracts, at)) == 0) {
            return 1;
        }
    }
    return 0;
}

static int check_capabilities_unique(checking *state, const weivel_json_value *contracts) {
    field_path list = {NULL, "contracts", 0};
    size_t at;
    for (at = 1; at < weivel_json_array_length(contracts); at++) {
        field_path item = {&list, NULL, at};
        field_path path = {&item, CAPABILITY.key, 0};
        if (is_published_before(contracts, at)) {
            return refuse(state, WEIVEL_STANDARD_REFUSAL_DUPLICATE, &path, "repeats a capability published before it",
                          "publish each capability once in \"contracts\"");
        }
    }
    return 1;
}

static int check_contracts(checking *state, const weivel_json_value *root) {
    const weivel_json_value *contracts = weivel_json_object_get(root, "contracts");
    return contracts == NULL || (check_list(state, root, NULL, "contracts", check_contract) &&
                                 check_capabilities_unique(state, contracts));
}

/** Whether it lists a contract it serves no table of itself, published or made at run time. */
static int lists_a_contract(const weivel_json_value *root) {
    return weivel_json_array_length(weivel_json_object_get(root, "contracts")) > 0 ||
           weivel_json_array_length(weivel_json_object_get(root, MADE_AT_RUN_TIME)) > 0;
}

static int has_contracts_of_the_wrong_type(const weivel_json_value *root) {
    const weivel_json_value *contracts = weivel_json_object_get(root, "contracts");
    return contracts != NULL && weivel_json_kind_of(contracts) != WEIVEL_JSON_ARRAY;
}

static int is_absent_or_empty_list(const weivel_json_value *value) {
    return value == NULL || (weivel_json_kind_of(value) == WEIVEL_JSON_ARRAY && weivel_json_array_length(value) == 0);
}

/** A declaration must declare something: a service, or a contract it publishes, so either alone suffices. */
static int check_services(checking *state, const weivel_json_value *root) {
    const weivel_json_value *services = weivel_json_object_get(root, "services");
    field_path path = {NULL, "services", 0};
    if (!is_absent_or_empty_list(services)) {
        return check_list(state, root, NULL, "services", check_service);
    }
    if (lists_a_contract(root)) {
        return 1;
    }
    if (has_contracts_of_the_wrong_type(root)) {
        return check_contracts(state, root);
    }
    if (services == NULL) {
        return refuse(state, WEIVEL_STANDARD_REFUSAL_MISSING_FIELD, &path,
                      "is missing, and a declaration listing no contract requires it",
                      "add %s, or publish a capability in \"contracts\"");
    }
    return refuse(state, WEIVEL_STANDARD_REFUSAL_INVALID_VALUE, &path,
                  "is empty, and a declaration listing no contract needs at least one service",
                  "list at least one service in %s, or publish a capability in \"contracts\"");
}

static int check_made(checking *state, const weivel_json_value *made, const field_path *path) {
    return check_object(state, made, path) && check_text_field(state, made, path, &SERVICE_ID) &&
           check_said_once(state, made, DESCRIPTION.key, path) && check_revision(state, made, path);
}

static int check_made_at_run_time(checking *state, const weivel_json_value *root) {
    field_path described_by = {NULL, DESCRIBED_BY.key, 0};
    if (weivel_json_object_get(root, MADE_AT_RUN_TIME) == NULL) {
        return 1;
    }
    if (!state->is_described) {
        return refuse(state, WEIVEL_STANDARD_REFUSAL_MISSING_FIELD, &described_by,
                      "is missing, and a declaration of contracts made at run time requires it",
                      "name in %s the exported function answering the text of the library's contracts");
    }
    return check_list(state, root, NULL, MADE_AT_RUN_TIME, check_made);
}

/** A list of the declaration whose items each name a contract, by the member `id_key`. */
typedef struct contract_list {
    const char *key;
    const char *id_key;
} contract_list;

static const contract_list CONTRACT_LISTS[] = {
    {"services", "id"}, {"contracts", "capability"}, {MADE_AT_RUN_TIME, "id"}};

static const char *id_in(const weivel_json_value *root, const contract_list *list, size_t at) {
    const weivel_json_value *item = weivel_json_array_at(weivel_json_object_get(root, list->key), at);
    return weivel_json_as_string(weivel_json_object_get(item, list->id_key));
}

/** Whether an item before the one at `at` of the list numbered `list_at`, in its list or an earlier one, has its id. */
static int is_listed_before(const weivel_json_value *root, size_t list_at, size_t at) {
    const char *id = id_in(root, &CONTRACT_LISTS[list_at], at);
    size_t list;
    size_t before;
    for (list = 0; list <= list_at; list++) {
        size_t count = weivel_json_array_length(weivel_json_object_get(root, CONTRACT_LISTS[list].key));
        for (before = 0; before < (list == list_at ? at : count); before++) {
            if (strcmp(id_in(root, &CONTRACT_LISTS[list], before), id) == 0) {
                return 1;
            }
        }
    }
    return 0;
}

/** The text says once where a contract's table comes from, and each list is one answer, so an id stands in one. */
static int check_ids_listed_once(checking *state, const weivel_json_value *root) {
    size_t list;
    size_t at;
    for (list = 0; state->is_described && list < COUNT_OF(CONTRACT_LISTS); list++) {
        field_path path = {NULL, CONTRACT_LISTS[list].key, 0};
        for (at = 0; at < weivel_json_array_length(weivel_json_object_get(root, CONTRACT_LISTS[list].key)); at++) {
            field_path item = {&path, NULL, at};
            field_path id = {&item, CONTRACT_LISTS[list].id_key, 0};
            if (is_listed_before(root, list, at)) {
                return refuse(state, WEIVEL_STANDARD_REFUSAL_DUPLICATE, &id, "repeats an id listed before it",
                              "list each id once, among the services, the contracts or those made at run time");
            }
        }
    }
    return 1;
}

static int serves_any_table(const weivel_json_value *root) {
    const weivel_json_value *services = weivel_json_object_get(root, "services");
    size_t at;
    for (at = 0; at < weivel_json_array_length(services); at++) {
        if (serves_a_table(weivel_json_array_at(services, at))) {
            return 1;
        }
    }
    return 0;
}

static int check_described_by_if_present(checking *state, const weivel_json_value *root) {
    return !state->is_described || check_text_field(state, root, NULL, &DESCRIBED_BY);
}

/** A text describes tables and published contracts, so a library of bytes functions alone carries none. */
static int check_text_needed(checking *state, const weivel_json_value *root) {
    field_path path = {NULL, DESCRIBED_BY.key, 0};
    return !state->is_described || serves_any_table(root) || lists_a_contract(root) ||
           refuse(state, WEIVEL_STANDARD_REFUSAL_CONFLICTING_FIELD, &path,
                  "sits in a declaration with neither a service of the kind \"definition\" nor a contract to describe",
                  "remove %s");
}

static int check_library(checking *state, const weivel_json_value *root) {
    return check_object(state, root, NULL) &&
           check_text_field(state, root, NULL, &IMPORT_NAME) && check_text_field(state, root, NULL, &VERSION) &&
           check_release_if_present(state, root) && check_described_by_if_present(state, root) &&
           check_made_at_run_time(state, root) && check_services(state, root) && check_release_needed(state, root) &&
           check_contracts(state, root) && check_ids_listed_once(state, root) && check_text_needed(state, root);
}

static uint32_t context_of(const weivel_json_value *function) {
    const weivel_json_value *value = weivel_json_object_get(function, "context");
    uint32_t facts = 0;
    size_t at;
    for (at = 0; at < weivel_json_array_length(value); at++) {
        facts |= context_fact_of(weivel_json_as_string(weivel_json_array_at(value, at)));
    }
    return facts;
}

static const char *text_of(const weivel_json_value *object, const char *key) {
    return weivel_json_as_string(weivel_json_object_get(object, key));
}

static void fill_function(weivel_standard_library_function *function, const weivel_json_value *value) {
    function->name = text_of(value, "name");
    function->symbol = text_of(value, "symbol");
    function->kind = kind_of(value);
    function->context = context_of(value);
}

static size_t count_functions(const weivel_json_value *services) {
    size_t total = 0;
    size_t at;
    for (at = 0; at < weivel_json_array_length(services); at++) {
        total += weivel_json_array_length(weivel_json_object_get(weivel_json_array_at(services, at), "functions"));
    }
    return total;
}

static void fill_services(library_storage *storage, const weivel_json_value *services) {
    weivel_standard_library_function *next = storage->functions;
    size_t at;
    for (at = 0; at < weivel_json_array_length(services); at++) {
        const weivel_json_value *service = weivel_json_array_at(services, at);
        const weivel_json_value *functions = weivel_json_object_get(service, "functions");
        size_t index;
        storage->services[at].id = text_of(service, "id");
        storage->descriptions[at] = text_of(service, DESCRIPTION.key);
        storage->services[at].revision = revision_of(service);
        storage->services[at].host_only = (uint32_t)is_host_only(service);
        storage->services[at].function_count = weivel_json_array_length(functions);
        storage->services[at].functions = storage->services[at].function_count == 0 ? NULL : next;
        for (index = 0; index < weivel_json_array_length(functions); index++) {
            fill_function(next++, weivel_json_array_at(functions, index));
        }
    }
}

static void fill_contracts(library_storage *storage, const weivel_json_value *contracts) {
    size_t at;
    for (at = 0; at < weivel_json_array_length(contracts); at++) {
        const weivel_json_value *contract = weivel_json_array_at(contracts, at);
        storage->contracts[at].capability = text_of(contract, CAPABILITY.key);
        storage->contracts[at].description = text_of(contract, DESCRIPTION.key);
        storage->contracts[at].revision = revision_of(contract);
    }
}

static void fill_made(library_storage *storage, const weivel_json_value *made) {
    size_t at;
    for (at = 0; at < weivel_json_array_length(made); at++) {
        storage->made_at_run_time[at].id = text_of(weivel_json_array_at(made, at), "id");
        storage->made_at_run_time[at].revision = revision_of(weivel_json_array_at(made, at));
    }
}

static void release_storage(library_storage *storage) {
    if (storage == NULL) {
        return;
    }
    weivel_json_free(storage->document);
    weivel_standard_memory_release(storage->services);
    weivel_standard_memory_release(storage->functions);
    weivel_standard_memory_release(storage->descriptions);
    weivel_standard_memory_release(storage->contracts);
    weivel_standard_memory_release(storage->made_at_run_time);
    weivel_standard_memory_release(storage);
}

/** NULL for no items, since calloc may answer either NULL or a block for none. */
static void *allocate_items(size_t count, size_t item_size) {
    return count == 0 ? NULL : weivel_standard_memory_allocate_zeroed(count, item_size);
}

static int is_missing(const void *items, size_t count) {
    return count > 0 && items == NULL;
}

/** Takes `document`, which has passed check_library, whatever it answers. */
static weivel_status build_library(weivel_json_value *document, weivel_standard_library *library) {
    const weivel_json_value *services = weivel_json_object_get(document, "services");
    const weivel_json_value *contracts = weivel_json_object_get(document, "contracts");
    const weivel_json_value *made = weivel_json_object_get(document, MADE_AT_RUN_TIME);
    size_t made_count = weivel_json_array_length(made);
    size_t service_count = weivel_json_array_length(services);
    size_t contract_count = weivel_json_array_length(contracts);
    size_t function_count = count_functions(services);
    weivel_standard_library built = WEIVEL_INIT(weivel_standard_library);
    library_storage *storage = weivel_standard_memory_allocate_zeroed(1, sizeof *storage);
    if (storage == NULL) {
        weivel_json_free(document);
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    storage->document = document;
    storage->services = allocate_items(service_count, sizeof *storage->services);
    storage->functions = allocate_items(function_count, sizeof *storage->functions);
    storage->descriptions = allocate_items(service_count, sizeof *storage->descriptions);
    storage->contracts = allocate_items(contract_count, sizeof *storage->contracts);
    storage->made_at_run_time = allocate_items(made_count, sizeof *storage->made_at_run_time);
    if (is_missing(storage->services, service_count) || is_missing(storage->functions, function_count) ||
        is_missing(storage->descriptions, service_count) || is_missing(storage->contracts, contract_count) ||
        is_missing(storage->made_at_run_time, made_count)) {
        release_storage(storage);
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    fill_services(storage, services);
    fill_contracts(storage, contracts);
    fill_made(storage, made);
    built.import_name = text_of(document, "importName");
    built.version = text_of(document, "version");
    built.release = text_of(document, "release");
    built.services = storage->services;
    built.service_count = service_count;
    built.storage = storage;
    built.descriptions = storage->descriptions;
    built.contracts = storage->contracts;
    built.contract_count = contract_count;
    built.described_by = text_of(document, DESCRIBED_BY.key);
    built.made_at_run_time = storage->made_at_run_time;
    built.made_at_run_time_count = made_count;
    weivel_standard_sized_write(library, &built, sizeof built);
    return WEIVEL_STATUS_OK;
}

static weivel_status refuse_malformed_call(const char *json, const weivel_standard_library *library,
                                           weivel_standard_refusal *refusal) {
    if (library == NULL) {
        return weivel_standard_refuse_call(refusal, "weivel_standard_read_library was given no declaration to fill",
                                           "pass the address of an empty weivel_standard_library");
    }
    if (json == NULL) {
        return weivel_standard_refuse_call(refusal, "weivel_standard_read_library was given no JSON text",
                                           "pass the declaration's text");
    }
    if (library->size < LIBRARY_FIRST_SHAPE) {
        return weivel_standard_refuse_call(refusal,
                                           "weivel_standard_read_library was given a declaration smaller than its "
                                           "first shape",
                                           "set the declaration's size, as WEIVEL_INIT does");
    }
    return weivel_standard_refuse_call(refusal,
                                       "weivel_standard_read_library was given a declaration still holding one",
                                       "release the declaration first, or pass an empty one");
}

weivel_status weivel_standard_read_library(const char *json, size_t length, weivel_standard_library *library,
                                           weivel_standard_refusal *refusal) {
    weivel_json_error error = {.size = (uint32_t)sizeof(weivel_json_error)};
    weivel_json_value *document;
    checking state;
    if (weivel_standard_refusal_is_unusable(refusal)) {
        return WEIVEL_STATUS_MALFORMED;
    }
    if (json == NULL || library == NULL || library->size < LIBRARY_FIRST_SHAPE || library->storage != NULL) {
        return refuse_malformed_call(json, library, refusal);
    }
    weivel_standard_library_release(library);
    document = weivel_json_parse(json, length, &error);
    if (document == NULL) {
        return error.out_of_memory ? WEIVEL_STATUS_OUT_OF_MEMORY
                                   : weivel_standard_refuse_malformed_json(refusal, &error);
    }
    state.refusal = refusal;
    state.status = WEIVEL_STATUS_OK;
    state.is_described = weivel_json_object_get(document, DESCRIBED_BY.key) != NULL;
    if (!check_library(&state, document)) {
        weivel_json_free(document);
        return state.status;
    }
    return build_library(document, library);
}

void weivel_standard_library_release(weivel_standard_library *library) {
    weivel_standard_library empty = WEIVEL_INIT(weivel_standard_library);
    if (library == NULL || library->size < LIBRARY_FIRST_SHAPE) {
        return;
    }
    release_storage(library->storage);
    weivel_standard_sized_write(library, &empty, sizeof empty);
}
