#ifndef WEIVEL_CALLS_COVERED_H
#define WEIVEL_CALLS_COVERED_H

/**
 * @file
 * The tables a file of calls is about, and which of their operations and answers it has put to the test.
 */

#include <stdio.h>

#include "field.h"
#include "weivel/calls.h"
#include "weivel/contracts.h"
#include "weivel/json.h"
#include "written.h"

/** What is known of one operation once the file has run. */
typedef struct covered_operation {
    int is_called;
    int is_compared;
    /** Whether an `uncalled` line names it. */
    int is_excused;
    /** Whether a line calls it that a caller of the age asked for cannot make. */
    int is_skipped;
} covered_operation;

typedef struct compared_path {
    struct compared_path *next;
    size_t operation;
    const char *path;
} compared_path;

/** A contract the library answers a table of, or a table one of its operations answered. */
typedef struct covered_table {
    struct covered_table *next;
    const weivel_standard_description *description;
    /** The contract's id, or the definition's name. */
    const char *name;
    /** NULL for a table that is answered, whose place is known once it is. */
    const void *definition;
    weivel_standard_calls *calls;
    covered_operation *operations;
    compared_path *compared;
} covered_table;

/** The table of `description`, added when it is new; NULL when memory ran out. */
covered_table *covered_add(arena *from, covered_table **tables, const weivel_standard_description *description,
                           const char *name, const void *definition);

covered_table *covered_named(covered_table *tables, const char *name);

/** Whether a caller of the age knows the operation. */
int covered_is_known(const covered_table *table, size_t operation, caller_age age);

/** Notes which of an operation's answers a line compares, and with which members. */
void covered_note(arena *from, covered_table *table, size_t operation, const field_list *answers,
                  const weivel_json_value *compared);

/** Puts into `faults` what the file left out, a line each, and prints what an author should know of the rest. */
void covered_finish(const covered_table *tables, caller_age age, written_text *faults, FILE *out);

/** Whether any struct or table has members or operations an older caller does not know. */
int covered_has_grown(const covered_table *tables);

void covered_release(covered_table *tables);

#endif
