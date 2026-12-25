#ifndef WEIVEL_CALLS_PREPARED_H
#define WEIVEL_CALLS_PREPARED_H

/**
 * @file
 * Every line of a calls file made ready before the first call, so a fault of the file is told while nothing has run.
 */

#include "covered.h"
#include "frame.h"
#include "heard.h"
#include "lines.h"
#include "weivel/contracts.h"

typedef struct prepared_call {
    struct prepared_call *next;
    const call_line *line;
    covered_table *table;
    /** The kept name whose table is called, or NULL for the contract's own. */
    const kept_name *through;
    size_t operation;
    call_frame given;
    call_frame expected;
    name_use *uses;
    heard_table *tables;
    int is_skipped;
} prepared_call;

typedef struct prepared_file {
    prepared_call *calls;
    covered_table *tables;
    kept_name *names;
} prepared_file;

/** What answers a contract's table. */
typedef const void *(*prepared_table)(void *context, const weivel_standard_contract *contract);

typedef struct prepared_source {
    const weivel_standard_contracts *contracts;
    prepared_table table;
    void *context;
} prepared_source;

/** Prepares the lines for a caller of the age into the empty `file`, which holds all it made even when it answers 0. */
int prepare_calls(const prepared_source *source, const call_lines *lines, caller_age age, arena *from,
                  prepared_file *file, written_text *why);

#endif
