/**
 * Holds what the reader makes of a text against what the compiler laid out from the header of the same definition, for
 * every description this repository's build has: each field, and the fingerprint two programs agree on over the wire.
 */
#include <stdlib.h>

#include "check.h"
#include "contracts_support.h"
#include "cancels.h"
#include "described/described.h"
#include "weivel/descriptions.h"
#include "weivel/wire.h"
#include "wire/kinds.h"
#include "wire/probe.h"

/* What weivel_describe adds to this test, written from the headers of the standard and of the tests beside this one. */
const weivel_standard_description *contracts_scopes_description(void);
const weivel_standard_description *contracts_host_description(void);
const weivel_standard_description *contracts_lender_description(void);
const weivel_standard_description *contracts_waiter_description(void);
const weivel_standard_description *contracts_every_form_description(void);
const weivel_standard_description *contracts_releasing_description(void);

/** `file` names a text of `test/contracts` whose contract `id` says what the compiler laid out. */
typedef struct described_contract {
    const char *file;
    const char *id;
    const weivel_standard_description *(*compiled)(void);
} described_contract;

static weivel_standard_contracts *read_fixture(const char *file) {
    char *text = contracts_fixture(file);
    weivel_standard_contracts *contracts = NULL;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    weivel_status status = weivel_standard_read_contracts(text, strlen(text), &contracts, &refusal);
    if (status != WEIVEL_STATUS_OK) {
        fprintf(stderr, "%s: %s\n", file, refusal.detail == NULL ? "" : refusal.detail);
        check_failures++;
    }
    weivel_standard_refusal_release(&refusal);
    free(text);
    return contracts;
}

/** A header without `@revision` compiles to 0, and a contract's text cannot say 0, so the first revision stands in. */
static weivel_standard_description at_a_revision(const weivel_standard_description *compiled) {
    weivel_standard_description own = *compiled;
    own.revision = own.revision == 0 ? 1 : own.revision;
    return own;
}

static void has_the_same_fingerprint(const char *id, const weivel_standard_description *read,
                                     const weivel_standard_description *compiled) {
    uint8_t of_read[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES] = {0};
    uint8_t of_compiled[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES] = {1};
    CHECK(weivel_standard_wire_fingerprint(read, of_read, NULL) == WEIVEL_STATUS_OK);
    CHECK(weivel_standard_wire_fingerprint(compiled, of_compiled, NULL) == WEIVEL_STATUS_OK);
    if (memcmp(of_read, of_compiled, sizeof of_read) != 0) {
        fprintf(stderr, "%s: the fingerprint of the text is another than the compiled one's\n", id);
        check_failures++;
    }
}

static void says_what_the_compiler_laid_out(const described_contract *expected) {
    weivel_standard_contracts *contracts = read_fixture(expected->file);
    const weivel_standard_contract *contract = weivel_standard_contract_named(contracts, expected->id);
    weivel_standard_description compiled = at_a_revision(expected->compiled());
    CHECK(contract != NULL);
    if (contract != NULL) {
        CHECK(contracts_same_description(expected->id, contract->description, &compiled));
        CHECK(contract->revision == compiled.revision);
        has_the_same_fingerprint(expected->id, contract->description, &compiled);
    }
    weivel_standard_contracts_release(contracts);
}

/** Every contract of a text is held against a compiled description, so none is written there and never compared. */
static void compares_every_contract_of(const char *file, const described_contract *compared, size_t compared_count) {
    weivel_standard_contracts *contracts = read_fixture(file);
    size_t count = 0;
    const weivel_standard_contract *all = weivel_standard_contracts_all(contracts, &count);
    size_t at;
    size_t other;
    for (at = 0; at < count; at++) {
        int found = 0;
        for (other = 0; other < compared_count; other++) {
            found = found || strcmp(compared[other].id, all[at].id) == 0;
        }
        CHECK(found);
    }
    weivel_standard_contracts_release(contracts);
}

/** @implNote No static table, since the address of a function a DLL exports is no constant to MSVC. */
int main(void) {
    const described_contract compared[] = {
        {"standard.contracts", "weivel.config", weivel_standard_config_description},
        {"standard.contracts", "weivel.secrets", weivel_standard_secrets_description},
        {"standard.contracts", "weivel.paths", weivel_standard_paths_description},
        {"standard.contracts", "weivel.log", weivel_standard_log_description},
        {"standard.contracts", "weivel.events", weivel_standard_events_description},
        {"services.contracts", "weivel.scope", contracts_scopes_description},
        {"services.contracts", "weivel.host", contracts_host_description},
        {"forms.contracts", "probe.every-form", contracts_every_form_description},
        {"forms.contracts", "probe.lender", contracts_lender_description},
        {"forms.contracts", "probe.waiter", contracts_waiter_description},
        {"described.contracts", "described-mirror", described_mirror_description},
        {"described.contracts", "described-mirror", described_mirror_without_halve_description},
        {"described.contracts", "described-walker", described_walker_description},
        {"wire.contracts", "wire.probe", wire_probe_description},
        {"wire.contracts", "wire.takes-definition", wire_takes_definition_description},
        {"wire.contracts", "wire.answers-definition", wire_answers_definition_description},
        {"wire.contracts", "wire.carries-definition", wire_carries_definition_description},
        {"wire.contracts", "wire.carries-description", wire_carries_description_description},
        {"wire.contracts", "wire.ninefold", wire_ninefold_description},
        {"wire.contracts", "wire.subscriptions", wire_subscriptions_description},
        {"wire.contracts", "wire.takes-offer", wire_takes_offer_description},
        {"wire.contracts", "wire.cancellable", wire_cancellable_description},
        {"wire.contracts", "wire.receipt-cancellable", wire_receipt_cancellable_description},
        {"wire.contracts", "wire.stoppable-subscriptions", wire_stoppable_subscriptions_description},
        {"wire.contracts", "wire.releasing", contracts_releasing_description},
    };
    const size_t count = sizeof compared / sizeof compared[0];
    size_t at;
    for (at = 0; at < count; at++) {
        says_what_the_compiler_laid_out(&compared[at]);
        compares_every_contract_of(compared[at].file, compared, count);
    }
    return check_summary("contracts_described_test");
}
