/**
 * Binds the described library's mirror through the description its text gives, lets go of the set as whoever read it
 * does, and calls the table afterwards: only the hold the binding took keeps the description it calls through.
 */
#include <stdlib.h>

#include "allocation.h"
#include "check.h"
#include "contracts_support.h"
#include "described/described.h"
#include "weivel/calls.h"

/** A table bound through one contract of a set it holds. */
typedef struct bound_table {
    weivel_standard_contracts *contracts;
    const weivel_standard_description *description;
    weivel_standard_calls *calls;
    const void *table;
} bound_table;

static weivel_standard_contracts *read_library_text(void) {
    char *text = contracts_fixture("described.contracts");
    weivel_standard_contracts *contracts = NULL;
    CHECK(weivel_standard_read_contracts(text, strlen(text), &contracts, NULL) == WEIVEL_STATUS_OK);
    free(text);
    return contracts;
}

static bound_table bind(weivel_standard_contracts *contracts, const char *id, const void *table) {
    bound_table bound = {contracts, weivel_standard_contract_named(contracts, id)->description, NULL, table};
    weivel_standard_contracts_keep(contracts);
    CHECK(weivel_standard_calls_make(bound.description, NULL, &bound.calls) == WEIVEL_STATUS_OK);
    return bound;
}

static void unbind(bound_table *bound) {
    weivel_standard_calls_release(bound->calls);
    weivel_standard_contracts_release(bound->contracts);
}

static size_t operation_named(const weivel_standard_description *description, const char *name) {
    size_t at = 0;
    while (at < description->operation_count && strcmp(description->operations[at].name, name) != 0) {
        at++;
    }
    return at;
}

static void halves_through(const bound_table *bound) {
    double number = 5;
    double half = 0;
    double *answer = &half;
    void *arguments[2];
    weivel_status answered = WEIVEL_STATUS_MALFORMED;
    arguments[0] = &number;
    arguments[1] = &answer;
    CHECK(weivel_standard_calls_invoke(bound->calls, bound->table, operation_named(bound->description, "halve"),
                                       arguments, &answered) == WEIVEL_STATUS_OK);
    CHECK(answered == WEIVEL_STATUS_OK && half == 2.5);
}

int main(void) {
    weivel_standard_contracts *contracts = read_library_text();
    int64_t held;
    bound_table bound = bind(contracts, "described-mirror", described_mirror_definition());
    held = weivel_standard_memory_live_blocks();
    weivel_standard_contracts_release(contracts);
    CHECK(weivel_standard_memory_live_blocks() == held);
    halves_through(&bound);
    unbind(&bound);
    CHECK(weivel_standard_memory_live_blocks() == 0);
    return check_summary("contracts_bound_test");
}
