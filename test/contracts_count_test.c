#include "test_threads.h"

#include <stdlib.h>

#include "allocation.h"
#include "check.h"
#include "contracts_support.h"

#define THREADS 8
#define TURNS 20000

/** Keeps, looks into and lets go of a set over and over, then lets go of the hold it was started with. */
static void hold_and_let_go(void *argument) {
    weivel_standard_contracts *contracts = argument;
    unsigned turn;
    for (turn = 0; turn < TURNS; turn++) {
        weivel_standard_contracts_keep(contracts);
        if (weivel_standard_contract_named(contracts, "example.words") == NULL) {
            abort();
        }
        weivel_standard_contracts_release(contracts);
    }
    weivel_standard_contracts_release(contracts);
}

/** Whichever thread lets go last frees the set, and none frees it before. */
static void is_counted_from_every_thread(void) {
    char *text = contracts_fixture("form-1.contracts");
    weivel_standard_contracts *contracts = NULL;
    started_thread threads[THREADS];
    size_t at;
    CHECK(weivel_standard_read_contracts(text, strlen(text), &contracts, NULL) == WEIVEL_STATUS_OK);
    free(text);
    for (at = 0; at < THREADS; at++) {
        weivel_standard_contracts_keep(contracts);
        CHECK(thread_start(&threads[at], hold_and_let_go, contracts));
    }
    CHECK(weivel_standard_memory_live_blocks() > 0);
    weivel_standard_contracts_release(contracts);
    for (at = 0; at < THREADS; at++) {
        thread_join(&threads[at]);
    }
    CHECK(weivel_standard_memory_live_blocks() == 0);
}

int main(void) {
    is_counted_from_every_thread();
    return check_summary("contracts_count_test");
}
