/** The rules a host holds a library to, each broken alone, and the first told when several are. */
#if defined(_MSC_VER)
#define _CRT_SECURE_NO_WARNINGS
#endif

#include <stddef.h>
#include <stdio.h>
#include <string.h>

#include "check.h"
#include "weivel/contracts.h"

/** Three contracts, one for each list, the first two of one struct so their tables have one size. */
static const char TEXT[] = "weivel-contracts 1\n"
                           "contract a.first 1\n  answered-by first_table\n"
                           "definition first 1\noperation first go status\n  parameter context context input none - - -\n"
                           "struct first first sized 2\n  member size u32 none - - -\n  member context context none - - -\n"
                           "contract a.second 2\n  answered-by second_table\n"
                           "definition second 1\noperation second go status\n  parameter context context input none - - -\n"
                           "struct second second sized 2\n  member size u32 none - - -\n"
                           "  member context context none - - -\n"
                           "contract a.published 3\n  provided-by-plugins\n"
                           "definition third 1\noperation third go status\n  parameter context context input none - - -\n"
                           "struct third third sized 2\n  member size u32 none - - -\n  member context context none - - -\n"
                           "contract a.made 4\n  made-at-run-time\n"
                           "definition fourth 1\noperation fourth go status\n  parameter context context input none - - -\n"
                           "struct fourth fourth sized 2\n  member size u32 none - - -\n"
                           "  member context context none - - -\n"
                           "end 33\n";

typedef struct shaped {
    uint32_t size;
    void *context;
    weivel_status (*go)(void *context);
} shaped;

static const weivel_standard_library_function BYTES = {"echo", "a_echo", WEIVEL_STANDARD_FUNCTION_BYTES, 0};

/** A declaration that is right, for a case to break; `library` points into the rest. */
typedef struct declared {
    weivel_standard_library_service services[3];
    weivel_standard_library_contract published[2];
    weivel_standard_library_made made[1];
    weivel_standard_library library;
} declared;

static void declare(declared *right) {
    const weivel_standard_library empty = WEIVEL_INIT(weivel_standard_library);
    const weivel_standard_library_service first = {"a.first", NULL, 0, 1, 0};
    const weivel_standard_library_service bytes = {"a.bytes", &BYTES, 1, 7, 0};
    const weivel_standard_library_service second = {"a.second", NULL, 0, 2, 0};
    const weivel_standard_library_contract published = {"a.published", 3};
    const weivel_standard_library_contract other = {"a.other", 1};
    const weivel_standard_library_made made = {"a.made", 4};
    right->services[0] = first;
    right->services[1] = bytes;
    right->services[2] = second;
    right->published[0] = published;
    right->published[1] = other;
    right->made[0] = made;
    right->library = empty;
    right->library.services = right->services;
    right->library.service_count = 3;
    right->library.contracts = right->published;
    right->library.contract_count = 1;
    right->library.described_by = "a_contracts";
    right->library.made_at_run_time = right->made;
    right->library.made_at_run_time_count = 1;
}

static weivel_standard_contracts *read(const char *text) {
    weivel_standard_contracts *contracts = NULL;
    CHECK(weivel_standard_read_contracts(text, strlen(text), &contracts, NULL) == WEIVEL_STATUS_OK);
    return contracts;
}

/** Holds a refusal to its place and words, and `status` to what a call without a refusal answers too. */
static void is_told(const char *name, weivel_status status, weivel_standard_refusal *refusal, const char *path,
                    const char *words) {
    CHECK(status == WEIVEL_STATUS_REFUSED);
    check_text(refusal->path, path, name);
    if (refusal->detail == NULL || strstr(refusal->detail, words) == NULL || refusal->fix == NULL) {
        fprintf(stderr, "%s: said \"%s\", wanted \"%s\"\n", name, refusal->detail == NULL ? "" : refusal->detail, words);
        check_failures++;
    }
    weivel_standard_refusal_release(refusal);
}

static void refuses(const char *name, const declared *given, const weivel_standard_contracts *contracts,
                    const char *path, const char *words) {
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    is_told(name, weivel_standard_library_check(&given->library, contracts, &refusal), &refusal, path, words);
    CHECK(weivel_standard_library_check(&given->library, contracts, NULL) == WEIVEL_STATUS_REFUSED);
}

static void holds_a_declaration_to_its_text(const weivel_standard_contracts *contracts) {
    declared given;
    declare(&given);
    CHECK(weivel_standard_library_check(&given.library, contracts, NULL) == WEIVEL_STATUS_OK);
    given.library.contract_count = 2;
    refuses("one the text lacks", &given, contracts, "contracts[1].capability", "lists `a.other`");
    declare(&given);
    given.made[0].id = "a.published";
    given.library.contract_count = 0;
    refuses("another list", &given, contracts, "madeAtRunTime[0].id", "under `madeAtRunTime`");
    declare(&given);
    given.services[2].revision = 1;
    refuses("another revision", &given, contracts, "services[2].revision", "at revision 1 and the text at 2");
    declare(&given);
    given.library.made_at_run_time_count = 0;
    refuses("one only the text holds", &given, contracts, "describedBy", "holds `a.made`");
    declare(&given);
    given.services[2].functions = &BYTES;
    given.services[2].function_count = 1;
    refuses("a contract listed as bytes", &given, contracts, "describedBy", "holds `a.second`");
}

static void tells_the_first_of_several_faults(const weivel_standard_contracts *contracts) {
    declared given;
    declare(&given);
    given.made[0].revision = 9;
    given.published[0].revision = 9;
    given.services[2].id = "a.published";
    given.services[2].revision = 9;
    refuses("a table before a revision", &given, contracts, "services[2].id", "under `services`");
    given.services[2].id = "a.second";
    refuses("a service before a contract", &given, contracts, "services[2].revision", "`a.second`");
    given.services[2].revision = 2;
    refuses("a contract before one made at run time", &given, contracts, "contracts[0].revision", "`a.published`");
    given.library.contract_count = 0;
    refuses("the declaration before the text", &given, contracts, "madeAtRunTime[0].revision", "`a.made`");
}

static void needs_no_text_for_bytes_alone(const weivel_standard_contracts *contracts) {
    declared given;
    declare(&given);
    given.library.services = &given.services[1];
    given.library.service_count = 1;
    given.library.contract_count = 0;
    given.library.made_at_run_time_count = 0;
    given.library.described_by = NULL;
    CHECK(weivel_standard_library_check(&given.library, NULL, NULL) == WEIVEL_STATUS_OK);
    refuses("a text nothing names", &given, contracts, "describedBy", "holds `a.first`");
}

/** A caller compiled before `made_at_run_time` was appended lists none, whatever lies behind its struct. */
static void reads_a_declaration_within_its_size(const weivel_standard_contracts *contracts) {
    declared given;
    declare(&given);
    given.library.size = (uint32_t)offsetof(weivel_standard_library, made_at_run_time);
    refuses("a shorter declaration", &given, contracts, "describedBy", "holds `a.made`");
}

static void refuses_table(const char *name, const declared *given, const weivel_standard_contracts *contracts,
                          const void *const *tables, const char *path, const char *words) {
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    is_told(name, weivel_standard_library_check_tables(&given->library, contracts, tables, 3, &refusal), &refusal, path,
            words);
}

static void holds_each_table_to_the_text(const weivel_standard_contracts *contracts) {
    static const shaped FIRST = {(uint32_t)sizeof(shaped), NULL, NULL};
    static const shaped SECOND = {(uint32_t)sizeof(shaped), NULL, NULL};
    static const shaped SHORT = {(uint32_t)sizeof(shaped) - 1, NULL, NULL};
    static const shaped LONG = {(uint32_t)sizeof(shaped) + 1, NULL, NULL};
    const void *tables[] = {&FIRST, NULL, &SECOND};
    declared given;
    declare(&given);
    CHECK(weivel_standard_library_check_tables(&given.library, contracts, tables, 3, NULL) == WEIVEL_STATUS_OK);
    tables[1] = &FIRST;
    CHECK(weivel_standard_library_check_tables(&given.library, contracts, tables, 3, NULL) == WEIVEL_STATUS_OK);
    tables[2] = &FIRST;
    refuses_table("one table for two", &given, contracts, tables, "services[2]", "`a.first` and `a.second`");
    tables[2] = &SHORT;
    refuses_table("a byte short", &given, contracts, tables, "services[2]", "the table of `a.second` is");
    tables[2] = &LONG;
    refuses_table("a byte long", &given, contracts, tables, "services[2]", "the table of `a.second` is");
    tables[0] = NULL;
    refuses_table("no table", &given, contracts, tables, "services[0]", "`first_table` answers no table");
}

/** The second function finds a service the text does not answer, without the first having run. */
static void relies_on_no_other_check(const weivel_standard_contracts *contracts) {
    static const shaped TABLE = {(uint32_t)sizeof(shaped), NULL, NULL};
    const void *tables[] = {&TABLE, NULL, NULL};
    declared given;
    declare(&given);
    given.services[2].id = "a.other";
    refuses_table("no contract", &given, contracts, tables, "services[2].id", "lists `a.other`");
    given.services[2].id = "a.published";
    refuses_table("no answered contract", &given, contracts, tables, "services[2].id", "under `services`");
}

static void is_malformed(weivel_status status, weivel_standard_refusal *refusal) {
    CHECK(status == WEIVEL_STATUS_MALFORMED);
    CHECK(refusal->code == WEIVEL_STANDARD_REFUSAL_MALFORMED_CALL);
    weivel_standard_refusal_release(refusal);
}

static void answers_a_malformed_call(const weivel_standard_contracts *contracts) {
    const void *tables[] = {NULL, NULL, NULL};
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    declared given;
    declare(&given);
    is_malformed(weivel_standard_library_check(NULL, contracts, &refusal), &refusal);
    is_malformed(weivel_standard_library_check(&given.library, NULL, &refusal), &refusal);
    is_malformed(weivel_standard_library_check_tables(&given.library, contracts, NULL, 3, &refusal), &refusal);
    is_malformed(weivel_standard_library_check_tables(&given.library, contracts, tables, 2, &refusal), &refusal);
    is_malformed(weivel_standard_library_check_tables(&given.library, contracts, tables, 4, &refusal), &refusal);
    is_malformed(weivel_standard_library_check_tables(&given.library, NULL, tables, 3, &refusal), &refusal);
    given.library.size = (uint32_t)(offsetof(weivel_standard_library, storage) + sizeof(void *) - 1);
    is_malformed(weivel_standard_library_check(&given.library, contracts, &refusal), &refusal);
    refusal.size = 4;
    CHECK(weivel_standard_library_check(&given.library, contracts, &refusal) == WEIVEL_STATUS_MALFORMED);
}

int main(void) {
    weivel_standard_contracts *contracts = read(TEXT);
    holds_a_declaration_to_its_text(contracts);
    tells_the_first_of_several_faults(contracts);
    needs_no_text_for_bytes_alone(contracts);
    reads_a_declaration_within_its_size(contracts);
    holds_each_table_to_the_text(contracts);
    relies_on_no_other_check(contracts);
    answers_a_malformed_call(contracts);
    weivel_standard_contracts_release(contracts);
    return check_summary("library_check_test");
}
