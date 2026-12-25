/**
 * What weivel-describe writes of each header is, line by line, the contract the texts under `test/contracts` say, which
 * `contracts_described_test.c` holds against the compiler; and read back it is the same description again.
 */
#include <stdlib.h>

#include "allocation.h"
#include "check.h"
#include "contract.h"
#include "contracts_support.h"
#include "reader.h"

#define HEADERS 4
#define STANDARD WEIVEL_STANDARD_HEADERS
#define DESCRIBE WEIVEL_DESCRIBE_FIXTURES
#define TESTS WEIVEL_TEST_DIRECTORY

typedef struct text_case {
    const char *file;
    const char *id;
    const char *definition;
    uint32_t table;
    const char *answered_by;
    const char *headers[HEADERS];
    /** A text of `test/contracts` holding what the definition nests of another library, or NULL. */
    const char *elsewhere;
} text_case;

#define ANSWERED WEIVEL_STANDARD_CONTRACT_ANSWERED
#define PLUGINS WEIVEL_STANDARD_CONTRACT_PROVIDED_BY_PLUGINS
#define MADE WEIVEL_STANDARD_CONTRACT_MADE_AT_RUN_TIME
#define SERVICES STANDARD "/services.h"

static const text_case CASES[] = {
    {"standard.txt", "weivel.config", "weivel_standard_config", MADE, NULL, {SERVICES}, NULL},
    {"standard.txt", "weivel.secrets", "weivel_standard_secrets", MADE, NULL, {SERVICES}, NULL},
    {"standard.txt", "weivel.paths", "weivel_standard_paths", MADE, NULL, {SERVICES}, NULL},
    {"standard.txt", "weivel.log", "weivel_standard_log", MADE, NULL, {SERVICES}, NULL},
    {"standard.txt", "weivel.events", "weivel_standard_events", MADE, NULL, {SERVICES, STANDARD "/events.h"}, NULL},
    {"services.txt", "weivel.scope", "weivel_standard_scopes", ANSWERED, "services_test_scopes_definition",
     {SERVICES, STANDARD "/scope.h"}, "standard.txt"},
    {"services.txt", "weivel.host", "weivel_standard_host", ANSWERED, "services_test_host_definition",
     {SERVICES, STANDARD "/host.h"}, NULL},
    {"forms.txt", "probe.every-form", "probe_definition", ANSWERED, "probe_definition_of",
     {SERVICES, DESCRIBE "/every_form.h"}, NULL},
    {"forms.txt", "probe.remote", "probe_remote", PLUGINS, NULL, {DESCRIBE "/nested_remote.h"}, NULL},
    {"forms.txt", "probe.lender", "probe_lender", PLUGINS, NULL,
     {DESCRIBE "/nested_remote.h", DESCRIBE "/nested.h"}, "forms.txt"},
    {"forms.txt", "probe.waiter", "probe_waiter", MADE, NULL, {DESCRIBE "/cancels.h"}, NULL},
    {"described.txt", "described-mirror", "described_mirror", ANSWERED, "described_mirror_definition",
     {SERVICES, TESTS "/described/described.h"}, NULL},
    {"described.txt", "described-walker", "described_walker", ANSWERED, "described_walker_definition",
     {SERVICES, TESTS "/described/described.h"}, NULL},
    {"wire.txt", "wire.probe", "probe", PLUGINS, NULL, {SERVICES, TESTS "/wire/probe.h"}, NULL},
    {"wire.txt", "wire.carries-description", "carries_description", PLUGINS, NULL,
     {SERVICES, TESTS "/wire/kinds.h"}, NULL},
    {"wire.txt", "wire.stoppable-subscriptions", "stoppable_subscriptions", PLUGINS, NULL,
     {SERVICES, TESTS "/wire/kinds.h"}, NULL},
    {"wire.txt", "wire.takes-definition", "takes_definition", PLUGINS, NULL, {SERVICES, TESTS "/wire/kinds.h"}, NULL},
    {"wire.txt", "wire.answers-definition", "answers_definition", PLUGINS, NULL,
     {SERVICES, TESTS "/wire/kinds.h"}, NULL},
    {"wire.txt", "wire.carries-definition", "carries_definition", PLUGINS, NULL,
     {SERVICES, TESTS "/wire/kinds.h"}, NULL},
    {"wire.txt", "wire.ninefold", "ninefold", PLUGINS, NULL, {SERVICES, TESTS "/wire/kinds.h"}, NULL},
    {"wire.txt", "wire.subscriptions", "subscriptions", PLUGINS, NULL, {SERVICES, TESTS "/wire/kinds.h"}, NULL},
    {"wire.txt", "wire.takes-offer", "takes_offer", PLUGINS, NULL, {SERVICES, TESTS "/wire/kinds.h"}, NULL},
    {"wire.txt", "wire.cancellable", "cancellable", PLUGINS, NULL, {SERVICES, TESTS "/wire/kinds.h"}, NULL},
    {"wire.txt", "wire.releasing", "releasing", MADE, NULL,
     {SERVICES, TESTS "/wire/kinds.h", TESTS "/wire/releasing.h"}, NULL},
    {"wire.txt", "wire.receipt-cancellable", "receipt_cancellable", PLUGINS, NULL,
     {SERVICES, TESTS "/wire/kinds.h"}, NULL},
};

static size_t header_count(const char *const *headers) {
    size_t count = 0;
    while (count < HEADERS && headers[count] != NULL) {
        count++;
    }
    return count;
}

static weivel_standard_contracts *read_text(const char *text) {
    weivel_standard_contracts *contracts = NULL;
    CHECK(weivel_standard_read_contracts(text, strlen(text), &contracts, NULL) == WEIVEL_STATUS_OK);
    return contracts;
}

/** The text of a fixture with its one contract `id` alone, its line ends as LF. */
static built_text contract_alone(const char *file, const char *id) {
    char *text = contracts_fixture(file);
    built_text alone = built_begin("weivel-contracts 1\n");
    const char *line = text;
    int is_inside = 0;
    while (*line != '\0') {
        size_t length = strcspn(line, "\r\n");
        if (strncmp(line, "contract ", 9) == 0) {
            is_inside = strncmp(line + 9, id, strlen(id)) == 0 && line[9 + strlen(id)] == ' ';
        }
        if (is_inside && strncmp(line, "end ", 4) != 0) {
            built_add(&alone, "%.*s\n", (int)length, line);
        }
        line += length;
        line += strspn(line, "\r");
        line += *line == '\n';
    }
    free(text);
    built_end(&alone);
    return alone;
}

/** Everything one description of a header needs, released together. */
typedef struct described_header {
    weivel_standard_contracts *elsewhere;
    const weivel_standard_contracts *texts[1];
    const char *names[16];
    describe_contract_request request;
    describe_refusal refusal;
    written_text text;
    describe_outcome outcome;
} described_header;

static void name_elsewhere(described_header *made, describe_names *names) {
    size_t count = 0;
    const weivel_standard_contract *all = weivel_standard_contracts_all(made->elsewhere, &count);
    size_t at;
    for (at = 0; at < count; at++) {
        if (describe_is_elsewhere(&made->request, all[at].description->definition)) {
            made->names[names->elsewhere_count++] = all[at].description->definition;
        }
    }
    names->elsewhere = made->names;
}

static void describe_header(const text_case *item, described_header *made) {
    describe_model model;
    describe_names names = describe_names_of_the_standard();
    memset(made, 0, sizeof *made);
    if (item->elsewhere != NULL) {
        char *text = contracts_fixture(item->elsewhere);
        made->elsewhere = read_text(text);
        free(text);
        made->texts[0] = made->elsewhere;
        made->request.elsewhere = made->texts;
        made->request.elsewhere_count = 1;
    }
    made->request.id = item->id;
    made->request.definition = item->definition;
    made->request.table = item->table;
    made->request.answered_by = item->answered_by;
    name_elsewhere(made, &names);
    made->outcome = describe_read(&model, item->headers, header_count(item->headers), &names, &made->refusal);
    if (made->outcome == DESCRIBE_DONE) {
        made->outcome = describe_contract(&model, &made->request, &made->text, &made->refusal);
        describe_model_release(&model);
    }
}

static void release_described(described_header *made) {
    weivel_standard_contracts_release(made->elsewhere);
    describe_refusal_release(&made->refusal);
    written_release(&made->text);
}

static void writes_what_the_text_says(const text_case *item) {
    built_text expected = contract_alone(item->file, item->id);
    described_header made;
    describe_header(item, &made);
    if (made.outcome != DESCRIBE_DONE) {
        fprintf(stderr, "%s: outcome %d: %s\n", item->id, (int)made.outcome,
                made.refusal.message == NULL ? "" : made.refusal.message);
        check_failures++;
    } else {
        check_text(made.text.bytes, expected.bytes, item->id);
    }
    release_described(&made);
    built_release(&expected);
}

/* Refusals. */

typedef struct refused_text {
    text_case item;
    const char *said;
} refused_text;

static const refused_text REFUSED[] = {
    {{NULL, "probe.plain", "probe_waiter_plain", PLUGINS, NULL, {DESCRIBE "/no_revision.h"}, NULL},
     "`probe_waiter_plain` states no `@revision`"},
    {{NULL, "probe.lender", "probe_lender", PLUGINS, NULL, {DESCRIBE "/nested_remote.h", DESCRIBE "/nested.h"}, NULL},
     "`probe_remote` is a contract of its own"},
    {{NULL, "Probe", "probe_waiter", MADE, NULL, {DESCRIBE "/cancels.h"}, NULL}, "a contract's id is needed"},
    {{NULL, "probe.waiter", "probe_note", MADE, NULL, {DESCRIBE "/cancels.h"}, NULL},
     "is not a definition any scanned header declares"},
    {{NULL, "probe.loop", "probe_ping", MADE, NULL, {DESCRIBE "/refused/definition_cycle.h"}, NULL},
     "reaches itself"},
};

static void refuses(const refused_text *refused) {
    described_header made;
    describe_header(&refused->item, &made);
    if (made.outcome != DESCRIBE_REFUSED || strstr(made.refusal.message, refused->said) == NULL) {
        fprintf(stderr, "expected \"%s\", got outcome %d: %s\n", refused->said, (int)made.outcome,
                made.refusal.message == NULL ? "" : made.refusal.message);
        check_failures++;
    }
    CHECK(made.text.bytes == NULL);
    release_described(&made);
}

/* Putting texts together. */

static void joins_the_texts_of_a_library(void) {
    static const char *const FILES[] = {"services.txt", "forms.txt"};
    weivel_standard_contracts *read[2];
    const weivel_standard_contracts *parts[2];
    describe_refusal refusal;
    written_text text = {NULL, 0, 0, 0};
    weivel_standard_contracts *whole;
    size_t count = 0;
    size_t at;
    for (at = 0; at < 2; at++) {
        char *bytes = contracts_fixture(FILES[at]);
        read[at] = read_text(bytes);
        parts[at] = read[at];
        free(bytes);
    }
    CHECK(describe_join(parts, 2, &text, &refusal) == DESCRIBE_DONE);
    whole = read_text(text.bytes);
    CHECK(weivel_standard_contracts_all(whole, &count) != NULL && count == 6);
    for (at = 0; at < count; at++) {
        const weivel_standard_contract *joined = &weivel_standard_contracts_all(whole, &count)[at];
        const weivel_standard_contract *part = weivel_standard_contract_named(read[at < 2 ? 0 : 1], joined->id);
        CHECK(part != NULL && part->table == joined->table);
        CHECK(part != NULL && contracts_same_description(joined->id, part->description, joined->description));
    }
    CHECK(strstr(text.bytes, "  of weivel.config 1\n") != NULL);
    weivel_standard_contracts_release(whole);
    written_release(&text);
    parts[1] = parts[0];
    CHECK(describe_join(parts, 2, &text, &refusal) == DESCRIBE_REFUSED);
    CHECK(strstr(refusal.message, "`weivel.scope`, which was given before it") != NULL && text.bytes == NULL);
    describe_refusal_release(&refusal);
    weivel_standard_contracts_release(read[0]);
    weivel_standard_contracts_release(read[1]);
}

int main(void) {
    size_t at;
    for (at = 0; at < sizeof CASES / sizeof CASES[0]; at++) {
        writes_what_the_text_says(&CASES[at]);
    }
    for (at = 0; at < sizeof REFUSED / sizeof REFUSED[0]; at++) {
        refuses(&REFUSED[at]);
    }
    joins_the_texts_of_a_library();
    return check_summary("describe_text_test");
}
