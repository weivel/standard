/**
 * Making a header, and laying a text out, with each allocation failing in turn: out of memory is said, nothing is kept.
 */
#include <stdlib.h>

#include "allocation.h"
#include "check.h"
#include "contracts_support.h"
#include "library.h"
#include "weivel/descriptions.h"

typedef int (*maker)(const weivel_standard_contracts *contracts, written_text *text, written_text *why);

static int lay_out(const weivel_standard_contracts *contracts, written_text *text, written_text *why) {
    int is_made = library_layout(contracts, text);
    why->failed = !is_made;
    return is_made;
}

static int make_header(const weivel_standard_contracts *contracts, written_text *text, written_text *why) {
    static const header_request NOTHING_ELSEWHERE = {NULL, 0, {NULL, NULL}};
    return library_header(contracts, &NOTHING_ELSEWHERE, text, why);
}

/** One struct that stands in the text left to another header, and the status with it. */
static int make_header_beside_another(const weivel_standard_contracts *contracts, written_text *text,
                                      written_text *why) {
    size_t count = 0;
    const weivel_standard_contract *all = weivel_standard_contracts_all(contracts, &count);
    const declared_elsewhere left = {"other.h", all[0].description->definition};
    const header_request request = {&left, 1, {"other.h", "other_status"}};
    return library_header(contracts, &request, text, why);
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

/** The standard keeps its own contracts once they are read, so this is seen only before anything read them. */
static void says_when_the_standards_text_cannot_be_read(const weivel_standard_contracts *contracts) {
    written_text text = {NULL, 0, 0, 0};
    written_text why = {NULL, 0, 0, 0};
    weivel_standard_memory_fail_at(1);
    CHECK(weivel_standard_config_description() == NULL);
    weivel_standard_memory_fail_at(1);
    CHECK(!make_header(contracts, &text, &why) && why.failed);
    weivel_standard_memory_fail_at(0);
    CHECK(weivel_standard_config_description() != NULL && weivel_standard_events_description() != NULL);
    written_release(&text);
    written_release(&why);
}

int main(void) {
    char *text = contracts_fixture("forms.contracts");
    weivel_standard_contracts *contracts = NULL;
    CHECK(weivel_standard_read_contracts(text, strlen(text), &contracts, NULL) == WEIVEL_STATUS_OK);
    free(text);
    says_when_the_standards_text_cannot_be_read(contracts);
    says_when_memory_runs_out(make_header, contracts);
    says_when_memory_runs_out(make_header_beside_another, contracts);
    says_when_memory_runs_out(lay_out, contracts);
    weivel_standard_contracts_release(contracts);
    return check_summary("library_header_memory_test");
}
