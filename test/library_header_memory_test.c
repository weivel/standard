/**
 * Making a header, and laying a text out, with each allocation failing in turn: out of memory is said, nothing is kept.
 */
#include <stdlib.h>

#include "allocation.h"
#include "check.h"
#include "contracts_support.h"
#include "library.h"

typedef int (*maker)(const weivel_standard_contracts *contracts, written_text *text, written_text *why);

static int lay_out(const weivel_standard_contracts *contracts, written_text *text, written_text *why) {
    int is_made = library_layout(contracts, text);
    why->failed = !is_made;
    return is_made;
}

static void says_when_memory_runs_out(maker make, const weivel_standard_contracts *contracts) {
    int64_t before = weivel_standard_memory_live_blocks();
    uint64_t nth;
    int failed = 1;
    for (nth = 1; failed; nth++) {
        written_text text = {NULL, 0, 0, 0};
        written_text why = {NULL, 0, 0, 0};
        int is_made;
        weivel_standard_memory_fail_at(nth);
        is_made = make(contracts, &text, &why);
        failed = weivel_standard_memory_failed();
        weivel_standard_memory_fail_at(0);
        CHECK(is_made == !failed && why.failed == failed);
        written_release(&text);
        written_release(&why);
        if (weivel_standard_memory_live_blocks() != before) {
            fprintf(stderr, "failing allocation %u: %d blocks kept\n", (unsigned)nth,
                    (int)(weivel_standard_memory_live_blocks() - before));
            check_failures++;
            return;
        }
    }
    CHECK(nth > 2);
}

int main(void) {
    char *text = contracts_fixture("forms.txt");
    weivel_standard_contracts *contracts = NULL;
    CHECK(weivel_standard_read_contracts(text, strlen(text), &contracts, NULL) == WEIVEL_STATUS_OK);
    free(text);
    says_when_memory_runs_out(library_header, contracts);
    says_when_memory_runs_out(lay_out, contracts);
    weivel_standard_contracts_release(contracts);
    return check_summary("library_header_memory_test");
}
