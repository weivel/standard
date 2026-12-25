#include <stddef.h>

#include "check.h"
#include "weivel/description.h"
#include "weivel/services.h"

#define INVALID WEIVEL_STANDARD_REFUSAL_INVALID_VALUE
#define MISSING WEIVEL_STANDARD_REFUSAL_MISSING_FIELD
#define DUPLICATE WEIVEL_STANDARD_REFUSAL_DUPLICATE

#define KIND(name) WEIVEL_STANDARD_DESCRIBED_##name
#define NO_KIND WEIVEL_STANDARD_DESCRIBED_NONE
#define COUNT_OF(array) (sizeof(array) / sizeof((array)[0]))

#define MEMBER(type, field, kind, element, named) \
    {#field, offsetof(type, field), sizeof(((type *)0)->field), kind, element, named, NULL, NULL}

#define INPUT(name, kind, element, named) {name, kind, WEIVEL_STANDARD_DESCRIBED_INPUT, element, named, NULL, NULL}

#define CONTEXT_PARAMETER INPUT("context", KIND(CONTEXT), NO_KIND, NULL)

typedef enum waiter_mode { WAITER_QUIET = 1, WAITER_LOUD = 2 } waiter_mode;

typedef struct waiter_note {
    uint32_t size;
    uint64_t token;
    const char *label;
    uint32_t mode;
} waiter_note;

typedef struct waiter_request {
    uint32_t size;
    uint64_t token;
    uint32_t priority;
    const waiter_note *note;
} waiter_request;

typedef struct waiter {
    uint32_t size;
    void *context;
    weivel_status (*wait)(void *context, uint64_t ticket, uint32_t mode);
    weivel_status (*cancel)(void *context, uint64_t ticket);
    weivel_status (*handle)(void *context, const waiter_request *argument);
    weivel_status (*cancel_handling)(void *context, const waiter_request *argument);
    weivel_status (*notify)(void *context, const char *const *names, size_t name_count);
    weivel_status (*fetch)(void *context, uint64_t ticket, waiter_note *answer);
    void (*release_note)(void *context, waiter_note *answer);
} waiter;

enum { NOTE_TYPE, REQUEST_TYPE, WAITER_TYPE, TYPE_COUNT };
enum { WAIT, CANCEL, HANDLE, CANCEL_HANDLING, NOTIFY, FETCH, RELEASE_NOTE, OPERATION_COUNT };

/** A definition with both forms of cancel: `cancel` copying `wait`'s ticket, `cancel_handling` a request it points at. */
typedef struct waiter_description {
    weivel_standard_described_member note[4];
    weivel_standard_described_member request[4];
    weivel_standard_described_member definition[2];
    weivel_standard_described_type types[TYPE_COUNT];
    weivel_standard_described_enum_entry modes[2];
    weivel_standard_described_enum enums[1];
    weivel_standard_described_parameter wait[3];
    weivel_standard_described_parameter cancel[2];
    weivel_standard_described_parameter handle[2];
    weivel_standard_described_parameter cancel_handling[2];
    weivel_standard_described_parameter notify[3];
    weivel_standard_described_parameter fetch[3];
    weivel_standard_described_parameter release_note[2];
    weivel_standard_described_operation operations[OPERATION_COUNT];
    const char *blocking[1];
    weivel_standard_described_copy ticket[1];
    weivel_standard_described_copy argument[5];
    weivel_standard_described_cancel cancels[2];
    weivel_standard_description description;
} waiter_description;

static const weivel_standard_described_member NOTE[] = {
    MEMBER(waiter_note, size, KIND(U32), NO_KIND, NULL), MEMBER(waiter_note, token, KIND(U64), NO_KIND, NULL),
    MEMBER(waiter_note, label, KIND(TEXT), NO_KIND, NULL),
    MEMBER(waiter_note, mode, KIND(U32), NO_KIND, "waiter_mode")};

static const weivel_standard_described_member REQUEST[] = {
    MEMBER(waiter_request, size, KIND(U32), NO_KIND, NULL), MEMBER(waiter_request, token, KIND(U64), NO_KIND, NULL),
    MEMBER(waiter_request, priority, KIND(U32), NO_KIND, NULL),
    MEMBER(waiter_request, note, KIND(POINTER), KIND(STRUCT), "waiter_note")};

static const weivel_standard_described_member DEFINITION[] = {
    MEMBER(waiter, size, KIND(U32), NO_KIND, NULL), MEMBER(waiter, context, KIND(CONTEXT), NO_KIND, NULL)};

static const weivel_standard_described_parameter WAIT_PARAMETERS[] = {
    CONTEXT_PARAMETER, INPUT("ticket", KIND(U64), NO_KIND, NULL), INPUT("mode", KIND(U32), NO_KIND, "waiter_mode")};

static const weivel_standard_described_parameter CANCEL_PARAMETERS[] = {CONTEXT_PARAMETER,
                                                                       INPUT("ticket", KIND(U64), NO_KIND, NULL)};

static const weivel_standard_described_parameter HANDLE_PARAMETERS[] = {
    CONTEXT_PARAMETER, INPUT("argument", KIND(POINTER), KIND(STRUCT), "waiter_request")};

static const weivel_standard_described_parameter NOTIFY_PARAMETERS[] = {
    CONTEXT_PARAMETER, {"names", KIND(TEXTS), WEIVEL_STANDARD_DESCRIBED_INPUT, NO_KIND, NULL, "name_count", NULL},
    INPUT("name_count", KIND(SIZE), NO_KIND, NULL)};

static const weivel_standard_described_parameter FETCH_PARAMETERS[] = {
    CONTEXT_PARAMETER, INPUT("ticket", KIND(U64), NO_KIND, NULL),
    {"answer", KIND(POINTER), WEIVEL_STANDARD_DESCRIBED_ANSWER, KIND(STRUCT), "waiter_note", NULL, "release_note"}};

static const weivel_standard_described_parameter RELEASE_NOTE_PARAMETERS[] = {
    CONTEXT_PARAMETER,
    {"answer", KIND(POINTER), WEIVEL_STANDARD_DESCRIBED_ANSWER, KIND(STRUCT), "waiter_note", NULL, NULL}};

static const weivel_standard_described_copy ARGUMENT_COPIES[] = {
    {"argument.token", "argument.token"},
    {"argument.priority", "argument.priority"},
    {"argument.note.token", "argument.note.token"},
    {"argument.note.label", "argument.note.label"},
    {"argument.note.mode", "argument.note.mode"}};

#define COPY(field, source) memcpy(described->field, source, sizeof described->field)

static weivel_standard_described_type type_of(const char *name, size_t size,
                                              const weivel_standard_described_member *members, size_t count) {
    weivel_standard_described_type type;
    type.name = name;
    type.size = size;
    type.first_shape = size;
    type.members = members;
    type.member_count = count;
    return type;
}

static weivel_standard_described_operation operation_of(const char *name, size_t offset, uint32_t returns,
                                                        const weivel_standard_described_parameter *parameters,
                                                        size_t count) {
    weivel_standard_described_operation operation;
    operation.name = name;
    operation.offset = offset;
    operation.returns = returns;
    operation.parameters = parameters;
    operation.parameter_count = count;
    return operation;
}

#define OPERATION(index, field, returns)                                                                  \
    described->operations[index] = operation_of(#field, offsetof(waiter, field), KIND(returns), described->field, \
                                                COUNT_OF(described->field))

static void describe_operations(waiter_description *described) {
    COPY(wait, WAIT_PARAMETERS);
    COPY(cancel, CANCEL_PARAMETERS);
    COPY(handle, HANDLE_PARAMETERS);
    COPY(cancel_handling, HANDLE_PARAMETERS);
    COPY(notify, NOTIFY_PARAMETERS);
    COPY(fetch, FETCH_PARAMETERS);
    COPY(release_note, RELEASE_NOTE_PARAMETERS);
    OPERATION(WAIT, wait, STATUS);
    OPERATION(CANCEL, cancel, STATUS);
    OPERATION(HANDLE, handle, STATUS);
    OPERATION(CANCEL_HANDLING, cancel_handling, STATUS);
    OPERATION(NOTIFY, notify, STATUS);
    OPERATION(FETCH, fetch, STATUS);
    OPERATION(RELEASE_NOTE, release_note, NOTHING);
}

static void describe_cancels(waiter_description *described) {
    described->ticket[0].to = "ticket";
    described->ticket[0].from = "ticket";
    COPY(argument, ARGUMENT_COPIES);
    described->cancels[0].operation = "cancel";
    described->cancels[0].cancelled = "wait";
    described->cancels[0].copies = described->ticket;
    described->cancels[0].copy_count = COUNT_OF(described->ticket);
    described->cancels[1].operation = "cancel_handling";
    described->cancels[1].cancelled = "handle";
    described->cancels[1].copies = described->argument;
    described->cancels[1].copy_count = COUNT_OF(described->argument);
}

static void describe_waiter(waiter_description *described) {
    memset(described, 0, sizeof *described);
    COPY(note, NOTE);
    COPY(request, REQUEST);
    COPY(definition, DEFINITION);
    described->types[NOTE_TYPE] = type_of("waiter_note", sizeof(waiter_note), described->note, 4);
    described->types[REQUEST_TYPE] = type_of("waiter_request", sizeof(waiter_request), described->request, 4);
    described->types[WAITER_TYPE] = type_of("waiter", sizeof(waiter), described->definition, 2);
    described->modes[0].name = "WAITER_QUIET";
    described->modes[0].number = WAITER_QUIET;
    described->modes[1].name = "WAITER_LOUD";
    described->modes[1].number = WAITER_LOUD;
    described->enums[0].name = "waiter_mode";
    described->enums[0].entries = described->modes;
    described->enums[0].entry_count = 2;
    describe_operations(described);
    describe_cancels(described);
    described->blocking[0] = "wait";
    described->description.size = (uint32_t)sizeof described->description;
    described->description.definition = "waiter";
    described->description.types = described->types;
    described->description.type_count = TYPE_COUNT;
    described->description.enums = described->enums;
    described->description.enum_count = 1;
    described->description.operations = described->operations;
    described->description.operation_count = OPERATION_COUNT;
    described->description.blocking = described->blocking;
    described->description.blocking_count = 1;
    described->description.cancels = described->cancels;
    described->description.cancel_count = 2;
}

typedef struct refused_case {
    const char *name;
    void (*breaks)(waiter_description *described);
    uint32_t code;
    const char *path;
    const char *says;
} refused_case;

static void counts_cancels_it_does_not_hold(waiter_description *described) {
    described->description.cancels = NULL;
}

static void cancels_by_nothing_named(waiter_description *described) {
    described->cancels[0].operation = NULL;
}

static void cancels_nothing_named(waiter_description *described) {
    described->cancels[0].cancelled = NULL;
}

static void counts_copies_it_does_not_hold(waiter_description *described) {
    described->cancels[0].copies = NULL;
}

static void copies_to_nothing_named(waiter_description *described) {
    described->argument[1].to = NULL;
}

static void copies_from_nothing_named(waiter_description *described) {
    described->argument[1].from = NULL;
}

static void cancels_by_no_operation(waiter_description *described) {
    described->cancels[0].operation = "stop";
}

static void cancels_by_a_release(waiter_description *described) {
    described->cancels[0].operation = "release_note";
}

static void cancels_by_a_blocking_operation(waiter_description *described) {
    described->cancels[0].operation = "wait";
    described->cancels[0].cancelled = "fetch";
    described->ticket[0].from = "ticket";
    described->cancels[0].copy_count = 0;
}

static void cancels_by_an_operation_taking_texts(waiter_description *described) {
    described->cancels[0].operation = "notify";
    described->cancels[0].copy_count = 0;
}

static void cancels_by_an_operation_taking_an_answer_struct_reaching_itself(waiter_description *described) {
    described->note[2].kind = KIND(POINTER);
    described->note[2].element = KIND(STRUCT);
    described->note[2].type = "waiter_note";
}

static void cancels_no_operation(waiter_description *described) {
    described->cancels[0].cancelled = "linger";
}

static void cancels_a_release(waiter_description *described) {
    described->cancels[0].cancelled = "release_note";
}

static void cancels_itself(waiter_description *described) {
    described->cancels[0].cancelled = "cancel";
    described->ticket[0].from = "ticket";
}

static void cancels_by_one_operation_twice(waiter_description *described) {
    described->cancels[1].operation = "cancel";
    described->cancels[1].copies = described->ticket;
    described->cancels[1].copy_count = 1;
}

static void cancels_one_operation_twice(waiter_description *described) {
    described->cancels[1].cancelled = "wait";
}

static void copies_to_a_pointer(waiter_description *described) {
    described->argument[2].to = "argument.note";
}

static void copies_to_a_leading_size(waiter_description *described) {
    described->argument[2].to = "argument.note.size";
}

static void copies_to_nothing_the_operation_takes(waiter_description *described) {
    described->ticket[0].to = "receipt";
}

static void copies_to_one_input_twice(waiter_description *described) {
    described->argument[2].to = "argument.token";
}

static void copies_from_nothing_the_cancelled_takes(waiter_description *described) {
    described->argument[3].from = "argument.note.title";
}

static void copies_from_another_kind(waiter_description *described) {
    described->argument[0].from = "argument.priority";
}

static void copies_from_another_enum(waiter_description *described) {
    described->argument[4].from = "argument.priority";
}

static void copies_from_an_answer(waiter_description *described) {
    described->cancels[0].cancelled = "fetch";
    described->ticket[0].from = "answer.token";
}

static void leaves_an_input_uncopied(waiter_description *described) {
    described->cancels[1].copy_count = 4;
}

static const refused_case REFUSED[] = {
    {"cancels counted and not held", counts_cancels_it_does_not_hold, MISSING, "cancels", "is NULL"},
    {"a cancel naming no operation", cancels_by_nothing_named, MISSING, "cancels[0].operation", "is NULL"},
    {"a cancel naming nothing cancelled", cancels_nothing_named, MISSING, "cancels[0].cancelled", "is NULL"},
    {"copies counted and not held", counts_copies_it_does_not_hold, MISSING, "cancels[0].copies", "is NULL"},
    {"a copy to nothing named", copies_to_nothing_named, MISSING, "cancels[1].copies[1].to", "is NULL"},
    {"a copy from nothing named", copies_from_nothing_named, MISSING, "cancels[1].copies[1].from", "is NULL"},
    {"a cancel by an operation not held", cancels_by_no_operation, INVALID, "cancels[0].operation",
     "does not hold"},
    {"a cancel by a release", cancels_by_a_release, INVALID, "cancels[0].operation", "names a release"},
    {"a cancel by a blocking operation", cancels_by_a_blocking_operation, INVALID, "cancels[0].operation",
     "blocking operation"},
    {"a cancel by an operation taking texts", cancels_by_an_operation_taking_texts, INVALID, "cancels[0].operation",
     "no copy can fill"},
    {"a cancel by an operation reaching a struct holding itself",
     cancels_by_an_operation_taking_an_answer_struct_reaching_itself, INVALID, "cancels[1].operation",
     "no copy can fill"},
    {"a cancel of an operation not held", cancels_no_operation, INVALID, "cancels[0].cancelled", "does not hold"},
    {"a cancel of a release", cancels_a_release, INVALID, "cancels[0].cancelled", "names a release"},
    {"an operation cancelling itself", cancels_itself, INVALID, "cancels[0].cancelled", "never cancels itself"},
    {"one operation cancelling twice", cancels_by_one_operation_twice, DUPLICATE, "cancels[1].operation",
     "cancels at most one"},
    {"one operation cancelled twice", cancels_one_operation_twice, DUPLICATE, "cancels[1].cancelled",
     "cancelled by one operation at most"},
    {"a copy to a pointer", copies_to_a_pointer, INVALID, "cancels[1].copies[2].to", "names no scalar or TEXT"},
    {"a copy to a leading size", copies_to_a_leading_size, INVALID, "cancels[1].copies[2].to",
     "names no scalar or TEXT"},
    {"a copy to nothing the operation takes", copies_to_nothing_the_operation_takes, INVALID,
     "cancels[0].copies[0].to", "names no scalar or TEXT"},
    {"two copies to one input", copies_to_one_input_twice, DUPLICATE, "cancels[1].copies[2].to",
     "another copy fills"},
    {"a copy from nothing the cancelled operation takes", copies_from_nothing_the_cancelled_takes, INVALID,
     "cancels[1].copies[3].from", "names no scalar or TEXT"},
    {"a copy from another kind", copies_from_another_kind, INVALID, "cancels[1].copies[0].from",
     "another kind or type"},
    {"a copy from another enum", copies_from_another_enum, INVALID, "cancels[1].copies[4].from",
     "another kind or type"},
    {"a copy from an answer", copies_from_an_answer, INVALID, "cancels[0].copies[0].from",
     "names no scalar or TEXT"},
    {"an input left uncopied", leaves_an_input_uncopied, INVALID, "cancels[1].copies", "uncopied"},
};

static void refuses_by_path(const refused_case *item) {
    waiter_description described;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    weivel_status status;
    describe_waiter(&described);
    item->breaks(&described);
    status = weivel_standard_description_check(&described.description, &refusal);
    if (status != WEIVEL_STATUS_MALFORMED || refusal.code != item->code) {
        fprintf(stderr, "%s: status %d code %u, wanted malformed with %u\n", item->name, (int)status,
                (unsigned)refusal.code, (unsigned)item->code);
        check_failures++;
    }
    check_text(refusal.path, item->path, item->name);
    if (refusal.detail == NULL || strstr(refusal.detail, item->says) == NULL) {
        fprintf(stderr, "%s: detail \"%s\" does not say \"%s\"\n", item->name,
                refusal.detail == NULL ? "(null)" : refusal.detail, item->says);
        check_failures++;
    }
    weivel_standard_refusal_release(&refusal);
}

static void accepts_both_forms_of_cancel(void) {
    waiter_description described;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    describe_waiter(&described);
    CHECK(weivel_standard_description_check(&described.description, &refusal) == WEIVEL_STATUS_OK);
    weivel_standard_refusal_release(&refusal);
}

/** A copy may name its paths in any order, and a NULL list counted 0 is no cancel at all. */
static void accepts_copies_in_any_order_and_no_cancels(void) {
    waiter_description described;
    weivel_standard_described_copy swapped;
    describe_waiter(&described);
    swapped = described.argument[0];
    described.argument[0] = described.argument[4];
    described.argument[4] = swapped;
    CHECK(weivel_standard_description_check(&described.description, NULL) == WEIVEL_STATUS_OK);
    described.description.cancels = NULL;
    described.description.cancel_count = 0;
    CHECK(weivel_standard_description_check(&described.description, NULL) == WEIVEL_STATUS_OK);
}

/** A description whose size ends before `cancels` cancels nothing, whatever lies past it. */
static void reads_an_older_description_as_cancelling_nothing(void) {
    waiter_description described;
    describe_waiter(&described);
    described.cancels[0].operation = "stop";
    described.description.size = (uint32_t)offsetof(weivel_standard_description, cancels);
    CHECK(weivel_standard_description_check(&described.description, NULL) == WEIVEL_STATUS_OK);
}

#define CHAIN_LEVELS 48

typedef struct chain_link {
    uint32_t size;
    const struct chain_link *a;
    const struct chain_link *b;
} chain_link;

/** A chain of `CHAIN_LEVELS` structs, each pointing twice at the next, the last holding only its `size`. */
typedef struct doubling_chain {
    char names[CHAIN_LEVELS + 1][16];
    weivel_standard_described_member links[CHAIN_LEVELS][3];
    weivel_standard_described_member last[1];
    weivel_standard_described_member definition[2];
    weivel_standard_described_type types[CHAIN_LEVELS + 2];
    weivel_standard_described_parameter taken[2];
    weivel_standard_described_operation operations[2];
    weivel_standard_described_cancel cancel;
    weivel_standard_description description;
} doubling_chain;

static const weivel_standard_described_member CHAIN_SIZE = MEMBER(chain_link, size, KIND(U32), NO_KIND, NULL);

static void describe_links(doubling_chain *chain) {
    size_t at;
    for (at = 0; at <= CHAIN_LEVELS; at++) {
        snprintf(chain->names[at], sizeof chain->names[at], "link_%u", (unsigned)at);
    }
    for (at = 0; at < CHAIN_LEVELS; at++) {
        weivel_standard_described_member a = MEMBER(chain_link, a, KIND(POINTER), KIND(STRUCT), NULL);
        weivel_standard_described_member b = MEMBER(chain_link, b, KIND(POINTER), KIND(STRUCT), NULL);
        a.type = chain->names[at + 1];
        b.type = chain->names[at + 1];
        chain->links[at][0] = CHAIN_SIZE;
        chain->links[at][1] = a;
        chain->links[at][2] = b;
        chain->types[at] = type_of(chain->names[at], sizeof(chain_link), chain->links[at], 3);
    }
    chain->last[0] = CHAIN_SIZE;
    chain->types[CHAIN_LEVELS] = type_of(chain->names[CHAIN_LEVELS], sizeof(uint32_t), chain->last, 1);
}

static void describe_doubling_chain(doubling_chain *chain) {
    weivel_standard_described_parameter argument = INPUT("argument", KIND(POINTER), KIND(STRUCT), NULL);
    memset(chain, 0, sizeof *chain);
    describe_links(chain);
    memcpy(chain->definition, DEFINITION, sizeof chain->definition);
    chain->types[CHAIN_LEVELS + 1] = type_of("waiter", sizeof(waiter), chain->definition, 2);
    argument.type = chain->names[0];
    chain->taken[0] = (weivel_standard_described_parameter)CONTEXT_PARAMETER;
    chain->taken[1] = argument;
    chain->operations[0] = operation_of("handle", offsetof(waiter, handle), KIND(STATUS), chain->taken, 2);
    chain->operations[1] =
        operation_of("cancel_handling", offsetof(waiter, cancel_handling), KIND(STATUS), chain->taken, 2);
    chain->cancel.operation = "cancel_handling";
    chain->cancel.cancelled = "handle";
    chain->description.size = (uint32_t)sizeof chain->description;
    chain->description.definition = "waiter";
    chain->description.types = chain->types;
    chain->description.type_count = CHAIN_LEVELS + 2;
    chain->description.operations = chain->operations;
    chain->description.operation_count = 2;
    chain->description.cancels = &chain->cancel;
    chain->description.cancel_count = 1;
}

/**
 * A cancel's inputs reaching one struct twice are refused at the second reach. Walked path by path, this chain would
 * take 2^48 steps, and its leafless last link let it pass as copying nothing.
 */
static void refuses_inputs_reaching_one_struct_twice(void) {
    static doubling_chain chain;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    describe_doubling_chain(&chain);
    CHECK(weivel_standard_description_check(&chain.description, &refusal) == WEIVEL_STATUS_MALFORMED);
    check_text(refusal.path, "types[47].members[2].type", "inputs reaching one struct twice");
    CHECK(refusal.detail != NULL && strstr(refusal.detail, "reach each struct once") != NULL);
    weivel_standard_refusal_release(&refusal);
}

int main(void) {
    size_t at;
    accepts_both_forms_of_cancel();
    accepts_copies_in_any_order_and_no_cancels();
    reads_an_older_description_as_cancelling_nothing();
    refuses_inputs_reaching_one_struct_twice();
    for (at = 0; at < COUNT_OF(REFUSED); at++) {
        refuses_by_path(&REFUSED[at]);
    }
    return check_summary("description_cancels_test");
}
