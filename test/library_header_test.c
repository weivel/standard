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

static const header_request NOTHING_ELSEWHERE = {NULL, 0, {NULL, NULL}};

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
    if (!library_header(contracts, &NOTHING_ELSEWHERE, &header, &why)) {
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
    {"a name that is a word of C++",
     FIRST TAKING_ONE "struct a one unsized 0\n  member class u32 none - - -\n" OWN,
     "`class` is a word of C, of C++", 1},
    {"a name that is a macro of the headers",
     FIRST TAKING_ONE "struct a one unsized 0\n  member offsetof u32 none - - -\n" OWN, "`offsetof` is a word of C", 1},
    {"a name of the made header's own",
     FIRST TAKING_ONE "struct a one unsized 0\n  member weivel_contract_status_a_b u32 none - - -\n" OWN,
     "`weivel_contract_status_a_b` is a word of C", 1},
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
    } else if (library_header(contracts, &NOTHING_ELSEWHERE, &header, &why) == item->is_refused || said->bytes == NULL ||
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

/* Types other headers declare. */

/** Structs held, pointed at and in a ring, an enum, a handle, a nested definition and a copy of the standard's. */
static const char KINDS_OF_TYPE[] =
    FIRST "operation a go status\n  parameter context context input none - - -\n"
          "  parameter first pointer input struct one - -\n  parameter ear definition input none ear - -\n"
          "  parameter told pointer input struct teller - -\n  parameter how pointer input struct status - -\n"
          "  parameter why pointer input struct weivel_standard_service_refusal - -\n"
          "  parameter thing handle answer none thing - drop\n"
          "operation a drop nothing\n  parameter context context input none - - -\n"
          "  parameter thing handle input none thing - drop\n"
          "struct a status unsized 0\n  member number u32 none - - -\n"
          "struct a teller unsized 0\n  member value pointer value - - -\n"
          "  member made described-definition none about - -\n  member about description none - - -\n"
          "struct a two unsized 0\n  member back pointer struct one - -\n"
          "struct a three unsized 0\n  member mode u32 none mode - -\n"
          "struct a one unsized 0\n  member next pointer struct two - -\n  member held struct none three - -\n"
          "struct a weivel_standard_service_refusal sized 4\n  member size u32 none - - -\n"
          "  member detail text none - - -\n  member fix text none - - -\n  member storage storage none - - -\n"
          OWN "enum a mode\n  entry FAST 1\n"
          "definition ear 1\noperation ear hear status\n  parameter context context input none - - -\n"
          "  parameter heard pointer input struct word - -\n"
          "struct ear word unsized 0\n  member text text none - - -\n"
          "struct ear ear sized 2\n  member size u32 none - - -\n  member context context none - - -\n";

#define LEFT_ROOM 3
#define SAID_ROOM 4

typedef struct left_case {
    const char *name;
    declared_elsewhere left[LEFT_ROOM];
    declared_elsewhere status;
    const char *held[SAID_ROOM];
    const char *not_held[SAID_ROOM];
    /** What the refusal says, or NULL when a header is made. */
    const char *refused;
} left_case;

static const left_case LEFT[] = {
    {"nothing", {{NULL, NULL}}, {NULL, NULL}, {"#include \"weivel/core.h\"\n", "} one;", "weivel_status (*go)"},
     {NULL}, NULL},
    {"a struct with all it is made of", {{"x/one.h", "one"}}, {NULL, NULL},
     {"#include \"x/one.h\"\n", "#include \"weivel/core.h\"\n", "} word;", "const one *first"},
     {"typedef struct one ", "typedef struct two ", "typedef struct three "}, NULL},
    {"an enum a left struct holds", {{"x/one.h", "one"}}, {NULL, NULL}, {"typedef enum mode"}, {NULL}, NULL},
    {"a check of each member left", {{"x/one.h", "one"}}, {NULL, NULL},
     {"typedef struct weivel_contracts_a_b_one {\n    const two *next;\n    three held;\n}",
      "_ASSERT(offsetof(three, mode) == offsetof(weivel_contracts_a_b_three, mode) &&",
      "_ASSERT(sizeof(two) == sizeof(weivel_contracts_a_b_two),"}, {"weivel_contracts_a_b_word", "_STATUS"}, NULL},
    {"a check of each entry and of the status", {{"x.h", "mode"}}, {"x.h", "my_status"},
     {"_ASSERT(FAST + 0u == 1u,", "_ASSERT(sizeof(my_status) == sizeof(weivel_contract_status_a_b),"}, {NULL}, NULL},
    {"what a copy alone spells", {{"x.h", "teller"}}, {"x.h", "my_status"},
     {"#include \"weivel/value.h\"\n", "#include \"weivel/description.h\"\n"}, {"} teller;"}, NULL},
    {"a struct named status, and a status", {{"x.h", "status"}}, {"x.h", "my_status"},
     {"} weivel_contracts_a_b_status;", "} weivel_contract_status_a_b;"}, {NULL}, NULL},
    {"an enum of the text as the status, left too", {{"x.h", "mode"}}, {"x.h", "mode"}, {"mode (*go)"}, {NULL}, NULL},
    {"an enum alone", {{"mode.h", "mode"}}, {NULL, NULL}, {"} three;", "/** A mode. */"}, {"typedef enum mode"}, NULL},
    {"a handle", {{"thing.h", "thing"}}, {NULL, NULL}, {"thing **thing"}, {"typedef struct thing"}, NULL},
    {"a nested definition with what its operations take", {{"ear.h", "ear"}}, {NULL, NULL}, {"const ear *ear"},
     {"} ear;", "} word;"}, NULL},
    {"a type of another header below one named", {{"x/one.h", "one"}, {"mode.h", "mode"}}, {NULL, NULL},
     {"#include \"x/one.h\"\n#include \"mode.h\"\n"}, {"typedef enum mode"}, NULL},
    {"two types of one header", {{"x.h", "mode"}, {"y.h", "thing"}, {"x.h", "one"}}, {"y.h", "my_status"},
     {"#include \"x.h\"\n#include \"y.h\"\n\n", "my_status (*go)", "my_status (*hear)", "void (*drop)"},
     {"weivel_status", "weivel/core.h", "#include \"x.h\"\n#include \"y.h\"\n#include"}, NULL},
    {"a status alone", {{NULL, NULL}}, {"status.h", "my_status"},
     {"#include \"status.h\"\n", "#include \"weivel/services.h\"\n", "my_status (*go)"}, {"weivel_status"}, NULL},
    {"a type no contract names", {{"x.h", "four"}}, {NULL, NULL}, {NULL}, {NULL}, "no contract names a type `four`"},
    {"an entry", {{"x.h", "FAST"}}, {NULL, NULL}, {NULL}, {NULL}, "no contract names a type `FAST`"},
    {"a type of the standard's no contract names", {{"x.h", "weivel_standard_config"}}, {NULL, NULL}, {NULL}, {NULL},
     "no contract names a type `weivel_standard_config`"},
    {"a type of the standard's", {{"x.h", "weivel_standard_service_refusal"}}, {NULL, NULL}, {NULL}, {NULL},
     "`weivel_standard_service_refusal` comes from \"weivel/services.h\" already"},
    {"a type twice", {{"x.h", "one"}, {"y.h", "one"}}, {NULL, NULL}, {NULL}, {NULL},
     "`one` comes from \"x.h\" already"},
    {"no header", {{"", "one"}}, {NULL, NULL}, {NULL}, {NULL}, "is no header"},
    {"a header that ends its line", {{"x.h\"\n#error", "one"}}, {NULL, NULL}, {NULL}, {NULL}, "is no header"},
    {"a status without a header", {{NULL, NULL}}, {"", "my_status"}, {NULL}, {NULL}, "is no header"},
    {"a status that is a word of C", {{NULL, NULL}}, {"x.h", "void"}, {NULL}, {NULL}, "`void` is a word of C"},
    {"a status that is a word of C++", {{NULL, NULL}}, {"x.h", "class"}, {NULL}, {NULL}, "`class` is a word of C"},
    {"a status that is no value", {{NULL, NULL}}, {"x.h", "NULL"}, {NULL}, {NULL}, "`NULL` is a word of C"},
    {"a struct of the text as the status", {{NULL, NULL}}, {"x.h", "one"}, {NULL}, {NULL}, "`one` is declared by"},
    {"a struct left as the status", {{"x.h", "one"}}, {"x.h", "one"}, {NULL}, {NULL}, "`one` is declared by"},
    {"an entry as the status", {{NULL, NULL}}, {"x.h", "FAST"}, {NULL}, {NULL}, "`FAST` is declared by"},
    {"a status that is no name", {{NULL, NULL}}, {"x.h", "enum my"}, {NULL}, {NULL}, "`enum my` is no name of a type"},
};

static void leaves(const weivel_standard_contracts *contracts, const left_case *item) {
    header_request request = {item->left, 0, item->status};
    written_text header = {NULL, 0, 0, 0};
    written_text why = {NULL, 0, 0, 0};
    size_t at;
    int is_right;
    while (request.type_count < LEFT_ROOM && item->left[request.type_count].type != NULL) {
        request.type_count++;
    }
    is_right = library_header(contracts, &request, &header, &why) == (item->refused == NULL);
    if (item->refused != NULL) {
        is_right = is_right && why.bytes != NULL && strstr(why.bytes, item->refused) != NULL;
    }
    for (at = 0; is_right && at < SAID_ROOM; at++) {
        is_right = (item->held[at] == NULL || strstr(header.bytes, item->held[at]) != NULL) &&
                   (item->not_held[at] == NULL || strstr(header.bytes, item->not_held[at]) == NULL);
    }
    if (!is_right) {
        fprintf(stderr, "%s left to other headers: \"%s%s\"\n", item->name, header.bytes == NULL ? "" : header.bytes,
                why.bytes == NULL ? "" : why.bytes);
        check_failures++;
    }
    written_release(&header);
    written_release(&why);
}

static void leaves_types_to_other_headers(void) {
    built_text text = built_begin("weivel-contracts 1\n");
    weivel_standard_contracts *contracts = NULL;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    size_t at;
    built_add(&text, "%s", KINDS_OF_TYPE);
    built_end(&text);
    if (weivel_standard_read_contracts(text.bytes, text.length, &contracts, &refusal) != WEIVEL_STATUS_OK) {
        fprintf(stderr, "the text of every kind of type: %s\n", refusal.detail);
        check_failures++;
    }
    for (at = 0; contracts != NULL && at < sizeof LEFT / sizeof LEFT[0]; at++) {
        leaves(contracts, &LEFT[at]);
    }
    weivel_standard_refusal_release(&refusal);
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
    leaves_types_to_other_headers();
    return check_summary("library_header_test");
}
