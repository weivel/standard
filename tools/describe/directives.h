#ifndef WEIVEL_DESCRIBE_DIRECTIVES_H
#define WEIVEL_DESCRIBE_DIRECTIVES_H

/**
 * @file
 * What the reader looks for in the preprocessor lines it otherwise skips: whatever may lay a struct out by another rule
 * than the plain one a description is laid out by, since the header would then compile to one layout and the description
 * say another. A pragma is taken only when it is one of the few known to say nothing of layouts.
 */

#include "tokens.h"

/** Whether an identifier begins a pragma written as an operator, in the source or in a macro. */
int describe_is_pragma_operator(const char *text, size_t length);

/** REFUSED, at the directive's line, for one that may move a struct's members. */
describe_outcome describe_check_directive(const char *file, const describe_token *directive,
                                          describe_refusal *refusal);

/** Refuses what is named `what` at the line, as describe_check_directive does. */
describe_outcome describe_refuse_moving(const char *file, uint32_t line, const char *what, describe_refusal *refusal);

#endif
