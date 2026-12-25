#include <stdlib.h>

#include "allocation.h"
#include "check.h"
#include "contracts_support.h"

static const char *const TEXTS[] = {"form-1.contracts", "forms.contracts", "services.contracts"};

/** Each stops the reader at another place: in the lines, at a name, in the nesting, in the layout, in the check. */
static const char *const REFUSED[] = {
    "",
    "weivel-contracts 2\nend 1\n",
    "weivel-contracts 1\ncontract a.b 1\n  answered-by a-b\ndefinition a 0\nend 4\n",
    "weivel-contracts 1\ncontract a.b 1\n  answered-by a\ndefinition a 0\ndefinition b 0\nend 5\n",
    "weivel-contracts 1\ncontract a.b 1\n  answered-by a\ndefinition a 0\nstruct a a unsized 0\nend 5\n",
    ("weivel-contracts 1\ncontract a.b 1\n  answered-by a\ndefinition a 0\nstruct a a unsized 0\n"
    "  member a u32 none - - -\nend 6\n")};

/** Fails each allocation in turn until a read needs no more, and checks every failure leaves nothing behind. */
static void every_failed_allocation_leaves_nothing(const char *text, weivel_status expected) {
    uint64_t nth;
    for (nth = 1; nth < 100000; nth++) {
        weivel_standard_contracts *contracts = NULL;
        weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
        weivel_status status;
        int failed;
        weivel_standard_memory_fail_at(nth);
        status = weivel_standard_read_contracts(text, strlen(text), &contracts, &refusal);
        failed = weivel_standard_memory_failed();
        weivel_standard_memory_fail_at(0);
        CHECK(status == (failed ? WEIVEL_STATUS_OUT_OF_MEMORY : expected));
        CHECK((contracts != NULL) == (status == WEIVEL_STATUS_OK));
        CHECK((refusal.storage != NULL) == (status == WEIVEL_STATUS_REFUSED));
        weivel_standard_contracts_release(contracts);
        weivel_standard_refusal_release(&refusal);
        CHECK(weivel_standard_memory_live_blocks() == 0);
        if (!failed || check_failures > 0) {
            return;
        }
    }
    CHECK(0);
}

int main(void) {
    size_t at;
    for (at = 0; at < sizeof TEXTS / sizeof TEXTS[0]; at++) {
        char *text = contracts_fixture(TEXTS[at]);
        every_failed_allocation_leaves_nothing(text, WEIVEL_STATUS_OK);
        free(text);
    }
    for (at = 0; at < sizeof REFUSED / sizeof REFUSED[0]; at++) {
        every_failed_allocation_leaves_nothing(REFUSED[at], WEIVEL_STATUS_REFUSED);
    }
    return check_summary("contracts_memory_test");
}
