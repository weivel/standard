#ifndef WEIVEL_STANDARD_CONTRACT_LINES_H
#define WEIVEL_STANDARD_CONTRACT_LINES_H

/**
 * @file
 * A text of contracts (`include/weivel/contracts.h`) taken apart into the lines that say something: the first line and
 * the last checked and left out, a marked line passed over with everything below it, and every other line known by its
 * first word, at that word's depth and with its number of columns. What may follow what is the reader's to judge.
 */

#include <stddef.h>
#include <stdint.h>

#include "weivel/standard.h"

#define CONTRACT_LINE_COLUMNS 8u

typedef enum contract_word {
    CONTRACT_WORD_CONTRACT,
    CONTRACT_WORD_ANSWERED_BY,
    CONTRACT_WORD_PROVIDED_BY_PLUGINS,
    CONTRACT_WORD_MADE_AT_RUN_TIME,
    CONTRACT_WORD_DEFINITION,
    CONTRACT_WORD_OF,
    CONTRACT_WORD_OPERATION,
    CONTRACT_WORD_PARAMETER,
    CONTRACT_WORD_BORROWS,
    CONTRACT_WORD_BLOCKS,
    CONTRACT_WORD_CANCELS,
    CONTRACT_WORD_COPY,
    CONTRACT_WORD_STRUCT,
    CONTRACT_WORD_MEMBER,
    CONTRACT_WORD_ENUM,
    CONTRACT_WORD_ENTRY
} contract_word;

/** One line: its number in the text, from 1, and its columns, the first the word itself. */
typedef struct contract_line {
    size_t number;
    contract_word word;
    unsigned depth;
    const char *columns[CONTRACT_LINE_COLUMNS];
} contract_line;

/** A text being read. `bytes` is its own copy, which every column points into; `status` is OK until a fault. */
typedef struct contract_text {
    char *bytes;
    contract_line *lines;
    size_t line_count;
    weivel_standard_refusal *refusal;
    weivel_status status;
} contract_text;

/** Takes the text apart into an empty `text`; 0 at the first fault, `status` and the refusal saying which. */
int contract_text_split(contract_text *text, const char *given, size_t length);

/** Frees the lines and the copy, unless `bytes` was taken and set to NULL. */
void contract_text_release(contract_text *text);

/**
 * Refuses the line numbered `line`: `what` completes "line 12 ..." and, as `fix`, may hold one %s for `word`. Always 0.
 */
int contract_text_refuse(contract_text *text, uint32_t code, size_t line, const char *what, const char *word,
                         const char *fix);

/** Notes that memory ran out. Always 0. */
int contract_text_out_of_memory(contract_text *text);

/** Reads a whole number up to 4294967295 written without a sign or a leading zero; 0 for anything else. */
int contract_number(const char *written, uint32_t *number);

#endif
