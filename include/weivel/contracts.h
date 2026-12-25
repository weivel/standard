#ifndef WEIVEL_STANDARD_CONTRACTS_H
#define WEIVEL_STANDARD_CONTRACTS_H

/**
 * @file
 * The text a library carries its contracts in, and the reader that makes each into the description every binding reads
 * (`weivel/description.h`). The text belongs to no language: a library written in any language that compiles to machine
 * code stores it as it stands and answers it from one exported function, `const char *f(void)`, which `library.json`
 * names in `describedBy`. It names members and kinds and holds no offset and no size, since the reader computes those
 * by the rules of the platform it runs on, the one the library runs on too.
 *
 * The form, one item a line, columns parted by one space, each level indented by two:
 *
 *     weivel-contracts 1
 *     contract <id> <revision>
 *       answered-by <function> | provided-by-plugins | made-at-run-time
 *     definition <definition> <operations in its first shape>
 *       of <id> <revision>
 *     operation <definition> <name> status|nothing
 *       parameter <name> <kind> <role> <element> <type> <count> <release>
 *       borrows
 *       blocks
 *       cancels <operation>
 *         copy <to> <from>
 *     struct <definition> <name> sized|unsized <members in its first shape>
 *       member <name> <kind> <element> <type> <count> <release>
 *     enum <definition> <name>
 *       entry <name> <number>
 *     end <number of lines before this one>
 *
 * - Lines. UTF-8, each line ended by LF or CRLF, the last one's line end left out or not. An empty line, a control
 *   character, a byte order mark and anything after the last line are refused.
 * - Names. Every name is letters, digits and underscores with no digit first, a path of a `copy` several of them
 *   joined by dots, an id lowercase words joined by single hyphens or dots. `-` stands for a name that is none, `none`
 *   for no element. A kind is written as `weivel/description.h` names it, in lowercase, a hyphen for an underscore. A
 *   number is decimal, up to 4294967295, without a sign or a leading zero.
 * - Order. Contracts stand in any order. In one: its one line of fact, its definition, then every definition nested in
 *   it, each once, in the order a walk from the first reaches them, a nested one's own before the next. In a
 *   definition: its operations, its structs, its enums, each kind in the order that counts for the layout and for what
 *   crosses to another process; below an operation its parameters, `borrows`, `blocks`, then `cancels`. Another order
 *   is refused, as is anything given twice.
 * - Nested definitions. Which ones a definition nests is no line of its own: they are the ones its `definition` members
 *   and parameters name, in the order reached from the members of its own struct first and then its operations'
 *   parameters, first to last, a struct's members taken where the struct is first reached. `of` says which contract a
 *   nested one was copied from and at which revision, and a nested one without it is no contract and has the revision
 *   0.
 * - First shapes. `sized` is a struct that begins with its `size`, a U32, and only it may grow: its number is how many
 *   members its first shape holds. A definition's first shape ends at the last of its counted operations, or, when that
 *   number is 0, at the last counted member of its struct. An `unsized` struct says 0.
 *
 * How it grows, for good:
 *
 * 1. A line whose first word is `?` may be passed over, with every line below it that is indented further. It says what
 *    an older reader can do without, never what changes a layout or a call: the word after the `?` is none this form
 *    knows, and one that is, is refused.
 * 2. A line never gains or loses a column; a new fact is a new line.
 * 3. Any other word, kind or column a reader does not know is refused, with the line's number.
 * 4. The number in the first line rises only when an older reader would read something wrongly, and a newer number is
 *    refused.
 * 5. Form 1 stays readable.
 * 6. The last line counts the lines before it, so a text that was cut off is refused.
 */

#include <stddef.h>
#include <stdint.h>

#include "weivel/core.h"
#include "weivel/description.h"
#include "weivel/library.h"
#include "weivel/standard.h"
#include "weivel/standard_api.h"

/* The limits below may rise and never fall. */

/** How many contracts one text may hold. */
#define WEIVEL_STANDARD_CONTRACT_LIMIT 1024u

/** How many structs one definition of a text may hold. */
#define WEIVEL_STANDARD_CONTRACT_STRUCT_LIMIT 1024u

/** How deep structs of a text may hold each other by value, the outermost counted. */
#define WEIVEL_STANDARD_CONTRACT_HELD_LIMIT 32u

/** How many lines one contract may come to, a definition nested in several of its definitions counted in each. */
#define WEIVEL_STANDARD_CONTRACT_LINE_LIMIT 16384u

/** Where a contract's function table comes from. 0 is nowhere. The numbers are append-only. */
typedef enum weivel_standard_contract_table {
    WEIVEL_STANDARD_CONTRACT_NO_TABLE = 0,
    /** An exported function of the library answers it, `const void *f(void)`, the one `answered_by` of the contract names. */
    WEIVEL_STANDARD_CONTRACT_ANSWERED = 1,
    /** The library has none: it publishes the contract for plugins to implement. */
    WEIVEL_STANDARD_CONTRACT_PROVIDED_BY_PLUGINS = 2,
    /**
     * One is made for each plugin while a host runs, by this library or by another, and handed out beside its
     * description; the declaration lists it under `madeAtRunTime`, which a host compares and offers to nobody.
     */
    WEIVEL_STANDARD_CONTRACT_MADE_AT_RUN_TIME = 3
} weivel_standard_contract_table;

/** One contract of a set. Everything it points at lives as long as the set. It carries no size and never grows. */
typedef struct weivel_standard_contract {
    const char *id;
    /** From 1; its `description` says the same. */
    uint32_t revision;
    /** A weivel_standard_contract_table. */
    uint32_t table;
    /** The exported function answering the table of an ANSWERED contract, NULL for any other. */
    const char *answered_by;
    /** Laid out for this platform and passed by weivel_standard_description_check. */
    const weivel_standard_description *description;
} weivel_standard_contract;

/**
 * The contracts of one text, counted: whoever read or kept it releases it once, and it is freed with the last release,
 * so a table bound through one of its descriptions keeps the set for as long as it is called. Any thread may keep, look
 * into and release one it holds.
 */
typedef struct weivel_standard_contracts weivel_standard_contracts;

/**
 * Reads a text of contracts, each checked and laid out. It copies what it keeps, so the text may go once it returns.
 *
 * @param text the text; a NUL inside `length` is refused as any control character is. Required.
 * @param length its bytes, without the NUL a library ends it with.
 * @param contracts answers the set, held once by the caller, on WEIVEL_STATUS_OK, and NULL on every other answer.
 * Required.
 * @param refusal the caller's empty refusal, or NULL for none; filled on REFUSED and MALFORMED. A fault of the text has
 * the `path` "line 12" and a `detail` that begins with it; a contract the check refuses has the check's own `path` and
 * code, and a `detail` that begins with the contract's id.
 * @return OK; REFUSED for a fault in the text; MALFORMED for a NULL text or contracts, and for a refusal below its
 * first shape or still holding one, which is left as it was; OUT_OF_MEMORY, with nothing allocated.
 */
WEIVEL_STANDARD_API weivel_status weivel_standard_read_contracts(const char *text, size_t length,
                                                                 weivel_standard_contracts **contracts,
                                                                 weivel_standard_refusal *refusal);

/** The contract `id` names, or NULL when the set holds none, and for a NULL set or id. */
WEIVEL_STANDARD_API const weivel_standard_contract *
weivel_standard_contract_named(const weivel_standard_contracts *contracts, const char *id);

/** Every contract in the order of the text, `*count` of them; NULL and 0 for a NULL set. `count` is required. */
WEIVEL_STANDARD_API const weivel_standard_contract *
weivel_standard_contracts_all(const weivel_standard_contracts *contracts, size_t *count);

/** Holds the set once more; a no-op for NULL. */
WEIVEL_STANDARD_API void weivel_standard_contracts_keep(weivel_standard_contracts *contracts);

/** Lets go of the set once, and frees it with the last; a no-op for NULL. */
WEIVEL_STANDARD_API void weivel_standard_contracts_release(weivel_standard_contracts *contracts);

/*
 * What a host holds a library to while it loads it. A host opens the library, calls the function `describedBy` names,
 * reads its text, asks weivel_standard_library_check, then calls the function each answered contract names and asks
 * weivel_standard_library_check_tables. A symbol the library does not export is the host's to refuse. A library is
 * refused whole for whatever these refuse: none of its services is offered.
 */

/**
 * Whether a declaration and the library's text say the same: every service without functions, every contract published
 * for plugins and every one made at run time stands in the text, its table coming from where that list says, at the
 * same revision, and the text holds no other. An id the declaration lists as a service of bytes functions is not listed
 * as a contract. Of several faults the first is answered, looked for in the order of `services`, `contracts` and
 * `madeAtRunTime`, in each entry the id, then the table, then the revision, and last in the order of the text.
 *
 * @param library the declaration. Required.
 * @param contracts the contracts of its text; NULL for a declaration that names none, and required otherwise.
 * @param refusal the caller's empty refusal, or NULL for none; filled on REFUSED and MALFORMED. Its `path` is the entry's
 * `id`, `capability` or `revision`, as `madeAtRunTime[0].id`, and `describedBy` for a contract only the text holds.
 * @return OK; REFUSED where the two differ; MALFORMED for a declaration that is NULL or below its first shape, for
 * missing contracts, and for a refusal below its first shape or still holding one; OUT_OF_MEMORY.
 */
WEIVEL_STANDARD_API weivel_status weivel_standard_library_check(const weivel_standard_library *library,
                                                                const weivel_standard_contracts *contracts,
                                                                weivel_standard_refusal *refusal);

/**
 * Whether each table a library answered is the one its text describes, as far as a finished library shows: it is there,
 * its `size` is the one the text comes to on this platform, and no other service has it too. Two tables of one size in
 * each other's place are not found. It does not rely on weivel_standard_library_check, and answers the first fault in the
 * order of the services.
 *
 * The size must be exactly the text's because the table and the text are of one build. That holds for a library's own
 * table alone: one a plugin hands in, or one made at run time, may be of an earlier or a later build and is judged by
 * its first shape.
 *
 * @param tables for each of the declaration's services, in their order, what the function its contract names answered; the
 * entry of a service of bytes functions is not read. Required unless there is no service.
 * @param table_count how many entries `tables` has, which must be the declaration's `service_count`.
 * @param refusal as for weivel_standard_library_check; its `path` is the service, as `services[1]`, the later of two that
 * share a table.
 * @return as weivel_standard_library_check answers, a service the text does not hold being REFUSED too, and MALFORMED for
 * missing tables or another number of them.
 */
WEIVEL_STANDARD_API weivel_status weivel_standard_library_check_tables(const weivel_standard_library *library,
                                                                       const weivel_standard_contracts *contracts,
                                                                       const void *const *tables, size_t table_count,
                                                                       weivel_standard_refusal *refusal);

#endif
