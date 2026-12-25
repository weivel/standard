/**
 * Holds the fingerprint of every contract of `test/contracts` to the one recorded, since two programs built at different
 * times agree over the wire only while the same text gives the same fingerprint.
 */
#if defined(_MSC_VER)
#define _CRT_SECURE_NO_WARNINGS
#endif

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "check.h"
#include "contracts_support.h"
#include "weivel/wire.h"

#define HEX_ROOM (2 * WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES + 1)

static void write_hex(const uint8_t *fingerprint, char *hex) {
    size_t at;
    for (at = 0; at < WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES; at++) {
        snprintf(hex + 2 * at, 3, "%02x", fingerprint[at]);
    }
}

/** Prints the line the record needs for a contract it says otherwise or not at all. */
static void is_recorded(const char *recorded, const weivel_standard_contract *contract) {
    uint8_t fingerprint[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES] = {0};
    char hex[HEX_ROOM];
    char line[256];
    CHECK(weivel_standard_wire_fingerprint(contract->description, fingerprint, NULL) == WEIVEL_STATUS_OK);
    write_hex(fingerprint, hex);
    snprintf(line, sizeof line, "%s %s", contract->id, hex);
    if (strstr(recorded, line) == NULL) {
        fprintf(stderr, "not recorded: %s\n", line);
        check_failures++;
    }
}

int main(void) {
    static const char *const FILES[] = {"standard.contracts", "services.contracts", "forms.contracts",
                                        "described.contracts", "wire.contracts"};
    char *recorded = contracts_fixture("fingerprints.txt");
    size_t file;
    size_t at;
    for (file = 0; file < sizeof FILES / sizeof *FILES; file++) {
        char *text = contracts_fixture(FILES[file]);
        weivel_standard_contracts *contracts = NULL;
        size_t count = 0;
        const weivel_standard_contract *all;
        CHECK(weivel_standard_read_contracts(text, strlen(text), &contracts, NULL) == WEIVEL_STATUS_OK);
        all = weivel_standard_contracts_all(contracts, &count);
        CHECK(count > 0);
        for (at = 0; at < count; at++) {
            is_recorded(recorded, &all[at]);
        }
        weivel_standard_contracts_release(contracts);
        free(text);
    }
    free(recorded);
    return check_summary("contracts_fingerprints_test");
}
