#ifndef WEIVEL_STANDARD_CONTRACT_WORDS_H
#define WEIVEL_STANDARD_CONTRACT_WORDS_H

/**
 * @file
 * The words a contract is written with (`include/weivel/contracts.h`) for the kinds, roles and returns of
 * `include/weivel/description.h`, each list indexed by the number it stands for.
 */

#include <stddef.h>
#include <stdint.h>

#include "weivel/description.h"

extern const char *const weivel_standard_kind_words[WEIVEL_STANDARD_DESCRIBED_LAST + 1];
extern const char *const weivel_standard_role_words[WEIVEL_STANDARD_DESCRIBED_ROLE_LAST + 1];
extern const char *const weivel_standard_return_words[WEIVEL_STANDARD_DESCRIBED_RETURN_LAST + 1];

/** Each finds what a word stands for, `none` included, into `*number`; 0 for a word none of the list is. */
int weivel_standard_kind_of_word(const char *word, uint32_t *number);
int weivel_standard_role_of_word(const char *word, uint32_t *number);
int weivel_standard_return_of_word(const char *word, uint32_t *number);

/** Every word of a list of `count` but `none`, its first, joined by commas (freed), or NULL when memory ran out. */
char *weivel_standard_words_but_none(const char *const *words, size_t count);

#endif
