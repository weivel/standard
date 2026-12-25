/**
 * What bounds the reader: how many structs, definitions, lines and contracts it takes, that a text past a limit costs
 * no more than its length, and that the deepest text it takes is read on a small stack.
 */
#include "test_threads.h"

#include <stdlib.h>

#include <time.h>

#include "check.h"
#include "contracts_support.h"

#if defined(__SANITIZE_ADDRESS__) || defined(__SANITIZE_THREAD__)
#define SANITIZED 1
#elif defined(__has_feature)
#if __has_feature(address_sanitizer) || __has_feature(thread_sanitizer)
#define SANITIZED 1
#endif
#endif

/** @implNote A sanitizer's redzones make every frame several times larger, so a sanitized build is given more. */
#if defined(SANITIZED)
#define SMALL_STACK ((size_t)8 * 128 * 1024)
#else
#define SMALL_STACK ((size_t)128 * 1024)
#endif

#define BEGINNING "weivel-contracts 1\ncontract a.b 1\n  provided-by-plugins\n"
#define OWN_STRUCT "  member size u32 none - - -\n  member context context none - - -\n"
#define CONTEXT "  parameter context context input none - - -\n"

/** A text read on a thread of its own, and what the reading answered. */
typedef struct small_reading {
    const char *text;
    weivel_status status;
    char detail[256];
} small_reading;

static void read_there(void *argument) {
    small_reading *reading = argument;
    weivel_standard_contracts *contracts = NULL;
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    reading->status = weivel_standard_read_contracts(reading->text, strlen(reading->text), &contracts, &refusal);
    snprintf(reading->detail, sizeof reading->detail, "%s", refusal.detail == NULL ? "" : refusal.detail);
    weivel_standard_contracts_release(contracts);
    weivel_standard_refusal_release(&refusal);
}

/** Reads the text on a small stack and frees it: taken when `said` is NULL, else refused with those words. */
static void reads_on_a_small_stack(const char *name, built_text *text, const char *said) {
    small_reading reading = {built_end(text), WEIVEL_STATUS_MALFORMED, ""};
    started_thread thread;
    CHECK(thread_start_with_stack(&thread, read_there, &reading, SMALL_STACK));
    thread_join(&thread);
    if (reading.status != (said == NULL ? WEIVEL_STATUS_OK : WEIVEL_STATUS_REFUSED) ||
        (said != NULL && strstr(reading.detail, said) == NULL)) {
        fprintf(stderr, "%s: status %d, \"%s\"\n", name, (int)reading.status, reading.detail);
        check_failures++;
    }
    built_release(text);
}

/* Structs. */

/** A definition whose `count` structs beside its own each hold the next through `reference`, the last a number. */
static built_text chain_of_structs(unsigned count, const char *reference) {
    built_text text = built_begin(BEGINNING "definition a 0\nstruct a a sized 2\n" OWN_STRUCT);
    unsigned at;
    for (at = 0; at + 1 < count; at++) {
        built_add(&text, "struct a s%u unsized 0\n  member next %s s%u - -\n", at, reference, at + 1);
    }
    built_add(&text, "struct a s%u unsized 0\n  member number u32 none - - -\n", at);
    return text;
}

static void holds_structs_by_value_as_deep_as_it_may(void) {
    built_text deepest = chain_of_structs(WEIVEL_STANDARD_CONTRACT_HELD_LIMIT, "struct none");
    built_text deeper = chain_of_structs(WEIVEL_STANDARD_CONTRACT_HELD_LIMIT + 1, "struct none");
    built_text longest = chain_of_structs(WEIVEL_STANDARD_CONTRACT_STRUCT_LIMIT - 1, "struct none");
    reads_on_a_small_stack("the deepest struct", &deepest, NULL);
    reads_on_a_small_stack("a struct one deeper", &deeper, "deeper");
    reads_on_a_small_stack("the longest chain by value", &longest, "deeper");
}

/** A pointer holds nothing, so a chain of them may be as long as a definition has structs. */
static void follows_a_chain_of_pointers(const char *name, const char *operation, const char *reference,
                                        const char *said) {
    built_text text = built_begin(BEGINNING "definition a 1\n");
    unsigned at;
    built_add(&text, "%s", operation);
    built_add(&text, "struct a a sized 2\n" OWN_STRUCT);
    for (at = 0; at + 2 < WEIVEL_STANDARD_CONTRACT_STRUCT_LIMIT; at++) {
        built_add(&text, "struct a s%u unsized 0\n  member detail text none - - -\n  member fix text none - - -\n"
                         "  member next %s s%u - -\n", at, reference, at + 1);
    }
    built_add(&text, "struct a s%u unsized 0\n  member number u32 none - - -\n", at);
    reads_on_a_small_stack(name, &text, said);
}

static void walks_every_struct_an_operation_reaches(void) {
    follows_a_chain_of_pointers("a chain an input points at",
                                "operation a go status\n" CONTEXT "  parameter first pointer input struct s0 - -\n",
                                "pointer struct", NULL);
    follows_a_chain_of_pointers("a chain a refusal points at",
                                "operation a go status\n" CONTEXT "  parameter first pointer refusal struct s0 - -\n",
                                "pointer struct", NULL);
    follows_a_chain_of_pointers("a chain a cancel would copy through",
                                "operation a go status\n" CONTEXT "operation a stop status\n" CONTEXT
                                "  parameter first pointer input struct s0 - -\n  cancels go\n",
                                "pointer struct", "deeper below");
}

/** A cancel copying one number that lies `depth` structs below the input of both operations. */
static built_text cancel_through(unsigned depth) {
    built_text text = built_begin(BEGINNING "definition a 2\noperation a go status\n" CONTEXT
                                  "  parameter first pointer input struct s0 - -\noperation a stop status\n" CONTEXT
                                  "  parameter first pointer input struct s0 - -\n  cancels go\n    copy");
    unsigned side;
    unsigned at;
    for (side = 0; side < 2; side++) {
        built_add(&text, " first");
        for (at = 1; at < depth; at++) {
            built_add(&text, ".next");
        }
        built_add(&text, ".number");
    }
    built_add(&text, "\nstruct a a sized 2\n" OWN_STRUCT);
    for (at = 0; at + 1 < depth; at++) {
        built_add(&text, "struct a s%u unsized 0\n  member next pointer struct s%u - -\n", at, at + 1);
    }
    built_add(&text, "struct a s%u unsized 0\n  member number u32 none - - -\n", at);
    return text;
}

static void copies_as_deep_as_a_cancel_may(void) {
    built_text deepest = cancel_through(WEIVEL_STANDARD_DESCRIPTION_CANCEL_DEPTH_LIMIT);
    built_text deeper = cancel_through(WEIVEL_STANDARD_DESCRIPTION_CANCEL_DEPTH_LIMIT + 1);
    reads_on_a_small_stack("the deepest cancel", &deepest, NULL);
    reads_on_a_small_stack("a cancel one deeper", &deeper, "deeper below");
}

/** Each struct holds the one before twice, so few lines come to a size no offset could hold. */
static void refuses_a_struct_past_the_largest(void) {
    built_text text = built_begin(BEGINNING "definition a 0\nstruct a a sized 2\n" OWN_STRUCT
                                  "struct a s0 unsized 0\n  member number u64 none - - -\n");
    unsigned at;
    for (at = 1; at < 25; at++) {
        built_add(&text, "struct a s%u unsized 0\n  member one struct none s%u - -\n  member two struct none s%u - -\n",
                  at, at - 1, at - 1);
    }
    reads_on_a_small_stack("a struct past 1 MiB", &text, "larger than 1 MiB");
}

/** What a text at its limits may take: far more than it needs, and far less than a walk for every operation did. */
#define LONGEST_SECONDS 5.0

/** 2900 operations, each lending a definition that stands behind 1000 structs, each pointing at the next. */
static built_text lends_behind_a_chain(int is_reversed) {
    built_text text = built_begin(BEGINNING "definition a 1\n");
    unsigned at;
    for (at = 0; at < 2900; at++) {
        built_add(&text, "operation a o%u status\n" CONTEXT
                         "  parameter first pointer input struct s0 - -\n  borrows\n", at);
    }
    for (at = 0; at < 1000; at++) {
        unsigned number = is_reversed ? 999 - at : at;
        built_add(&text, "struct a s%u unsized 0\n", number);
        if (number < 999) {
            built_add(&text, "  member next pointer struct s%u - -\n", number + 1);
        } else {
            built_add(&text, "  member lent definition none b - -\n");
        }
    }
    built_add(&text, "struct a a sized 2\n" OWN_STRUCT "definition b 1\noperation b go status\n" CONTEXT
                     "struct b b sized 2\n" OWN_STRUCT);
    return text;
}

static void reads_a_long_chain_quickly(void) {
    int is_reversed;
    for (is_reversed = 0; is_reversed < 2; is_reversed++) {
        built_text text = lends_behind_a_chain(is_reversed);
        clock_t begun = clock();
        double seconds;
        reads_on_a_small_stack("definitions behind a chain", &text, NULL);
        seconds = (double)(clock() - begun) / CLOCKS_PER_SEC;
        if (seconds > LONGEST_SECONDS) {
            fprintf(stderr, "definitions behind a chain: read in %.1f seconds\n", seconds);
            check_failures++;
        }
    }
}

/* Lines. */

#define LINES_BESIDE_ENTRIES 5u

static built_text entries_of(unsigned count) {
    built_text text = built_begin(BEGINNING "definition a 0\nstruct a a sized 2\n" OWN_STRUCT "enum a mode\n");
    unsigned at;
    for (at = 0; at < count; at++) {
        built_add(&text, "  entry E%u %u\n", at, at);
    }
    return text;
}

/** @implNote Compared pair by pair, the million entries would take hours, so the limit must come before them. */
static void bounds_the_lines_of_a_contract(void) {
    built_text most = entries_of(WEIVEL_STANDARD_CONTRACT_LINE_LIMIT - LINES_BESIDE_ENTRIES);
    built_text too_many = entries_of(WEIVEL_STANDARD_CONTRACT_LINE_LIMIT - LINES_BESIDE_ENTRIES + 1);
    built_text far_too_many = entries_of(1000000);
    reads_on_a_small_stack("the most lines", &most, NULL);
    reads_on_a_small_stack("one line more", &too_many, "too many lines");
    reads_on_a_small_stack("a million lines", &far_too_many, "too many lines");
}

/** Two definitions, the second nested in the first, that come to `lines` together. */
static built_text nested_lines_of(unsigned lines) {
    built_text text = built_begin(BEGINNING "definition a 0\noperation a go status\n" CONTEXT
                                  "  parameter next definition input none b - -\nstruct a a sized 2\n" OWN_STRUCT
                                  "enum a mode\n");
    unsigned at;
    for (at = 0; at < 8000; at++) {
        built_add(&text, "  entry E%u 1\n", at);
    }
    built_add(&text, "definition b 0\nstruct b b sized 2\n" OWN_STRUCT "enum b mode\n");
    for (at = 0; at < lines - 8000 - 13; at++) {
        built_add(&text, "  entry E%u 1\n", at);
    }
    return text;
}

static void counts_the_lines_of_nested_definitions(void) {
    built_text most = nested_lines_of(WEIVEL_STANDARD_CONTRACT_LINE_LIMIT);
    built_text too_many = nested_lines_of(WEIVEL_STANDARD_CONTRACT_LINE_LIMIT + 1);
    reads_on_a_small_stack("the most lines with a nested definition", &most, NULL);
    reads_on_a_small_stack("one more with a nested definition", &too_many, "too many lines");
}

int main(void) {
    holds_structs_by_value_as_deep_as_it_may();
    walks_every_struct_an_operation_reaches();
    copies_as_deep_as_a_cancel_may();
    refuses_a_struct_past_the_largest();
    reads_a_long_chain_quickly();
    bounds_the_lines_of_a_contract();
    counts_the_lines_of_nested_definitions();
    return check_summary("contracts_limits_test");
}
