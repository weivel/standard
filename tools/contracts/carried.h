#ifndef WEIVEL_CONTRACTS_CARRIED_H
#define WEIVEL_CONTRACTS_CARRIED_H

/**
 * @file
 * A built library as a host meets it: its declaration, the opened module, and the text it carries with the contracts read
 * from it. Each function answers 1, or 0 with `why` saying what is wrong and what to do, or `failed` when memory ran out.
 */

#include "weivel/contracts.h"
#include "weivel/library.h"

#include "written.h"

/** `text` is the module's own; `contracts` and it are NULL for a declaration without a `describedBy`. */
typedef struct carried_library {
    weivel_standard_library declaration;
    void *module;
    const char *text;
    weivel_standard_contracts *contracts;
} carried_library;

/** Reads the declaration at `path` into the empty `declaration`. */
int carried_read_declaration(const char *path, weivel_standard_library *declaration, written_text *why);

/** Reads a text of contracts at `path`, a file of an author's repository. */
int carried_read_file(const char *path, weivel_standard_contracts **contracts, written_text *why);

/**
 * Opens the library at `library`, whose declaration is at `declaration`, and reads the text it carries. Release it with
 * carried_close whatever this answers.
 */
int carried_open(const char *declaration, const char *library, carried_library *carried, written_text *why);

/** 1 for OK; 0 for any other, `why` failed when memory ran out and saying the refusal otherwise. Releases the refusal. */
int say_refusal(weivel_status status, weivel_standard_refusal *refusal, written_text *why);

/** Whether the declaration and the text name the same contracts at the same revisions, each in the list it belongs in. */
int carried_agrees(const carried_library *carried, written_text *why);

void carried_close(carried_library *carried);

#endif
