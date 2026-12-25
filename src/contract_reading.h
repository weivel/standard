#ifndef WEIVEL_STANDARD_CONTRACT_READING_H
#define WEIVEL_STANDARD_CONTRACT_READING_H

/**
 * @file
 * A text of contracts while its lines are read in order, shared by the reader of one definition
 * (`contract_definitions.c`) and of the whole (`contracts_read.c`).
 */

#include <stddef.h>
#include <stdint.h>

#include "contract_lines.h"
#include "contract_nesting.h"

/** `at` is the next line to read, and `take` hands out what the descriptions are made of. */
typedef struct contract_reading {
    contract_text text;
    size_t at;
    contract_take take;
    void *context;
} contract_reading;

/** The next line, or NULL past the last. */
const contract_line *contract_next_line(const contract_reading *state);

/** The next line when it begins with `word`, taken; NULL and left there when it begins with another. */
const contract_line *contract_take_line(contract_reading *state, contract_word word);

/** Room for `count` items, NULL for none; 0 when memory ran out. */
int contract_take_items(contract_reading *state, size_t count, size_t size, void **items);

/* Each refusal answers 0. The texts are as contract_text_refuse takes them. */
int contract_refuse_line(contract_reading *state, const contract_line *line, const char *what, const char *word,
                         const char *fix);
int contract_refuse_twice(contract_reading *state, const contract_line *line, const char *name);

/** Refuses the next line for standing where the form has no place for it, or the text for ending there. */
int contract_refuse_misplaced(contract_reading *state);

int contract_read_name(contract_reading *state, const contract_line *line, size_t column, const char **name);
int contract_read_id(contract_reading *state, const contract_line *line, const char **id);
int contract_read_revision(contract_reading *state, const contract_line *line, uint32_t *revision);

/**
 * Reads the whole definition the next line begins, its `definitions` and its layout left out: a struct's `first_shape`
 * is the number of members the text counts into it.
 */
int contract_read_definition(contract_reading *state, contract_definition *definition, int is_nested);

#endif
