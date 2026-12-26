#ifndef WEIVEL_STANDARD_CONTRACT_PLACES_H
#define WEIVEL_STANDARD_CONTRACT_PLACES_H

/**
 * @file
 * Where in a text of contracts stands what the check of a description refused. The check knows no lines: it names a
 * place by position, such as `operations[1].parameters[0].release` (`include/weivel/description.h`).
 */

#include <stddef.h>

#include "contract_lines.h"
#include "weivel/description.h"

/**
 * The line `path` leads to in the contract whose line is the one at `contract`, read into `description`: the line of the
 * last part of the path that has one, and that of the definition when no part has.
 */
const contract_line *contract_line_at(const contract_text *text, size_t contract,
                                      const weivel_standard_description *description, const char *path);

/**
 * How a sentence names the place `path` leads to by the words of its line, such as "the count of the member `items`"
 * (freed); NULL when memory ran out.
 */
char *contract_place_told(const contract_line *line, const char *path);

#endif
