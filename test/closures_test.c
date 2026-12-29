#include "test_threads.h"

#include "check.h"
#include "weivel/closures.h"
#include "wire/probe.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define WIDE_OPERATIONS 40
#define WIDE_DOUBLES 12
#define WIDE_PARAMETERS 20
#define CALLING_THREADS 8
#define CALLS_PER_THREAD 2000

typedef weivel_status (*wide_call)(void *context, double d0, double d1, double d2, double d3, double d4, double d5,
                                   double d6, double d7, double d8, double d9, uint32_t small, int64_t signed_value,
                                   uint64_t big, size_t amount, double d10, double d11, const char *text,
                                   double *sum, uint64_t *mixed);

/** A definition no fixed set of trampolines reaches: forty operations of nineteen parameters, twelve of them doubles. */
typedef struct wide {
    uint32_t size;
    void *context;
    wide_call operations[WIDE_OPERATIONS];
} wide;

typedef struct wide_description {
    weivel_standard_description description;
    weivel_standard_described_member members[2];
    weivel_standard_described_type type;
    weivel_standard_described_parameter parameters[WIDE_PARAMETERS];
    weivel_standard_described_operation operations[WIDE_OPERATIONS];
    char names[WIDE_OPERATIONS][16];
} wide_description;

static int context_marker;
static void *const MADE_CONTEXT = &context_marker;

static void describe_wide(wide_description *wide_made) {
    static const char *const double_names[WIDE_DOUBLES] = {"d0", "d1", "d2", "d3", "d4",  "d5",
                                                           "d6", "d7", "d8", "d9", "d10", "d11"};
    weivel_standard_described_parameter *parameters = wide_made->parameters;
    size_t at;
    size_t next = 1;
    memset(wide_made, 0, sizeof *wide_made);
    wide_made->members[0].name = "size";
    wide_made->members[0].offset = offsetof(wide, size);
    wide_made->members[0].size = sizeof(uint32_t);
    wide_made->members[0].kind = WEIVEL_STANDARD_DESCRIBED_U32;
    wide_made->members[1].name = "context";
    wide_made->members[1].offset = offsetof(wide, context);
    wide_made->members[1].size = sizeof(void *);
    wide_made->members[1].kind = WEIVEL_STANDARD_DESCRIBED_CONTEXT;
    wide_made->type.name = "wide";
    wide_made->type.size = sizeof(wide);
    wide_made->type.first_shape = sizeof(wide);
    wide_made->type.members = wide_made->members;
    wide_made->type.member_count = 2;
    parameters[0].name = "context";
    parameters[0].kind = WEIVEL_STANDARD_DESCRIBED_CONTEXT;
    parameters[0].role = WEIVEL_STANDARD_DESCRIBED_INPUT;
    for (at = 0; at < 10; at++, next++) {
        parameters[next].name = double_names[at];
        parameters[next].kind = WEIVEL_STANDARD_DESCRIBED_F64;
        parameters[next].role = WEIVEL_STANDARD_DESCRIBED_INPUT;
    }
    parameters[next].name = "small";
    parameters[next++].kind = WEIVEL_STANDARD_DESCRIBED_U32;
    parameters[next].name = "signed_value";
    parameters[next++].kind = WEIVEL_STANDARD_DESCRIBED_I64;
    parameters[next].name = "big";
    parameters[next++].kind = WEIVEL_STANDARD_DESCRIBED_U64;
    parameters[next].name = "amount";
    parameters[next++].kind = WEIVEL_STANDARD_DESCRIBED_SIZE;
    parameters[next].name = double_names[10];
    parameters[next++].kind = WEIVEL_STANDARD_DESCRIBED_F64;
    parameters[next].name = double_names[11];
    parameters[next++].kind = WEIVEL_STANDARD_DESCRIBED_F64;
    parameters[next].name = "text";
    parameters[next++].kind = WEIVEL_STANDARD_DESCRIBED_TEXT;
    for (at = 11; at < next; at++) {
        parameters[at].role = WEIVEL_STANDARD_DESCRIBED_INPUT;
    }
    parameters[next].name = "sum";
    parameters[next].kind = WEIVEL_STANDARD_DESCRIBED_F64;
    parameters[next++].role = WEIVEL_STANDARD_DESCRIBED_ANSWER;
    parameters[next].name = "mixed";
    parameters[next].kind = WEIVEL_STANDARD_DESCRIBED_U64;
    parameters[next++].role = WEIVEL_STANDARD_DESCRIBED_ANSWER;
    for (at = 0; at < WIDE_OPERATIONS; at++) {
        snprintf(wide_made->names[at], sizeof wide_made->names[at], "operation_%u", (unsigned)at);
        wide_made->operations[at].name = wide_made->names[at];
        wide_made->operations[at].offset = offsetof(wide, operations) + at * sizeof(wide_call);
        wide_made->operations[at].returns = WEIVEL_STANDARD_DESCRIBED_STATUS;
        wide_made->operations[at].parameters = parameters;
        wide_made->operations[at].parameter_count = WIDE_PARAMETERS;
    }
    wide_made->description.size = (uint32_t)sizeof wide_made->description;
    wide_made->description.definition = "wide";
    wide_made->description.types = &wide_made->type;
    wide_made->description.type_count = 1;
    wide_made->description.operations = wide_made->operations;
    wide_made->description.operation_count = WIDE_OPERATIONS;
}

static double wide_double(size_t operation, size_t at) {
    return (double)operation * 100.0 + (double)at + 0.25;
}

/** What operation `operation` answers as its sum: every input it was handed, folded in its order. */
static double wide_expected_sum(size_t operation, uint32_t small, int64_t signed_value, uint64_t big, size_t amount,
                                const char *text) {
    double sum = 0;
    size_t at;
    for (at = 0; at < WIDE_DOUBLES; at++) {
        sum = sum * 0.5 + wide_double(operation, at) * (double)(at + 1);
    }
    return sum + (double)small + (double)signed_value + (double)big + (double)amount + (double)strlen(text);
}

static weivel_status wide_answer(void *context, size_t operation, void **arguments) {
    double sum = 0;
    size_t at;
    for (at = 0; at < 10; at++) {
        sum = sum * 0.5 + *(const double *)arguments[at] * (double)(at + 1);
    }
    sum = sum * 0.5 + *(const double *)arguments[14] * 11.0;
    sum = sum * 0.5 + *(const double *)arguments[15] * 12.0;
    sum += (double)*(const uint32_t *)arguments[10] + (double)*(const int64_t *)arguments[11] +
           (double)*(const uint64_t *)arguments[12] + (double)*(const size_t *)arguments[13] +
           (double)strlen(*(const char *const *)arguments[16]);
    **(double **)arguments[17] = sum;
    **(uint64_t **)arguments[18] = (uint64_t)operation * 1000u + *(const uint32_t *)arguments[10];
    return context == MADE_CONTEXT ? (weivel_status)(operation % 3 == 0 ? WEIVEL_STATUS_OK : WEIVEL_STATUS_NONE)
                              : WEIVEL_STATUS_MALFORMED;
}

static int call_wide(const wide *made, size_t operation, uint32_t small) {
    const char *text = "seventeen chars!!";
    int64_t signed_value = -(int64_t)operation * 7 - 3;
    uint64_t big = UINT64_C(0x100000000) + operation;
    size_t amount = (size_t)operation + 5;
    double sum = -1;
    uint64_t mixed = 0;
    weivel_status expected = operation % 3 == 0 ? WEIVEL_STATUS_OK : WEIVEL_STATUS_NONE;
    weivel_status status = made->operations[operation](
        made->context, wide_double(operation, 0), wide_double(operation, 1), wide_double(operation, 2),
        wide_double(operation, 3), wide_double(operation, 4), wide_double(operation, 5), wide_double(operation, 6),
        wide_double(operation, 7), wide_double(operation, 8), wide_double(operation, 9), small, signed_value, big,
        amount, wide_double(operation, 10), wide_double(operation, 11), text, &sum, &mixed);
    return status == expected && sum == wide_expected_sum(operation, small, signed_value, big, amount, text) &&
           mixed == (uint64_t)operation * 1000u + small;
}

static void every_wide_operation_reaches_the_callback(void) {
    static wide_description described;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    weivel_standard_closures *made = NULL;
    const void *definition = NULL;
    const wide *laid_out;
    size_t operation;
    describe_wide(&described);
    CHECK(weivel_standard_description_check(&described.description, &refusal) == WEIVEL_STATUS_OK);
    weivel_standard_refusal_release(&refusal);
    CHECK(weivel_standard_closures_make(&described.description, wide_answer, MADE_CONTEXT, NULL, &made, &definition) ==
          WEIVEL_STATUS_OK);
    if (made == NULL) {
        return;
    }
    laid_out = definition;
    CHECK(laid_out->size == sizeof(wide));
    CHECK(laid_out->context == MADE_CONTEXT);
    for (operation = 0; operation < WIDE_OPERATIONS; operation++) {
        CHECK(laid_out->operations[operation] != NULL);
        CHECK(call_wide(laid_out, operation, (uint32_t)operation + 1));
    }
    weivel_standard_closures_release(made);
}

static void a_made_definition_reads_nothing_of_its_description(void) {
    wide_description *described = malloc(sizeof *described);
    weivel_standard_closures *made = NULL;
    const void *definition = NULL;
    size_t operation;
    CHECK(described != NULL);
    if (described == NULL) {
        return;
    }
    describe_wide(described);
    CHECK(weivel_standard_closures_make(&described->description, wide_answer, MADE_CONTEXT, NULL, &made, &definition) ==
          WEIVEL_STATUS_OK);
    memset(described, 0xA5, sizeof *described);
    free(described);
    if (made == NULL) {
        return;
    }
    for (operation = 0; operation < WIDE_OPERATIONS; operation++) {
        CHECK(call_wide(definition, operation, (uint32_t)operation + 1));
    }
    weivel_standard_closures_release(made);
}

/** What the probe's callback last saw, read once the call returned on the same thread. */
typedef struct probe_seen {
    size_t operation;
    void *first;
    size_t calls;
} probe_seen;

static probe_seen seen;
static size_t probe_index[16];

enum {
    PROBE_REFLECT,
    PROBE_TREE,
    PROBE_FIND,
    PROBE_SCALARS,
    PROBE_OPEN,
    PROBE_STEP,
    PROBE_OUTLINE,
    PROBE_RELEASE_REFLECTION,
    PROBE_RELEASE_TREE,
    PROBE_RELEASE_OUTLINE,
    PROBE_RELEASE_CURSOR,
    PROBE_RELEASE_REFUSAL,
    PROBE_OPERATIONS
};

static const char *const PROBE_NAMES[PROBE_OPERATIONS] = {
    "reflect", "tree", "find", "scalars", "open", "step", "outline", "release_reflection", "release_tree",
    "release_outline", "release_cursor", "release_refusal"};

static int index_probe(const weivel_standard_description *description) {
    size_t named;
    for (named = 0; named < PROBE_OPERATIONS; named++) {
        size_t at;
        probe_index[named] = SIZE_MAX;
        for (at = 0; at < description->operation_count; at++) {
            if (strcmp(description->operations[at].name, PROBE_NAMES[named]) == 0) {
                probe_index[named] = at;
            }
        }
        if (probe_index[named] == SIZE_MAX) {
            return 0;
        }
    }
    return 1;
}

static probe_cursor *const CURSOR = (probe_cursor *)&probe_index[3];
static const char FOUND[] = "found it";
static const char REFUSED_DETAIL[] = "refused by the callback";

static void answer_scalars(void **arguments) {
    **(uint32_t **)arguments[5] = ~*(const uint32_t *)arguments[0];
    **(uint64_t **)arguments[6] = *(const uint64_t *)arguments[1] * 2u;
    **(int64_t **)arguments[7] = -*(const int64_t *)arguments[2];
    **(double **)arguments[8] = *(const double *)arguments[3] / 2.0;
    **(size_t **)arguments[9] = *(const size_t *)arguments[4] + 1u;
}

static weivel_status probe_answer(void *context, size_t operation, void **arguments) {
    if (context != MADE_CONTEXT) {
        return WEIVEL_STATUS_MALFORMED;
    }
    if (operation == probe_index[PROBE_SCALARS]) {
        answer_scalars(arguments);
        return WEIVEL_STATUS_OK;
    }
    seen.operation = operation;
    seen.first = *(void **)arguments[0];
    seen.calls++;
    if (operation == probe_index[PROBE_REFLECT]) {
        (*(probe_reflection **)arguments[1])->storage = arguments;
        return WEIVEL_STATUS_OK;
    }
    if (operation == probe_index[PROBE_TREE]) {
        (*(weivel_standard_service_refusal **)arguments[2])->detail = REFUSED_DETAIL;
        return WEIVEL_STATUS_REFUSED;
    }
    if (operation == probe_index[PROBE_FIND]) {
        const char *const *keys = *(const char *const *const *)arguments[1];
        int read = *(const size_t *)arguments[2] == 2 && strcmp(keys[1], "beta") == 0 &&
                   *(const size_t *)arguments[4] == 3 && (*(const uint8_t *const *)arguments[3])[2] == 9;
        **(const char ***)arguments[5] = FOUND;
        return read ? WEIVEL_STATUS_OK : WEIVEL_STATUS_MALFORMED;
    }
    if (operation == probe_index[PROBE_OPEN]) {
        **(probe_cursor ***)arguments[1] = CURSOR;
        return WEIVEL_STATUS_OK;
    }
    if (operation == probe_index[PROBE_STEP]) {
        const probe_point *points = *(const probe_point *const *)arguments[1];
        **(double **)arguments[3] = points[*(const size_t *)arguments[2] - 1].y;
        return WEIVEL_STATUS_OK;
    }
    if (operation == probe_index[PROBE_OUTLINE]) {
        (*(probe_outline **)arguments[1])->root.depth = 41;
        return WEIVEL_STATUS_OK;
    }
    return WEIVEL_STATUS_OK;
}

static int was_called(size_t named, const void *first) {
    return seen.operation == probe_index[named] && seen.first == first;
}

static void calls_each_kind(const probe *made) {
    probe_sample sample = WEIVEL_INIT(probe_sample);
    probe_reflection reflection = WEIVEL_INIT(probe_reflection);
    weivel_standard_value value;
    weivel_standard_value_tree tree = WEIVEL_INIT(weivel_standard_value_tree);
    weivel_standard_service_refusal refusal = WEIVEL_INIT(weivel_standard_service_refusal);
    const char *const keys[2] = {"alpha", "beta"};
    const uint8_t bytes[3] = {1, 5, 9};
    const char *found = NULL;
    probe_cursor *cursor = NULL;
    probe_point points[2] = {{"first", 1, 1.5}, {"second", 2, -2.75}};
    double position = 0;
    probe_node node;
    probe_outline outline = WEIVEL_INIT(probe_outline);
    memset(&value, 0, sizeof value);
    memset(&node, 0, sizeof node);

    CHECK(made->reflect(made->context, &sample, &reflection, &refusal) == WEIVEL_STATUS_OK);
    CHECK(was_called(PROBE_REFLECT, &sample) && reflection.storage != NULL);
    CHECK(made->tree(made->context, &value, &tree, &refusal) == WEIVEL_STATUS_REFUSED);
    CHECK(was_called(PROBE_TREE, &value) && refusal.detail == REFUSED_DETAIL);
    CHECK(made->find(made->context, "key", keys, 2, bytes, 3, &found, NULL) == WEIVEL_STATUS_OK);
    CHECK(seen.operation == probe_index[PROBE_FIND] && found == FOUND);
    CHECK(made->open(made->context, "walk", &cursor, NULL) == WEIVEL_STATUS_OK);
    CHECK(seen.operation == probe_index[PROBE_OPEN] && cursor == CURSOR);
    CHECK(made->step(made->context, cursor, points, 2, &position) == WEIVEL_STATUS_OK);
    CHECK(was_called(PROBE_STEP, CURSOR) && position == -2.75);
    CHECK(made->outline(made->context, &node, &outline, NULL) == WEIVEL_STATUS_OK);
    CHECK(was_called(PROBE_OUTLINE, &node) && outline.root.depth == 41);

    made->release_reflection(made->context, &reflection);
    CHECK(was_called(PROBE_RELEASE_REFLECTION, &reflection));
    made->release_tree(made->context, &tree);
    CHECK(was_called(PROBE_RELEASE_TREE, &tree));
    made->release_outline(made->context, &outline);
    CHECK(was_called(PROBE_RELEASE_OUTLINE, &outline));
    made->release_cursor(made->context, cursor);
    CHECK(was_called(PROBE_RELEASE_CURSOR, CURSOR));
    made->release_refusal(made->context, &refusal);
    CHECK(was_called(PROBE_RELEASE_REFUSAL, &refusal));
    CHECK(seen.calls == 11);
}

static int call_scalars(const probe *made, uint32_t seed) {
    uint32_t inverted = 0;
    uint64_t doubled = 0;
    int64_t negated = 0;
    double half = 0;
    size_t grown = 0;
    uint64_t big = UINT64_C(0x123456789) + seed;
    double ratio = (double)seed + 0.5;
    weivel_status status = made->scalars(made->context, seed, big, (int64_t)seed - 77, ratio, (size_t)seed * 3,
                                         &inverted, &doubled, &negated, &half, &grown);
    return status == WEIVEL_STATUS_OK && inverted == ~seed && doubled == big * 2u && negated == 77 - (int64_t)seed &&
           half == ratio / 2.0 && grown == (size_t)seed * 3 + 1;
}

static void every_probe_operation_reaches_the_callback(const probe **kept, weivel_standard_closures **kept_made) {
    const weivel_standard_description *description = wire_probe_description();
    weivel_standard_closures *made = NULL;
    const void *definition = NULL;
    const probe *laid_out;
    CHECK(index_probe(description));
    CHECK(weivel_standard_closures_make(description, probe_answer, MADE_CONTEXT, NULL, &made, &definition) ==
          WEIVEL_STATUS_OK);
    if (made == NULL) {
        return;
    }
    laid_out = definition;
    CHECK(laid_out->size == sizeof(probe));
    CHECK(laid_out->context == MADE_CONTEXT);
    calls_each_kind(laid_out);
    CHECK(call_scalars(laid_out, 12345u));
    *kept = laid_out;
    *kept_made = made;
}

typedef struct calling_thread {
    started_thread thread;
    const probe *probe_made;
    const wide *wide_made;
    uint32_t seed;
    size_t failures;
} calling_thread;

static void call_many(void *argument) {
    calling_thread *calling = argument;
    size_t at;
    for (at = 0; at < CALLS_PER_THREAD; at++) {
        uint32_t seed = calling->seed * 100000u + (uint32_t)at;
        if (!call_scalars(calling->probe_made, seed) ||
            !call_wide(calling->wide_made, (at + calling->seed) % WIDE_OPERATIONS, seed)) {
            calling->failures++;
        }
    }
}

static void calls_from_many_threads_at_once(const probe *probe_made) {
    static wide_description described;
    weivel_standard_closures *made = NULL;
    const void *definition = NULL;
    calling_thread threads[CALLING_THREADS];
    size_t at;
    describe_wide(&described);
    CHECK(weivel_standard_closures_make(&described.description, wide_answer, MADE_CONTEXT, NULL, &made, &definition) ==
          WEIVEL_STATUS_OK);
    if (made == NULL) {
        return;
    }
    for (at = 0; at < CALLING_THREADS; at++) {
        threads[at].probe_made = probe_made;
        threads[at].wide_made = definition;
        threads[at].seed = (uint32_t)at + 1;
        threads[at].failures = 0;
        CHECK(thread_start(&threads[at].thread, call_many, &threads[at]));
    }
    for (at = 0; at < CALLING_THREADS; at++) {
        thread_join(&threads[at].thread);
        CHECK(threads[at].failures == 0);
    }
    weivel_standard_closures_release(made);
}

static void refuses_what_it_cannot_make(void) {
    static wide_description described;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    weivel_standard_closures *made = (weivel_standard_closures *)&described;
    const void *definition = &described;
    describe_wide(&described);
    CHECK(weivel_standard_closures_make(NULL, wide_answer, MADE_CONTEXT, NULL, &made, &definition) ==
          WEIVEL_STATUS_MALFORMED);
    CHECK(made == NULL && definition == NULL);
    CHECK(weivel_standard_closures_make(&described.description, NULL, MADE_CONTEXT, NULL, &made, &definition) ==
          WEIVEL_STATUS_MALFORMED);
    CHECK(weivel_standard_closures_make(&described.description, wide_answer, MADE_CONTEXT, NULL, NULL, &definition) ==
          WEIVEL_STATUS_MALFORMED);
    CHECK(weivel_standard_closures_make(&described.description, wide_answer, MADE_CONTEXT, NULL, &made, NULL) ==
          WEIVEL_STATUS_MALFORMED);
    described.operations[3].offset = sizeof(wide);
    CHECK(weivel_standard_closures_make(&described.description, wide_answer, MADE_CONTEXT, &refusal, &made,
                                        &definition) == WEIVEL_STATUS_MALFORMED);
    CHECK(made == NULL && definition == NULL);
    check_text(refusal.path, "operations[3].offset", "the refused offset's path");
    weivel_standard_refusal_release(&refusal);
    weivel_standard_closures_release(NULL);
}

int main(void) {
    const probe *probe_made = NULL;
    weivel_standard_closures *probe_closures = NULL;
    every_wide_operation_reaches_the_callback();
    a_made_definition_reads_nothing_of_its_description();
    every_probe_operation_reaches_the_callback(&probe_made, &probe_closures);
    if (probe_made != NULL) {
        calls_from_many_threads_at_once(probe_made);
    }
    weivel_standard_closures_release(probe_closures);
    refuses_what_it_cannot_make();
    return check_summary("closures_test");
}
