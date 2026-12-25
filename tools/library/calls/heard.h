#ifndef WEIVEL_CALLS_HEARD_H
#define WEIVEL_CALLS_HEARD_H

/**
 * @file
 * A table a line hands in: `[{"<operation>": {<arguments>}, "answers": "<status>"}, ...]`, the calls it must hear in
 * their order. `answers` is `ok` when it is left out. The table lives until the run ends, so a call that comes too late
 * is told and does not crash.
 */

#include "given.h"
#include "weivel/closures.h"

typedef struct heard_table heard_table;

/** Makes the table a caller of the age has, at `place`; 0 with `why`. */
int heard_table_make(giving *state, const weivel_standard_description *description, const weivel_json_value *calls,
                     const char *path, void *place);

/** Ends the call the table was handed to, and puts what it heard otherwise than expected into `told`. */
void heard_tables_end_call(heard_table *tables, written_text *told);

/** Puts what tables heard after their call into `told`, frees them, and answers whether there was anything. */
int heard_tables_release(heard_table *tables, written_text *told);

#endif
