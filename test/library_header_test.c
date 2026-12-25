/**
 * A header made from a text says the same contracts: weivel-describe reads it back as the same text, line by line.
 */
#include <stdlib.h>

#include "allocation.h"
#include "check.h"
#include "contract.h"
#include "contract_origins.h"
#include "contracts_support.h"
#include "files.h"
#include "library.h"
#include "reader.h"

#define NAMED_ROOM 64

static char *read_whole(const char *path, size_t *length) {
    char *bytes = NULL;
    CHECK(weivel_standard_files_read(path, &bytes, length) == WEIVEL_STANDARD_FILES_DONE);
    return bytes;
}

static weivel_standard_contracts *read_fixture(const char *file) {
    char *text = contracts_fixture(file);
    weivel_standard_contracts *contracts = NULL;
    CHECK(weivel_standard_read_contracts(text, strlen(text), &contracts, NULL) == WEIVEL_STATUS_OK);
    free(text);
    return contracts;
}

static const char *origin_in(void *context, const weivel_standard_description *nested) {
    return weivel_standard_contract_origin(context, nested);
}

static written_text text_of(const weivel_standard_contracts *contracts, const weivel_standard_contract *contract) {
    written_text text = {NULL, 0, 0, 0};
    written_begin(&text);
    CHECK(written_contract(&text, contract, origin_in, (void *)contracts) == NULL);
    written_end(&text);
    return text;
}

/** The made header beside the standard's own ones it includes, as an author hands them to weivel-describe. */
static describe_outcome describe_made(const written_text *header, const describe_contract_request *request,
                                      const describe_names *names, written_text *text, describe_refusal *refusal) {
    static const char *const PATHS[] = {WEIVEL_STANDARD_HEADERS "/services.h", WEIVEL_STANDARD_HEADERS "/events.h",
                                        "made.h"};
    const char *texts[3];
    size_t lengths[3];
    describe_model model;
    describe_outcome outcome;
    char *services = read_whole(PATHS[0], &lengths[0]);
    char *events = read_whole(PATHS[1], &lengths[1]);
    texts[0] = services;
    texts[1] = events;
    texts[2] = header->bytes;
    lengths[2] = header->length;
    outcome = describe_read_texts(&model, PATHS, texts, lengths, 3, names, refusal);
    if (outcome == DESCRIBE_DONE) {
        outcome = describe_contract(&model, request, text, refusal);
        describe_model_release(&model);
    }
    weivel_standard_memory_release(services);
    weivel_standard_memory_release(events);
    return outcome;
}

static void name_elsewhere(const describe_contract_request *request, describe_names *names, const char **named) {
    size_t text;
    size_t at;
    for (text = 0; text < request->elsewhere_count; text++) {
        size_t count = 0;
        const weivel_standard_contract *all = weivel_standard_contracts_all(request->elsewhere[text], &count);
        for (at = 0; at < count; at++) {
            if (describe_is_elsewhere(request, all[at].description->definition)) {
                named[names->elsewhere_count++] = all[at].description->definition;
            }
        }
    }
    names->elsewhere = named;
}

static void describes_back(const weivel_standard_contracts *contracts, const weivel_standard_contracts *standard,
                           const written_text *header, const weivel_standard_contract *contract) {
    const weivel_standard_contracts *const elsewhere[] = {standard, contracts};
    describe_contract_request request = {contract->id, contract->description->definition, contract->table,
                                         contract->answered_by, elsewhere, 2};
    describe_names names = describe_names_of_the_standard();
    const char *named[NAMED_ROOM];
    written_text expected = text_of(contracts, contract);
    written_text text = {NULL, 0, 0, 0};
    describe_refusal refusal = {NULL, 0, NULL};
    name_elsewhere(&request, &names, named);
    if (describe_made(header, &request, &names, &text, &refusal) != DESCRIBE_DONE) {
        fprintf(stderr, "%s: line %u: %s\n%s\n", contract->id, (unsigned)refusal.line, refusal.message, header->bytes);
        check_failures++;
    } else {
        check_text(text.bytes, expected.bytes, contract->id);
    }
    describe_refusal_release(&refusal);
    written_release(&text);
    written_release(&expected);
}

static void says_the_same_as_its_text(const char *file) {
    weivel_standard_contracts *contracts = read_fixture(file);
    weivel_standard_contracts *standard = read_fixture("standard.contracts");
    written_text header = {NULL, 0, 0, 0};
    written_text why = {NULL, 0, 0, 0};
    size_t count = 0;
    const weivel_standard_contract *all = weivel_standard_contracts_all(contracts, &count);
    size_t at;
    if (!library_header(contracts, &header, &why)) {
        fprintf(stderr, "%s: %s\n", file, why.bytes);
        check_failures++;
    } else {
        for (at = 0; at < count; at++) {
            describes_back(contracts, standard, &header, &all[at]);
        }
    }
    written_release(&header);
    written_release(&why);
    weivel_standard_contracts_release(contracts);
    weivel_standard_contracts_release(standard);
}

#define FIRST "contract a.b 1\n  provided-by-plugins\ndefinition a 1\n"
#define OWN "struct a a sized 2\n  member size u32 none - - -\n  member context context none - - -\n"
#define TAKING_ONE \
    "operation a go status\n  parameter context context input none - - -\n  parameter first pointer input struct one - -\n"

typedef struct header_case {
    const char *name;
    const char *lines;
    /** What the header holds, or what the refusal says when it is refused. */
    const char *wanted;
    int is_refused;
} header_case;

static const header_case HEADERS[] = {
    {"structs in rings",
     FIRST TAKING_ONE "struct a one unsized 0\n  member next pointer struct two - -\n"
                      "struct a two unsized 0\n  member back pointer struct one - -\n" OWN,
     "typedef struct two two;\n", 0},
    {"a ring holding one of its structs by value",
     FIRST TAKING_ONE "struct a one unsized 0\n  member next pointer struct two - -\n"
                      "struct a two unsized 0\n  member held struct none one - -\n" OWN,
     "    const two *next;\n} one;\n\ntypedef struct two {\n    one held;\n} two;\n", 0},
    {"a struct after the one that needs it",
     FIRST TAKING_ONE "struct a one unsized 0\n  member held struct none two - -\n"
                      "struct a two unsized 0\n  member number u32 none - - -\n" OWN,
     "typedef struct two {\n    uint32_t number;\n} two;\n\ntypedef struct one {\n", 0},
    {"a name that is a word of C",
     FIRST TAKING_ONE "struct a one unsized 0\n  member default u32 none - - -\n" OWN, "`default` is a word of C", 1},
    {"one name for two structs",
     FIRST TAKING_ONE "struct a one unsized 0\n  member number u32 none - - -\n" OWN
                      "contract b.c 1\n  provided-by-plugins\ndefinition c 1\noperation c go status\n"
                      "  parameter context context input none - - -\n  parameter first pointer input struct one - -\n"
                      "struct c one unsized 0\n  member number u64 none - - -\n"
                      "struct c c sized 2\n  member size u32 none - - -\n  member context context none - - -\n",
     "`one` stands for two things", 1},
    {"a name of the standard's for another struct",
     FIRST "operation a go status\n  parameter context context input none - - -\n"
           "  parameter first pointer input struct weivel_standard_setting - -\n"
           "struct a weivel_standard_setting unsized 0\n  member number u64 none - - -\n" OWN,
     "`weivel_standard_setting` stands for two things", 1},
};

static void makes(const header_case *item) {
    built_text text = built_begin("weivel-contracts 1\n");
    weivel_standard_contracts *contracts = NULL;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    written_text header = {NULL, 0, 0, 0};
    written_text why = {NULL, 0, 0, 0};
    const written_text *said = item->is_refused ? &why : &header;
    built_add(&text, "%s", item->lines);
    built_end(&text);
    if (weivel_standard_read_contracts(text.bytes, text.length, &contracts, &refusal) != WEIVEL_STATUS_OK) {
        fprintf(stderr, "%s: %s\n", item->name, refusal.detail);
        check_failures++;
    } else if (library_header(contracts, &header, &why) == item->is_refused || said->bytes == NULL ||
               strstr(said->bytes, item->wanted) == NULL) {
        fprintf(stderr, "%s: wanted \"%s\", got \"%s%s\"\n", item->name, item->wanted,
                header.bytes == NULL ? "" : header.bytes, why.bytes == NULL ? "" : why.bytes);
        check_failures++;
    }
    weivel_standard_refusal_release(&refusal);
    written_release(&header);
    written_release(&why);
    built_release(&text);
    weivel_standard_contracts_release(contracts);
}

int main(void) {
    static const char *const FILES[] = {"forms.contracts", "services.contracts", "described.contracts", "wire.contracts", "standard.contracts"};
    size_t at;
    for (at = 0; at < sizeof FILES / sizeof FILES[0]; at++) {
        says_the_same_as_its_text(FILES[at]);
    }
    for (at = 0; at < sizeof HEADERS / sizeof HEADERS[0]; at++) {
        makes(&HEADERS[at]);
    }
    return check_summary("library_header_test");
}
