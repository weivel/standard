#include "check.h"
#include "record.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

/** A definition of three operations, its first shape ending at the first. */
#define ONE "definition probe 1\noperation probe first status\n  parameter context context input none - - -\n"
#define TWO "operation probe second status\n  parameter context context input none - - -\n  parameter count u32" \
            " input none - - -\n"
#define THREE "operation probe third status\n  parameter context context input none - - -\n"
#define NOTE "struct probe note sized 2\n  member size u32 none - - -\n  member text text none - - -\n"
#define NOTE_GROWN NOTE "  member token u64 none - - -\n"
#define PAIR "struct probe pair unsized 0\n  member key text none - - -\n"
#define ENUM "enum probe volume\n  entry QUIET 1\n  entry LOUD 2\n"
#define TAKES(kind, element) \
    "operation probe takes status\n  parameter notes " kind " input " element " note - -\n"
#define HOLDER(kind, element) \
    "struct probe holder sized 1\n  member size u32 none - - -\n  member note " kind " " element " note - -\n"

typedef struct compared_case {
    const char *name;
    const char *recorded;
    const char *current;
    record_verdict verdict;
    /** What the reason holds, NULL when nothing is refused. */
    const char *why;
} compared_case;

static const compared_case COMPARED[] = {
    {"nothing changed", "contract a 1\n" ONE NOTE ENUM, "contract a 1\n" ONE NOTE ENUM, RECORD_SAME, NULL},
    {"the record in the other line ending", "contract a 1\r\ndefinition probe 1\r\n", "contract a 1\ndefinition"
     " probe 1\n",
     RECORD_SAME, NULL},
    {"an operation appended under the next revision", "contract a 1\n" ONE NOTE, "contract a 2\n" ONE TWO NOTE,
     RECORD_GROWN, NULL},
    {"an operation appended under the same revision", "contract a 1\n" ONE, "contract a 1\n" ONE TWO, RECORD_BREAKS,
     "raise `@revision` in its header and `revision` in the declaration to 2"},
    {"a revision that went back", "contract a 2\n" ONE, "contract a 1\n" ONE, RECORD_BREAKS, "says revision 1"},
    {"a revision raised alone", "contract a 1\n" ONE, "contract a 2\n" ONE, RECORD_GROWN, NULL},
    {"an operation gone", "contract a 1\n" ONE TWO, "contract a 2\n" ONE, RECORD_BREAKS,
     "the operation `second` is gone"},
    {"an operation added before another", "contract a 1\n" ONE TWO, "contract a 2\n" ONE THREE TWO, RECORD_BREAKS,
     "the operation `second` moved"},
    {"an operation taking something else", "contract a 1\n" ONE TWO,
     "contract a 2\n" ONE "operation probe second status\n  parameter context context input none - - -\n"
     "  parameter count u64 input none - - -\n", RECORD_BREAKS, "`second` takes or answers something else"},
    {"an operation taking one more", "contract a 1\n" ONE,
     "contract a 2\ndefinition probe 1\noperation probe first status\n  parameter context context input none - - -\n"
     "  parameter count u32 input none - - -\n", RECORD_BREAKS, "`first` takes or answers something else"},
    {"an operation that lends now", "contract a 1\n" ONE, "contract a 2\n" ONE "  borrows\n", RECORD_BREAKS,
     "`first` takes or answers something else"},
    {"an operation that blocks now", "contract a 1\n" ONE, "contract a 2\n" ONE "  blocks\n", RECORD_GROWN, NULL},
    {"another first shape of the definition", "contract a 1\n" ONE, "contract a 2\ndefinition probe 2\n"
     "operation probe first status\n  parameter context context input none - - -\n", RECORD_BREAKS,
     "the definition `probe` has another first shape"},
    {"a struct that grew", "contract a 1\n" ONE NOTE, "contract a 2\n" ONE NOTE_GROWN, RECORD_GROWN, NULL},
    {"a member put before another", "contract a 1\n" ONE NOTE,
     "contract a 2\n" ONE "struct probe note sized 2\n  member size u32 none - - -\n  member token u64 none - - -\n"
     "  member text text none - - -\n", RECORD_BREAKS, "the struct `note` has a member that is gone, moved"},
    {"another first shape of a struct", "contract a 1\n" ONE NOTE,
     "contract a 2\n" ONE "struct probe note sized 1\n  member size u32 none - - -\n  member text text none - - -\n",
     RECORD_BREAKS, "the struct `note` has another first shape"},
    {"a struct without a size that grew", "contract a 1\n" ONE PAIR,
     "contract a 2\n" ONE PAIR "  member value text none - - -\n", RECORD_BREAKS, "carries no `size`"},
    {"a struct held by value that grew", "contract a 1\n" ONE NOTE HOLDER("struct", "none"),
     "contract a 2\n" ONE NOTE_GROWN HOLDER("struct", "none"), RECORD_BREAKS, "held by value or in an array"},
    {"a struct in an array that grew", "contract a 1\n" ONE NOTE HOLDER("array", "struct"),
     "contract a 2\n" ONE NOTE_GROWN HOLDER("array", "struct"), RECORD_BREAKS, "held by value or in an array"},
    {"a struct in an array an operation takes that grew", "contract a 1\n" ONE TAKES("array", "struct") NOTE,
     "contract a 2\n" ONE TAKES("array", "struct") NOTE_GROWN, RECORD_BREAKS, "held by value or in an array"},
    {"a struct an operation takes behind a pointer that grew", "contract a 1\n" ONE TAKES("pointer", "struct") NOTE,
     "contract a 2\n" ONE TAKES("pointer", "struct") NOTE_GROWN, RECORD_GROWN, NULL},
    {"an empty record", "", "contract a 1\n" ONE, RECORD_UNREADABLE, "the record is damaged"},
    {"a record whose first line is damaged", "ontract a 1\n" ONE TWO, "contract a 1\n" ONE, RECORD_UNREADABLE,
     "the record is damaged"},
    {"a record whose contract lost its revision", "contract a\n" ONE TWO, "contract a 1\n" ONE, RECORD_UNREADABLE,
     "the record is damaged"},
    {"a record with a line of no kind", "contract a 1\n" ONE "  paramter\n", "contract a 1\n" ONE, RECORD_UNREADABLE,
     "the record is damaged"},
    {"a struct behind a pointer that grew", "contract a 1\n" ONE NOTE HOLDER("pointer", "struct"),
     "contract a 2\n" ONE NOTE_GROWN HOLDER("pointer", "struct"), RECORD_GROWN, NULL},
    {"an enum with an entry more", "contract a 1\n" ONE ENUM, "contract a 2\n" ONE ENUM "  entry SHOUT 3\n",
     RECORD_GROWN, NULL},
    {"an enum entry numbered otherwise", "contract a 1\n" ONE ENUM,
     "contract a 2\n" ONE "enum probe volume\n  entry QUIET 1\n  entry LOUD 3\n", RECORD_BREAKS,
     "the enum `volume` has an entry that is gone or numbered otherwise"},
    {"a contract beside the first", "contract a 1\n" ONE, "contract a 1\n" ONE "contract b"
     " 1\n" ONE, RECORD_GROWN, NULL},
    {"a contract no longer offered", "contract a 1\n" ONE "contract b 1\n" ONE, "contract a 1\n" ONE, RECORD_BREAKS,
     "b was recorded and the library offers it no more"},
    {"a break in the second contract", "contract a 1\n" ONE "contract b.2 4\n" ONE TWO,
     "contract a 1\n" ONE "contract b.2 5\n" ONE, RECORD_BREAKS, "publish the change as b.3"},
    {"a break in a contract of no number", "contract a 1\n" ONE TWO, "contract a 2\n" ONE, RECORD_BREAKS,
     "publish the change as a.2"},
    {"a bytes function added", "contract a 1\nfunction one bytes 0\n",
     "contract a 2\nfunction other bytes 0\nfunction one bytes 0\n", RECORD_GROWN, NULL},
    {"a bytes function reading other facts", "contract a 1\nfunction one bytes 0\n",
     "contract a 2\nfunction one bytes 2\n", RECORD_BREAKS, "the function `one` is of another kind or reads other"
     " facts"},
};

static const weivel_standard_description *describes_nothing(void *context, const char *symbol) {
    (void)context;
    (void)symbol;
    return NULL;
}

static void check_reason(const char *name, const record_text *why, const char *wanted) {
    const char *reason = why->bytes == NULL ? "" : why->bytes;
    if (wanted == NULL ? reason[0] != '\0' : strstr(reason, wanted) == NULL) {
        fprintf(stderr, "%s: the reason is \"%s\", wanted \"%s\"\n", name, reason, wanted == NULL ? "" : wanted);
        check_failures++;
    }
}

static void compares(const compared_case *item) {
    static const weivel_standard_library NO_LIBRARY = WEIVEL_INIT(weivel_standard_library);
    record_source source = {&NO_LIBRARY, describes_nothing, NULL};
    record_text why = {NULL, 0, 0, 0};
    record_verdict verdict = record_compare(&source, item->recorded, item->current, &why);
    if (verdict != item->verdict) {
        fprintf(stderr, "%s: verdict %d, wanted %d\n", item->name, (int)verdict, (int)item->verdict);
        check_failures++;
    }
    check_reason(item->name, &why, item->why);
    record_text_release(&why);
}

/** Before `later`, four bytes of padding ended this struct where a pointer is eight bytes, and none where it is four. */
typedef struct padded_note {
    uint32_t size;
    const char *text;
    uint32_t flag;
    uint32_t later;
} padded_note;

#if UINTPTR_MAX > UINT32_MAX
#define PADS_NOTE 1
#else
#define PADS_NOTE 0
#endif

static weivel_status first(void *context, const padded_note *note) {
    (void)context;
    (void)note;
    return WEIVEL_STATUS_OK;
}

typedef struct padded_probe {
    uint32_t size;
    void *context;
    weivel_status (*first)(void *context, const padded_note *note);
} padded_probe;

static const weivel_standard_described_member NOTE_MEMBERS[] = {
    {"size", offsetof(padded_note, size), sizeof(uint32_t), WEIVEL_STANDARD_DESCRIBED_U32, 0, NULL, NULL, NULL},
    {"text", offsetof(padded_note, text), sizeof(char *), WEIVEL_STANDARD_DESCRIBED_TEXT, 0, NULL, NULL, NULL},
    {"flag", offsetof(padded_note, flag), sizeof(uint32_t), WEIVEL_STANDARD_DESCRIBED_U32, 0, NULL, NULL, NULL},
    {"later", offsetof(padded_note, later), sizeof(uint32_t), WEIVEL_STANDARD_DESCRIBED_U32, 0, NULL, NULL, NULL}};
static const weivel_standard_described_member PROBE_MEMBERS[] = {
    {"size", offsetof(padded_probe, size), sizeof(uint32_t), WEIVEL_STANDARD_DESCRIBED_U32, 0, NULL, NULL, NULL},
    {"context", offsetof(padded_probe, context), sizeof(void *), WEIVEL_STANDARD_DESCRIBED_CONTEXT, 0, NULL, NULL,
     NULL}};
static const weivel_standard_described_type TYPES[] = {
    {"probe", sizeof(padded_probe), sizeof(padded_probe), PROBE_MEMBERS, 2},
    {"note", sizeof(padded_note), offsetof(padded_note, text) + sizeof(char *), NOTE_MEMBERS, 4}};
static const weivel_standard_described_parameter PARAMETERS[] = {
    {"context", WEIVEL_STANDARD_DESCRIBED_CONTEXT, WEIVEL_STANDARD_DESCRIBED_INPUT, 0, NULL, NULL, NULL},
    {"note", WEIVEL_STANDARD_DESCRIBED_POINTER, WEIVEL_STANDARD_DESCRIBED_INPUT, WEIVEL_STANDARD_DESCRIBED_STRUCT,
     "note", NULL, NULL}};
static const weivel_standard_described_operation OPERATIONS[] = {
    {"first", offsetof(padded_probe, first), WEIVEL_STANDARD_DESCRIBED_STATUS, PARAMETERS, 2}};
static const weivel_standard_description PADDED = {.size = (uint32_t)sizeof(weivel_standard_description),
                                                   .definition = "probe",
                                                   .types = TYPES,
                                                   .type_count = 2,
                                                   .operations = OPERATIONS,
                                                   .operation_count = 1,
                                                   .revision = 2};

static const weivel_standard_description *describes_padded(void *context, const char *symbol) {
    return strcmp(symbol, "padded_description") == 0 ? (const weivel_standard_description *)context : NULL;
}

static weivel_standard_library publishing(const weivel_standard_library_contract *contract) {
    weivel_standard_library library = WEIVEL_INIT(weivel_standard_library);
    library.contracts = contract;
    library.contract_count = 1;
    return library;
}

static const char *const PADDED_RECORD =
    "contract a 2\ndefinition probe 1\noperation probe first status\n  parameter context context input none - - -\n"
    "  parameter note pointer input struct note - -\nstruct probe probe sized 2\n  member size u32 none - - -\n"
    "  member context context none - - -\nstruct probe note sized 2\n  member size u32 none - - -\n"
    "  member text text none - - -\n  member flag u32 none - - -\n  member later u32 none - - -\n";

static void renders_a_description(void) {
    weivel_standard_library_contract contract = {"a", "padded_description", 2};
    weivel_standard_library library = publishing(&contract);
    record_source source = {&library, describes_padded, (void *)&PADDED};
    record_text text = {NULL, 0, 0, 0};
    record_text why = {NULL, 0, 0, 0};
    CHECK(record_render(&source, &text, &why) == RECORD_SAME);
    check_text(text.bytes, PADDED_RECORD, "the record of a description");
    record_text_release(&text);
    contract.revision = 1;
    CHECK(record_render(&source, &text, &why) == RECORD_UNREADABLE);
    check_reason("another revision than the header's", &why, "is declared at revision 1 and its header says 2");
    record_text_release(&text);
    record_text_release(&why);
    contract.description = "misspelt";
    CHECK(record_render(&source, &text, &why) == RECORD_UNREADABLE);
    check_reason("a symbol the library lacks", &why, "exports no `misspelt`");
    record_text_release(&text);
    record_text_release(&why);
}

/** What lies past the `size` of a description built before those fields were added is not the description's. */
static void reads_nothing_past_the_size_of_a_description(void) {
    weivel_standard_library_contract contract = {"a", "padded_description", 0};
    weivel_standard_library library = publishing(&contract);
    weivel_standard_description shorter = PADDED;
    record_source source = {&library, describes_padded, &shorter};
    record_text text = {NULL, 0, 0, 0};
    record_text why = {NULL, 0, 0, 0};
    shorter.size = (uint32_t)offsetof(weivel_standard_description, blocking);
    shorter.blocking_count = SIZE_MAX;
    shorter.definition_count = SIZE_MAX;
    shorter.borrowing_count = SIZE_MAX;
    shorter.cancel_count = SIZE_MAX;
    CHECK(record_render(&source, &text, &why) == RECORD_SAME);
    check_reason("a description of an earlier shape", &why, NULL);
    record_text_release(&text);
    record_text_release(&why);
}

/** Growing `note` by `later` alone puts it where `sizeof` ended before on a 64-bit platform. */
static void refuses_a_struct_grown_into_its_padding(void) {
    static const char *const LAST = "  member later u32 none - - -\n";
    weivel_standard_library_contract contract = {"a", "padded_description", 2};
    weivel_standard_library library = publishing(&contract);
    record_source source = {&library, describes_padded, (void *)&PADDED};
    record_text recorded = {NULL, 0, 0, 0};
    record_text why = {NULL, 0, 0, 0};
    record_verdict verdict;
    record_put(&recorded, "contract a 1%.*s",
               (int)(strlen(PADDED_RECORD) - strlen("contract a 2") - strlen(LAST)),
               PADDED_RECORD + strlen("contract a 2"));
    verdict = record_compare(&source, recorded.bytes, PADDED_RECORD, &why);
    CHECK(verdict == (PADS_NOTE ? RECORD_BREAKS : RECORD_GROWN));
    check_reason("a struct grown into its padding", &why, PADS_NOTE ? "the struct `note` grew into the padding" : NULL);
    record_text_release(&recorded);
    record_text_release(&why);
}

int main(void) {
    padded_probe probe = {(uint32_t)sizeof(padded_probe), NULL, first};
    size_t at;
    CHECK(probe.first(NULL, NULL) == WEIVEL_STATUS_OK);
    for (at = 0; at < sizeof COMPARED / sizeof COMPARED[0]; at++) {
        compares(&COMPARED[at]);
    }
    renders_a_description();
    reads_nothing_past_the_size_of_a_description();
    refuses_a_struct_grown_into_its_padding();
    return check_summary("record_test");
}
