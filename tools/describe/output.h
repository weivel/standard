#ifndef WEIVEL_DESCRIBE_OUTPUT_H
#define WEIVEL_DESCRIBE_OUTPUT_H

/**
 * @file
 * How a run of weivel-describe ends, the same for a source and a text.
 */

#include <stddef.h>

#include "model.h"

/**
 * Ends a run that made nothing: removes what an earlier one left at `output`, prints why, releases the refusal of a
 * REFUSED outcome, and answers the exit code.
 */
int describe_finish(describe_outcome outcome, describe_refusal *refusal, const char *output);

/** Writes `length` bytes to `path` unless it holds them already, and answers the exit code. */
int describe_put_output(const char *path, const char *bytes, size_t length);

#endif
