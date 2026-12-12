#include "allocation.h"
#include "check.h"
#include "closures_internal.h"
#include "weivel/closures.h"
#include "wire/probe.h"

static weivel_status answers_nothing(void *context, size_t operation, void **arguments) {
    (void)context;
    (void)operation;
    (void)arguments;
    return WEIVEL_STATUS_OK;
}

/**
 * Fails each allocation in turn until a make needs no more, and checks every failure leaves nothing behind, libffi's
 * closures included, and that a release frees every closure a make allocated.
 */
static void every_failed_allocation_leaves_nothing(void) {
    uint64_t nth;
    for (nth = 1; nth < 1000; nth++) {
        weivel_standard_closures *made = NULL;
        const void *definition = NULL;
        weivel_status status;
        weivel_standard_memory_fail_at(nth);
        status = weivel_standard_closures_make(wire_probe_description(), answers_nothing, NULL, NULL, &made,
                                               &definition);
        if (!weivel_standard_memory_failed()) {
            weivel_standard_memory_fail_at(0);
            CHECK(status == WEIVEL_STATUS_OK && made != NULL && definition != NULL);
            CHECK(weivel_standard_closures_live() == (int64_t)wire_probe_description()->operation_count);
            weivel_standard_closures_release(made);
            CHECK(weivel_standard_memory_live_blocks() == 0);
            CHECK(weivel_standard_closures_live() == 0);
            return;
        }
        weivel_standard_memory_fail_at(0);
        CHECK(status == WEIVEL_STATUS_OUT_OF_MEMORY && made == NULL && definition == NULL);
        CHECK(weivel_standard_memory_live_blocks() == 0);
        CHECK(weivel_standard_closures_live() == 0);
    }
    CHECK(0);
}

int main(void) {
    every_failed_allocation_leaves_nothing();
    return check_summary("closures_memory_test");
}
