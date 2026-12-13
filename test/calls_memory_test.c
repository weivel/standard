#include "allocation.h"
#include "check.h"
#include "weivel/calls.h"
#include "weivel/closures.h"
#include "wire/probe.h"

#include <stdint.h>
#include <stdio.h>
#include <string.h>

#define WIDE_INPUTS 70

/** A definition of one operation taking more parameters than an invoke gathers on its stack. */
typedef struct wide {
    uint32_t size;
    void (*take)(void);
} wide;

typedef struct wide_description {
    weivel_standard_description description;
    weivel_standard_described_member member;
    weivel_standard_described_type type;
    weivel_standard_described_parameter parameters[WIDE_INPUTS + 1];
    weivel_standard_described_operation operation;
    char names[WIDE_INPUTS][8];
} wide_description;

static int wide_calls;

static weivel_status count_wide_call(void *context, size_t operation, void **arguments) {
    (void)context;
    (void)operation;
    (void)arguments;
    wide_calls++;
    return WEIVEL_STATUS_OK;
}

static void describe_wide(wide_description *described) {
    size_t at;
    memset(described, 0, sizeof *described);
    described->parameters[0].name = "context";
    described->parameters[0].kind = WEIVEL_STANDARD_DESCRIBED_CONTEXT;
    described->parameters[0].role = WEIVEL_STANDARD_DESCRIBED_INPUT;
    for (at = 0; at < WIDE_INPUTS; at++) {
        snprintf(described->names[at], sizeof described->names[at], "p%u", (unsigned)at);
        described->parameters[at + 1].name = described->names[at];
        described->parameters[at + 1].kind = WEIVEL_STANDARD_DESCRIBED_U64;
        described->parameters[at + 1].role = WEIVEL_STANDARD_DESCRIBED_INPUT;
    }
    described->member.name = "size";
    described->member.size = sizeof(uint32_t);
    described->member.kind = WEIVEL_STANDARD_DESCRIBED_U32;
    described->type.name = "wide";
    described->type.size = sizeof(wide);
    described->type.first_shape = sizeof(wide);
    described->type.members = &described->member;
    described->type.member_count = 1;
    described->operation.name = "take";
    described->operation.offset = offsetof(wide, take);
    described->operation.returns = WEIVEL_STANDARD_DESCRIBED_STATUS;
    described->operation.parameters = described->parameters;
    described->operation.parameter_count = WIDE_INPUTS + 1;
    described->description.size = (uint32_t)sizeof described->description;
    described->description.definition = "wide";
    described->description.types = &described->type;
    described->description.type_count = 1;
    described->description.operations = &described->operation;
    described->description.operation_count = 1;
}

/** Fails each allocation of a make in turn until it needs no more, and checks every failure leaves nothing behind. */
static void every_failed_allocation_leaves_nothing(void) {
    uint64_t nth;
    for (nth = 1; nth < 1000; nth++) {
        weivel_standard_calls *made = NULL;
        weivel_status status;
        weivel_standard_memory_fail_at(nth);
        status = weivel_standard_calls_make(wire_probe_description(), NULL, &made);
        if (!weivel_standard_memory_failed()) {
            weivel_standard_memory_fail_at(0);
            CHECK(status == WEIVEL_STATUS_OK && made != NULL);
            weivel_standard_calls_release(made);
            CHECK(weivel_standard_memory_live_blocks() == 0);
            return;
        }
        weivel_standard_memory_fail_at(0);
        CHECK(status == WEIVEL_STATUS_OUT_OF_MEMORY && made == NULL);
        CHECK(weivel_standard_memory_live_blocks() == 0);
    }
    CHECK(0);
}

/** An invoke of more parameters than its stack holds answers OUT_OF_MEMORY, without a call, when it cannot gather. */
static void a_wide_invoke_that_cannot_gather_calls_nothing(void) {
    static wide_description described;
    uint64_t values[WIDE_INPUTS];
    void *arguments[WIDE_INPUTS];
    weivel_standard_calls *calls = NULL;
    weivel_standard_closures *closures = NULL;
    const void *definition = NULL;
    weivel_status answered = WEIVEL_STATUS_OK;
    size_t at;
    describe_wide(&described);
    for (at = 0; at < WIDE_INPUTS; at++) {
        values[at] = at;
        arguments[at] = &values[at];
    }
    CHECK(weivel_standard_calls_make(&described.description, NULL, &calls) == WEIVEL_STATUS_OK);
    CHECK(weivel_standard_closures_make(&described.description, count_wide_call, NULL, NULL, &closures,
                                        &definition) == WEIVEL_STATUS_OK);
    if (calls != NULL && closures != NULL) {
        weivel_standard_memory_fail_at(1);
        CHECK(weivel_standard_calls_invoke(calls, definition, 0, arguments, &answered) ==
              WEIVEL_STATUS_OUT_OF_MEMORY);
        weivel_standard_memory_fail_at(0);
        CHECK(answered == WEIVEL_STATUS_OUT_OF_MEMORY && wide_calls == 0);
        CHECK(weivel_standard_calls_invoke(calls, definition, 0, arguments, &answered) == WEIVEL_STATUS_OK);
        CHECK(answered == WEIVEL_STATUS_OK && wide_calls == 1);
    }
    weivel_standard_closures_release(closures);
    weivel_standard_calls_release(calls);
    CHECK(weivel_standard_memory_live_blocks() == 0);
}

int main(void) {
    every_failed_allocation_leaves_nothing();
    a_wide_invoke_that_cannot_gather_calls_nothing();
    return check_summary("calls_memory_test");
}
