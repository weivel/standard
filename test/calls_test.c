#include "check.h"
#include "weivel/calls.h"
#include "weivel/closures.h"
#include "wire/probe.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define CYCLE 10
#define MOST_INPUTS 68
#define MOST_PARAMETERS (MOST_INPUTS + 3)
#define SPREAD_OPERATIONS 5

static int context_marker;
static void *const CONTEXT = &context_marker;
static const char TEXT_SOURCE[] = "abcdefghijklmnopqrstuvwxyz";

/** The kind of each input by its position, cycling so every arity mixes doubles with integers and a text. */
static const uint32_t INPUT_KINDS[CYCLE] = {
    WEIVEL_STANDARD_DESCRIBED_F64, WEIVEL_STANDARD_DESCRIBED_U64,  WEIVEL_STANDARD_DESCRIBED_F64,
    WEIVEL_STANDARD_DESCRIBED_U32, WEIVEL_STANDARD_DESCRIBED_F64,  WEIVEL_STANDARD_DESCRIBED_I64,
    WEIVEL_STANDARD_DESCRIBED_F64, WEIVEL_STANDARD_DESCRIBED_SIZE, WEIVEL_STANDARD_DESCRIBED_F64,
    WEIVEL_STANDARD_DESCRIBED_TEXT};

/** The parameters after the context of each spread operation: its inputs, then a sum and a checksum answered. */
static const size_t SPREAD_PARAMETERS[SPREAD_OPERATIONS] = {0, 7, 12, 16, MOST_INPUTS + 2};
static const char *const SPREAD_NAMES[SPREAD_OPERATIONS] = {"alone", "seven", "twelve", "sixteen", "seventy"};

typedef weivel_status (*seven_call)(void *context, double i0, uint64_t i1, double i2, uint32_t i3, double i4,
                                    double *sum, uint64_t *checksum);
typedef weivel_status (*twelve_call)(void *context, double i0, uint64_t i1, double i2, uint32_t i3, double i4,
                                     int64_t i5, double i6, size_t i7, double i8, const char *i9, double *sum,
                                     uint64_t *checksum);
typedef weivel_status (*sixteen_call)(void *context, double i0, uint64_t i1, double i2, uint32_t i3, double i4,
                                      int64_t i5, double i6, size_t i7, double i8, const char *i9, double i10,
                                      uint64_t i11, double i12, uint32_t i13, double *sum, uint64_t *checksum);

/** A definition of every arity up to well past what a fixed set of typed calls reaches. */
typedef struct spread {
    uint32_t size;
    void *context;
    weivel_status (*alone)(void *context);
    seven_call seven;
    twelve_call twelve;
    sixteen_call sixteen;
    void (*seventy)(void);
} spread;

static const size_t SPREAD_OFFSETS[SPREAD_OPERATIONS] = {offsetof(spread, alone), offsetof(spread, seven),
                                                         offsetof(spread, twelve), offsetof(spread, sixteen),
                                                         offsetof(spread, seventy)};

typedef struct spread_description {
    weivel_standard_description description;
    weivel_standard_described_member members[2];
    weivel_standard_described_type type;
    weivel_standard_described_parameter parameters[SPREAD_OPERATIONS][MOST_PARAMETERS];
    weivel_standard_described_operation operations[SPREAD_OPERATIONS];
    char names[MOST_PARAMETERS][8];
} spread_description;

/** What an operation folds its inputs into, so a value passed in the wrong place or width changes the answer. */
typedef struct folded {
    double sum;
    uint64_t checksum;
} folded;

static void fold_double(folded *into, double value, size_t position) {
    into->sum = into->sum * 0.5 + value * (double)(position + 1);
}

static void fold_word(folded *into, uint64_t value, size_t position) {
    into->checksum = into->checksum * 31u + value + position;
}

static void fold_input(folded *into, uint32_t kind, const void *value, size_t position) {
    switch (kind) {
    case WEIVEL_STANDARD_DESCRIBED_F64:
        fold_double(into, *(const double *)value, position);
        break;
    case WEIVEL_STANDARD_DESCRIBED_U64:
        fold_word(into, *(const uint64_t *)value, position);
        break;
    case WEIVEL_STANDARD_DESCRIBED_U32:
        fold_word(into, *(const uint32_t *)value, position);
        break;
    case WEIVEL_STANDARD_DESCRIBED_I64:
        fold_word(into, (uint64_t) * (const int64_t *)value, position);
        break;
    case WEIVEL_STANDARD_DESCRIBED_SIZE:
        fold_word(into, *(const size_t *)value, position);
        break;
    default:
        fold_word(into, strlen(*(const char *const *)value), position);
        break;
    }
}

static folded fold_arguments(size_t parameter_count, void **arguments) {
    folded into = {0, 0};
    size_t at;
    for (at = 0; parameter_count >= 2 && at < parameter_count - 2; at++) {
        fold_input(&into, INPUT_KINDS[at % CYCLE], arguments[at], at);
    }
    return into;
}

static weivel_status answer_folded(void *context, const folded *into, double *sum, uint64_t *checksum,
                                   weivel_status status) {
    *sum = into->sum;
    *checksum = into->checksum;
    return context == CONTEXT ? status : WEIVEL_STATUS_MALFORMED;
}

static int native_calls;

static weivel_status native_alone(void *context) {
    native_calls++;
    return context == CONTEXT ? WEIVEL_STATUS_NONE : WEIVEL_STATUS_MALFORMED;
}

static weivel_status native_seven(void *context, double i0, uint64_t i1, double i2, uint32_t i3, double i4,
                                  double *sum, uint64_t *checksum) {
    folded into = {0, 0};
    native_calls++;
    fold_double(&into, i0, 0);
    fold_word(&into, i1, 1);
    fold_double(&into, i2, 2);
    fold_word(&into, i3, 3);
    fold_double(&into, i4, 4);
    return answer_folded(context, &into, sum, checksum, WEIVEL_STATUS_OK);
}

static void fold_first_ten(folded *into, double i0, uint64_t i1, double i2, uint32_t i3, double i4, int64_t i5,
                           double i6, size_t i7, double i8, const char *i9) {
    fold_double(into, i0, 0);
    fold_word(into, i1, 1);
    fold_double(into, i2, 2);
    fold_word(into, i3, 3);
    fold_double(into, i4, 4);
    fold_word(into, (uint64_t)i5, 5);
    fold_double(into, i6, 6);
    fold_word(into, i7, 7);
    fold_double(into, i8, 8);
    fold_word(into, strlen(i9), 9);
}

static weivel_status native_twelve(void *context, double i0, uint64_t i1, double i2, uint32_t i3, double i4,
                                   int64_t i5, double i6, size_t i7, double i8, const char *i9, double *sum,
                                   uint64_t *checksum) {
    folded into = {0, 0};
    native_calls++;
    fold_first_ten(&into, i0, i1, i2, i3, i4, i5, i6, i7, i8, i9);
    return answer_folded(context, &into, sum, checksum, WEIVEL_STATUS_REFUSED);
}

static weivel_status native_sixteen(void *context, double i0, uint64_t i1, double i2, uint32_t i3, double i4,
                                    int64_t i5, double i6, size_t i7, double i8, const char *i9, double i10,
                                    uint64_t i11, double i12, uint32_t i13, double *sum, uint64_t *checksum) {
    folded into = {0, 0};
    native_calls++;
    fold_first_ten(&into, i0, i1, i2, i3, i4, i5, i6, i7, i8, i9);
    fold_double(&into, i10, 10);
    fold_word(&into, i11, 11);
    fold_double(&into, i12, 12);
    fold_word(&into, i13, 13);
    return answer_folded(context, &into, sum, checksum, WEIVEL_STATUS_OK);
}

/** The status each spread operation answers, so a status passed through the wrong way is seen. */
static weivel_status spread_status(size_t operation) {
    static const weivel_status statuses[SPREAD_OPERATIONS] = {WEIVEL_STATUS_NONE, WEIVEL_STATUS_OK,
                                                              WEIVEL_STATUS_REFUSED, WEIVEL_STATUS_OK,
                                                              WEIVEL_STATUS_NONE};
    return statuses[operation];
}

static void describe_parameter(spread_description *described, size_t operation, size_t at, size_t count) {
    weivel_standard_described_parameter *parameter = &described->parameters[operation][at + 1];
    parameter->name = described->names[at];
    if (at + 2 < count) {
        parameter->kind = INPUT_KINDS[at % CYCLE];
        parameter->role = WEIVEL_STANDARD_DESCRIBED_INPUT;
        return;
    }
    parameter->kind = at + 2 == count ? WEIVEL_STANDARD_DESCRIBED_F64 : WEIVEL_STANDARD_DESCRIBED_U64;
    parameter->role = WEIVEL_STANDARD_DESCRIBED_ANSWER;
}

static void describe_operation(spread_description *described, size_t operation) {
    weivel_standard_described_operation *described_operation = &described->operations[operation];
    size_t count = SPREAD_PARAMETERS[operation];
    size_t at;
    described->parameters[operation][0].name = "context";
    described->parameters[operation][0].kind = WEIVEL_STANDARD_DESCRIBED_CONTEXT;
    described->parameters[operation][0].role = WEIVEL_STANDARD_DESCRIBED_INPUT;
    for (at = 0; at < count; at++) {
        describe_parameter(described, operation, at, count);
    }
    described_operation->name = SPREAD_NAMES[operation];
    described_operation->offset = SPREAD_OFFSETS[operation];
    described_operation->returns = WEIVEL_STANDARD_DESCRIBED_STATUS;
    described_operation->parameters = described->parameters[operation];
    described_operation->parameter_count = count + 1;
}

static void describe_spread(spread_description *described) {
    size_t at;
    memset(described, 0, sizeof *described);
    for (at = 0; at < MOST_PARAMETERS; at++) {
        snprintf(described->names[at], sizeof described->names[at], "p%u", (unsigned)at);
    }
    described->members[0].name = "size";
    described->members[0].offset = offsetof(spread, size);
    described->members[0].size = sizeof(uint32_t);
    described->members[0].kind = WEIVEL_STANDARD_DESCRIBED_U32;
    described->members[1].name = "context";
    described->members[1].offset = offsetof(spread, context);
    described->members[1].size = sizeof(void *);
    described->members[1].kind = WEIVEL_STANDARD_DESCRIBED_CONTEXT;
    described->type.name = "spread";
    described->type.size = sizeof(spread);
    described->type.first_shape = sizeof(spread);
    described->type.members = described->members;
    described->type.member_count = 2;
    for (at = 0; at < SPREAD_OPERATIONS; at++) {
        describe_operation(described, at);
    }
    described->description.size = (uint32_t)sizeof described->description;
    described->description.definition = "spread";
    described->description.types = &described->type;
    described->description.type_count = 1;
    described->description.operations = described->operations;
    described->description.operation_count = SPREAD_OPERATIONS;
}

/** The values one call hands in, each input stored by its kind at its position, and the places it answers into. */
typedef struct spread_arguments {
    double doubles[MOST_INPUTS];
    uint64_t words[MOST_INPUTS];
    uint32_t smalls[MOST_INPUTS];
    int64_t signeds[MOST_INPUTS];
    size_t amounts[MOST_INPUTS];
    const char *texts[MOST_INPUTS];
    double sum;
    uint64_t checksum;
    double *sum_place;
    uint64_t *checksum_place;
    void *pointers[MOST_PARAMETERS];
} spread_arguments;

static void *input_value(spread_arguments *arguments, size_t at, uint32_t seed) {
    switch (INPUT_KINDS[at % CYCLE]) {
    case WEIVEL_STANDARD_DESCRIBED_F64:
        arguments->doubles[at] = (double)seed * 0.125 + (double)at + 0.25;
        return &arguments->doubles[at];
    case WEIVEL_STANDARD_DESCRIBED_U64:
        arguments->words[at] = UINT64_C(0x100000000) * (at + 1) + seed;
        return &arguments->words[at];
    case WEIVEL_STANDARD_DESCRIBED_U32:
        arguments->smalls[at] = UINT32_C(0xF0000000) + (uint32_t)at + seed;
        return &arguments->smalls[at];
    case WEIVEL_STANDARD_DESCRIBED_I64:
        arguments->signeds[at] = -(int64_t)at * 1000 - 7 - (int64_t)seed;
        return &arguments->signeds[at];
    case WEIVEL_STANDARD_DESCRIBED_SIZE:
        arguments->amounts[at] = at * 3 + 1 + seed;
        return &arguments->amounts[at];
    default:
        arguments->texts[at] = TEXT_SOURCE + (at + seed) % (sizeof TEXT_SOURCE - 1);
        return &arguments->texts[at];
    }
}

static void lay_out_arguments(spread_arguments *arguments, size_t parameter_count, uint32_t seed) {
    size_t at;
    memset(arguments, 0, sizeof *arguments);
    arguments->sum = -1;
    arguments->sum_place = &arguments->sum;
    arguments->checksum_place = &arguments->checksum;
    for (at = 0; parameter_count >= 2 && at < parameter_count - 2; at++) {
        arguments->pointers[at] = input_value(arguments, at, seed);
    }
    if (parameter_count >= 2) {
        arguments->pointers[parameter_count - 2] = &arguments->sum_place;
        arguments->pointers[parameter_count - 1] = &arguments->checksum_place;
    }
}

/** Invokes one spread operation and answers whether it answered its status and folded every input it was handed. */
static int invokes_spread(const weivel_standard_calls *calls, const void *definition, size_t operation,
                          uint32_t seed) {
    static spread_arguments arguments;
    size_t count = SPREAD_PARAMETERS[operation];
    weivel_status answered = WEIVEL_STATUS_MALFORMED;
    folded expected;
    lay_out_arguments(&arguments, count, seed);
    expected = fold_arguments(count, arguments.pointers);
    if (weivel_standard_calls_invoke(calls, definition, operation, count == 0 ? NULL : arguments.pointers,
                                     &answered) != WEIVEL_STATUS_OK) {
        return 0;
    }
    return answered == spread_status(operation) &&
           (count == 0 || (arguments.sum == expected.sum && arguments.checksum == expected.checksum));
}

static spread natives(void) {
    spread made;
    memset(&made, 0, sizeof made);
    made.size = (uint32_t)sizeof made;
    made.context = CONTEXT;
    made.alone = native_alone;
    made.seven = native_seven;
    made.twelve = native_twelve;
    made.sixteen = native_sixteen;
    return made;
}

static void calls_every_native_arity(void) {
    static spread_description described;
    weivel_standard_calls *calls = NULL;
    spread made = natives();
    size_t operation;
    describe_spread(&described);
    CHECK(weivel_standard_calls_make(&described.description, NULL, &calls) == WEIVEL_STATUS_OK);
    if (calls == NULL) {
        return;
    }
    native_calls = 0;
    for (operation = 0; operation < 4; operation++) {
        CHECK(invokes_spread(calls, &made, operation, (uint32_t)operation + 3));
    }
    CHECK(native_calls == 4);
    weivel_standard_calls_release(calls);
}

static weivel_status spread_answer(void *context, size_t operation, void **arguments) {
    size_t count = SPREAD_PARAMETERS[operation];
    folded into;
    if (count == 0) {
        return context == CONTEXT ? spread_status(operation) : WEIVEL_STATUS_MALFORMED;
    }
    into = fold_arguments(count, arguments);
    return answer_folded(context, &into, *(double **)arguments[count - 2], *(uint64_t **)arguments[count - 1],
                         spread_status(operation));
}

/** Every arity, seventy parameters included, reaches a definition made by closures and answers through it. */
static void calls_every_closure_arity(void) {
    static spread_description described;
    weivel_standard_calls *calls = NULL;
    weivel_standard_closures *closures = NULL;
    const void *definition = NULL;
    size_t operation;
    describe_spread(&described);
    CHECK(weivel_standard_calls_make(&described.description, NULL, &calls) == WEIVEL_STATUS_OK);
    CHECK(weivel_standard_closures_make(&described.description, spread_answer, CONTEXT, NULL, &closures,
                                        &definition) == WEIVEL_STATUS_OK);
    for (operation = 0; calls != NULL && closures != NULL && operation < SPREAD_OPERATIONS; operation++) {
        CHECK(invokes_spread(calls, definition, operation, (uint32_t)operation * 11 + 1));
    }
    weivel_standard_closures_release(closures);
    weivel_standard_calls_release(calls);
}

static int refuses_spread(const weivel_standard_calls *calls, const void *definition, size_t operation,
                          void **arguments, weivel_status expected) {
    weivel_status answered = WEIVEL_STATUS_OK;
    int before = native_calls;
    return weivel_standard_calls_invoke(calls, definition, operation, arguments, &answered) == expected &&
           answered == expected && native_calls == before;
}

static void refuses_what_it_cannot_call(void) {
    static spread_description described;
    static spread_arguments arguments;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    weivel_standard_calls *calls = (weivel_standard_calls *)&described;
    weivel_status answered = WEIVEL_STATUS_OK;
    size_t nulled;
    spread made = natives();
    describe_spread(&described);
    CHECK(weivel_standard_calls_make(NULL, NULL, &calls) == WEIVEL_STATUS_MALFORMED && calls == NULL);
    CHECK(weivel_standard_calls_make(&described.description, NULL, NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(weivel_standard_calls_make(&described.description, NULL, &calls) == WEIVEL_STATUS_OK);
    if (calls == NULL) {
        return;
    }
    lay_out_arguments(&arguments, SPREAD_PARAMETERS[4], 1);
    CHECK(refuses_spread(calls, &made, SPREAD_OPERATIONS, arguments.pointers, WEIVEL_STATUS_MALFORMED));
    CHECK(refuses_spread(calls, &made, SIZE_MAX, arguments.pointers, WEIVEL_STATUS_MALFORMED));
    CHECK(refuses_spread(calls, &made, 4, arguments.pointers, WEIVEL_STATUS_REFUSED));
    lay_out_arguments(&arguments, SPREAD_PARAMETERS[3], 1);
    CHECK(refuses_spread(calls, &made, 3, NULL, WEIVEL_STATUS_MALFORMED));
    for (nulled = 0; nulled < SPREAD_PARAMETERS[3]; nulled++) {
        lay_out_arguments(&arguments, SPREAD_PARAMETERS[3], 1);
        arguments.pointers[nulled] = NULL;
        CHECK(refuses_spread(calls, &made, 3, arguments.pointers, WEIVEL_STATUS_MALFORMED));
    }
    lay_out_arguments(&arguments, SPREAD_PARAMETERS[3], 1);
    CHECK(refuses_spread(NULL, &made, 3, arguments.pointers, WEIVEL_STATUS_MALFORMED));
    CHECK(refuses_spread(calls, NULL, 3, arguments.pointers, WEIVEL_STATUS_MALFORMED));
    CHECK(weivel_standard_calls_invoke(calls, &made, 3, arguments.pointers, NULL) == WEIVEL_STATUS_MALFORMED);
    made.size = (uint32_t)offsetof(spread, sixteen);
    CHECK(refuses_spread(calls, &made, 3, arguments.pointers, WEIVEL_STATUS_REFUSED));
    CHECK(invokes_spread(calls, &made, 2, 5));
    CHECK(weivel_standard_calls_invoke(calls, &made, 0, NULL, &answered) == WEIVEL_STATUS_OK &&
          answered == WEIVEL_STATUS_NONE);
    weivel_standard_calls_release(calls);
    described.operations[2].offset = sizeof(spread);
    calls = (weivel_standard_calls *)&described;
    CHECK(weivel_standard_calls_make(&described.description, &refusal, &calls) == WEIVEL_STATUS_MALFORMED);
    CHECK(calls == NULL);
    check_text(refusal.path, "operations[2].offset", "the refused offset's path");
    weivel_standard_refusal_release(&refusal);
    weivel_standard_calls_release(NULL);
}

enum { PROBE_FIND, PROBE_SCALARS, PROBE_OPEN, PROBE_STEP, PROBE_RELEASE_CURSOR, PROBE_REFLECT, PROBE_NAMED };

static const char *const PROBE_NAMES[PROBE_NAMED] = {"find", "scalars", "open", "step", "release_cursor", "reflect"};
static size_t probe_index[PROBE_NAMED];
static probe_cursor *const CURSOR = (probe_cursor *)&probe_index[2];
static const char FOUND[] = "found it";
static probe_cursor *released_cursor;

static int index_probe(const weivel_standard_description *description) {
    size_t named;
    for (named = 0; named < PROBE_NAMED; named++) {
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

static weivel_status native_find(void *context, const char *key, const char *const *keys, size_t key_count,
                                 const uint8_t *bytes, size_t length, const char **found,
                                 weivel_standard_service_refusal *refusal) {
    int read = context == CONTEXT && strcmp(key, "key") == 0 && key_count == 2 && strcmp(keys[1], "beta") == 0 &&
               length == 3 && bytes[2] == 9 && refusal == NULL;
    native_calls++;
    *found = FOUND;
    return read ? WEIVEL_STATUS_OK : WEIVEL_STATUS_MALFORMED;
}

static weivel_status native_scalars(void *context, uint32_t flags, uint64_t big, int64_t delta, double ratio,
                                    size_t amount, uint32_t *inverted, uint64_t *doubled, int64_t *negated,
                                    double *half, size_t *grown) {
    native_calls++;
    *inverted = ~flags;
    *doubled = big * 2u;
    *negated = -delta;
    *half = ratio / 2.0;
    *grown = amount + 1u;
    return context == CONTEXT ? WEIVEL_STATUS_OK : WEIVEL_STATUS_MALFORMED;
}

static weivel_status native_open(void *context, const char *label, probe_cursor **cursor,
                                 weivel_standard_service_refusal *refusal) {
    native_calls++;
    *cursor = CURSOR;
    return context == CONTEXT && strcmp(label, "walk") == 0 && refusal == NULL ? WEIVEL_STATUS_OK
                                                                                 : WEIVEL_STATUS_MALFORMED;
}

static weivel_status native_step(void *context, probe_cursor *cursor, const probe_point *points, size_t point_count,
                                 double *position) {
    native_calls++;
    *position = points[point_count - 1].y;
    return context == CONTEXT && cursor == CURSOR ? WEIVEL_STATUS_OK : WEIVEL_STATUS_MALFORMED;
}

static void native_release_cursor(void *context, probe_cursor *cursor) {
    native_calls++;
    released_cursor = context == CONTEXT ? cursor : NULL;
}

/** The probe with only some operations offered: the rest stay NULL. */
static probe native_probe(void) {
    probe made;
    memset(&made, 0, sizeof made);
    made.size = (uint32_t)sizeof made;
    made.context = CONTEXT;
    made.find = native_find;
    made.scalars = native_scalars;
    made.open = native_open;
    made.step = native_step;
    made.release_cursor = native_release_cursor;
    return made;
}

static int invokes_scalars(const weivel_standard_calls *calls, const void *definition, uint32_t seed) {
    uint32_t inverted = 0;
    uint64_t doubled = 0;
    int64_t negated = 0;
    double half = 0;
    size_t grown = 0;
    uint32_t *inverted_place = &inverted;
    uint64_t *doubled_place = &doubled;
    int64_t *negated_place = &negated;
    double *half_place = &half;
    size_t *grown_place = &grown;
    uint64_t big = UINT64_C(0x123456789) + seed;
    int64_t delta = (int64_t)seed - 77;
    double ratio = (double)seed + 0.5;
    size_t amount = (size_t)seed * 3;
    void *arguments[10];
    weivel_status answered = WEIVEL_STATUS_MALFORMED;
    arguments[0] = &seed;
    arguments[1] = &big;
    arguments[2] = &delta;
    arguments[3] = &ratio;
    arguments[4] = &amount;
    arguments[5] = &inverted_place;
    arguments[6] = &doubled_place;
    arguments[7] = &negated_place;
    arguments[8] = &half_place;
    arguments[9] = &grown_place;
    return weivel_standard_calls_invoke(calls, definition, probe_index[PROBE_SCALARS], arguments, &answered) ==
               WEIVEL_STATUS_OK &&
           answered == WEIVEL_STATUS_OK && inverted == ~seed && doubled == big * 2u && negated == 77 - (int64_t)seed &&
           half == ratio / 2.0 && grown == (size_t)seed * 3 + 1;
}

static int invokes_find(const weivel_standard_calls *calls, const void *definition) {
    const char *key = "key";
    const char *const keys_held[2] = {"alpha", "beta"};
    const char *const *keys = keys_held;
    size_t key_count = 2;
    const uint8_t bytes_held[3] = {1, 5, 9};
    const uint8_t *bytes = bytes_held;
    size_t length = 3;
    const char *found = NULL;
    const char **found_place = &found;
    weivel_standard_service_refusal *refusal = NULL;
    void *arguments[7];
    weivel_status answered = WEIVEL_STATUS_MALFORMED;
    arguments[0] = (void *)&key;
    arguments[1] = (void *)&keys;
    arguments[2] = &key_count;
    arguments[3] = (void *)&bytes;
    arguments[4] = &length;
    arguments[5] = (void *)&found_place;
    arguments[6] = &refusal;
    return weivel_standard_calls_invoke(calls, definition, probe_index[PROBE_FIND], arguments, &answered) ==
               WEIVEL_STATUS_OK &&
           answered == WEIVEL_STATUS_OK && found == FOUND;
}

/** Opens a walk, steps it and releases its cursor, a release answering NOTHING among them. */
static int invokes_a_walk(const weivel_standard_calls *calls, const void *definition) {
    const char *label = "walk";
    probe_cursor *cursor = NULL;
    probe_cursor **cursor_place = &cursor;
    weivel_standard_service_refusal *refusal = NULL;
    probe_point points_held[2] = {{"first", 1, 1.5}, {"second", 2, -2.75}};
    const probe_point *points = points_held;
    size_t point_count = 2;
    double position = 0;
    double *position_place = &position;
    void *open_arguments[3];
    void *step_arguments[4];
    void *release_arguments[1];
    weivel_status opened = WEIVEL_STATUS_MALFORMED;
    weivel_status stepped = WEIVEL_STATUS_MALFORMED;
    weivel_status released = WEIVEL_STATUS_MALFORMED;
    open_arguments[0] = (void *)&label;
    open_arguments[1] = &cursor_place;
    open_arguments[2] = &refusal;
    CHECK(weivel_standard_calls_invoke(calls, definition, probe_index[PROBE_OPEN], open_arguments, &opened) ==
          WEIVEL_STATUS_OK);
    step_arguments[0] = &cursor;
    step_arguments[1] = (void *)&points;
    step_arguments[2] = &point_count;
    step_arguments[3] = &position_place;
    CHECK(weivel_standard_calls_invoke(calls, definition, probe_index[PROBE_STEP], step_arguments, &stepped) ==
          WEIVEL_STATUS_OK);
    released_cursor = NULL;
    release_arguments[0] = &cursor;
    CHECK(weivel_standard_calls_invoke(calls, definition, probe_index[PROBE_RELEASE_CURSOR], release_arguments,
                                       &released) == WEIVEL_STATUS_OK);
    return opened == WEIVEL_STATUS_OK && cursor == CURSOR && stepped == WEIVEL_STATUS_OK && position == -2.75 &&
           released == WEIVEL_STATUS_OK && released_cursor == CURSOR;
}

static void calls_the_probe(const weivel_standard_calls *calls, const void *definition, int expected_native_calls) {
    native_calls = 0;
    CHECK(invokes_scalars(calls, definition, 12345u));
    CHECK(invokes_find(calls, definition));
    CHECK(invokes_a_walk(calls, definition));
    CHECK(native_calls == expected_native_calls);
}

static void refuses_what_the_probe_does_not_offer(const weivel_standard_calls *calls, const probe *made) {
    probe shortened = *made;
    shortened.size = (uint32_t)offsetof(probe, scalars);
    native_calls = 0;
    CHECK(!invokes_scalars(calls, &shortened, 1));
    CHECK(invokes_find(calls, &shortened));
    CHECK(native_calls == 1);
}

/** The callback a closure-made probe forwards through, handing its own arguments on to the native probe unchanged. */
typedef struct forwarding {
    const weivel_standard_calls *calls;
    const void *target;
} forwarding;

static forwarding forward_to;

static weivel_status forward(void *context, size_t operation, void **arguments) {
    weivel_status answered = WEIVEL_STATUS_MALFORMED;
    weivel_status status = weivel_standard_calls_invoke(forward_to.calls, forward_to.target, operation, arguments,
                                                        &answered);
    return context == &forward_to && status == WEIVEL_STATUS_OK ? answered : WEIVEL_STATUS_MALFORMED;
}

static void forwards_the_probe_through_closures(const weivel_standard_calls *calls, const probe *native) {
    weivel_standard_closures *closures = NULL;
    const void *definition = NULL;
    const probe *forwarded;
    uint32_t inverted = 0;
    uint64_t doubled = 0;
    int64_t negated = 0;
    double half = 0;
    size_t grown = 0;
    forward_to.calls = calls;
    forward_to.target = native;
    CHECK(weivel_standard_closures_make(wire_probe_description(), forward, &forward_to, NULL, &closures,
                                        &definition) == WEIVEL_STATUS_OK);
    if (closures == NULL) {
        return;
    }
    forwarded = definition;
    native_calls = 0;
    CHECK(forwarded->scalars(forwarded->context, 7u, 40u, -5, 3.5, 9u, &inverted, &doubled, &negated, &half,
                             &grown) == WEIVEL_STATUS_OK);
    CHECK(inverted == ~7u && doubled == 80u && negated == 5 && half == 1.75 && grown == 10u && native_calls == 1);
    CHECK(forwarded->reflect(forwarded->context, NULL, NULL, NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(native_calls == 1);
    weivel_standard_closures_release(closures);
}

static void calls_the_probe_natively_and_through_closures(void) {
    const weivel_standard_description *description = wire_probe_description();
    weivel_standard_calls *calls = NULL;
    weivel_standard_closures *closures = NULL;
    const void *definition = NULL;
    probe native = native_probe();
    weivel_status answered = WEIVEL_STATUS_OK;
    void *unread[3] = {&answered, &answered, &answered};
    CHECK(index_probe(description));
    CHECK(weivel_standard_calls_make(description, NULL, &calls) == WEIVEL_STATUS_OK);
    if (calls == NULL) {
        return;
    }
    calls_the_probe(calls, &native, 5);
    CHECK(weivel_standard_calls_invoke(calls, &native, probe_index[PROBE_REFLECT], NULL, &answered) ==
              WEIVEL_STATUS_MALFORMED &&
          answered == WEIVEL_STATUS_MALFORMED);
    CHECK(weivel_standard_calls_invoke(calls, &native, probe_index[PROBE_REFLECT], unread, &answered) ==
              WEIVEL_STATUS_REFUSED &&
          answered == WEIVEL_STATUS_REFUSED);
    refuses_what_the_probe_does_not_offer(calls, &native);
    forwards_the_probe_through_closures(calls, &native);
    forward_to.calls = calls;
    forward_to.target = &native;
    CHECK(weivel_standard_closures_make(description, forward, &forward_to, NULL, &closures, &definition) ==
          WEIVEL_STATUS_OK);
    if (closures != NULL) {
        calls_the_probe(calls, definition, 5);
    }
    weivel_standard_closures_release(closures);
    weivel_standard_calls_release(calls);
}

int main(void) {
    calls_every_native_arity();
    calls_every_closure_arity();
    refuses_what_it_cannot_call();
    calls_the_probe_natively_and_through_closures();
    return check_summary("calls_test");
}
