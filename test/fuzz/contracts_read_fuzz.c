#include "weivel/contracts.h"
#include "weivel/wire.h"

#include <stdlib.h>

/**
 * @file
 * libFuzzer harness for the reader of a library's contracts. What it accepts must hold together: each description
 * passes the check, has a fingerprint, and is found by its id. What it refuses must say why, and leave no set.
 */

static void hold_together(const weivel_standard_contracts *contracts) {
    uint8_t fingerprint[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES];
    size_t count = 0;
    const weivel_standard_contract *all = weivel_standard_contracts_all(contracts, &count);
    size_t at;
    if (count == 0) {
        abort();
    }
    for (at = 0; at < count; at++) {
        if (weivel_standard_contract_named(contracts, all[at].id) != &all[at] ||
            weivel_standard_wire_fingerprint(all[at].description, fingerprint, NULL) != WEIVEL_STATUS_OK) {
            abort();
        }
    }
}

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    weivel_standard_contracts *contracts = NULL;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    weivel_status status = weivel_standard_read_contracts((const char *)data, size, &contracts, &refusal);
    if (status == WEIVEL_STATUS_OK) {
        hold_together(contracts);
    } else if (status != WEIVEL_STATUS_REFUSED || contracts != NULL || refusal.detail == NULL || refusal.fix == NULL) {
        abort();
    }
    weivel_standard_contracts_release(contracts);
    weivel_standard_refusal_release(&refusal);
    return 0;
}
