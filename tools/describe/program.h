#ifndef WEIVEL_DESCRIBE_PROGRAM_H
#define WEIVEL_DESCRIBE_PROGRAM_H

/**
 * @file
 * The weivel-describe program apart from reading its command line, so a test can run it in its own process: `--text`
 * writes the text of one contract from its header, `--join` puts several together into the one a library carries, and
 * `--embed` and `--offsets` write the two sources a library in C is built and tested with.
 */

#include <stddef.h>

enum { DESCRIBE_EXIT_DESCRIBED = 0, DESCRIBE_EXIT_REFUSED = 1, DESCRIBE_EXIT_USAGE = 2, DESCRIBE_EXIT_FAILED = 3 };

/**
 * Runs weivel-describe over its UTF-8 `arguments`, the program's name first, and answers its exit code: DESCRIBED
 * with the file written; REFUSED, printing the refusal; USAGE, touching nothing; FAILED when memory runs out or the
 * file cannot be written. Every exit but DESCRIBED and USAGE removes whatever an earlier run left there, so a stale
 * file never outlives a run that could not replace it.
 */
int describe_program(char **arguments, size_t count);

#endif
