#include "weivel/contracts.h"
#include "weivel/descriptions.h"

#include <string.h>

#include "lock.h"

/** The text of the standard's own contracts, written from its headers by the build (`contracts/library.json`). */
WEIVEL_STANDARD_API const char *weivel_standard_own_contracts(void);

/** Read on the first call and kept until the library is unloaded, since nobody hands a description back. */
static weivel_standard_contracts *kept;

static const weivel_standard_description *own_description(const char *id) {
    const weivel_standard_contract *contract;
    weivel_standard_once_acquire();
    if (kept == NULL) {
        const char *text = weivel_standard_own_contracts();
        weivel_standard_read_contracts(text, strlen(text), &kept, NULL);
    }
    contract = weivel_standard_contract_named(kept, id);
    weivel_standard_once_release();
    return contract == NULL ? NULL : contract->description;
}

const weivel_standard_description *weivel_standard_config_description(void) {
    return own_description("weivel.config");
}

const weivel_standard_description *weivel_standard_secrets_description(void) {
    return own_description("weivel.secrets");
}

const weivel_standard_description *weivel_standard_paths_description(void) {
    return own_description("weivel.paths");
}

const weivel_standard_description *weivel_standard_log_description(void) {
    return own_description("weivel.log");
}

const weivel_standard_description *weivel_standard_events_description(void) {
    return own_description("weivel.events");
}
