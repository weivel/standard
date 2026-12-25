#ifndef WEIVEL_LIBRARY_BESIDE_H
#define WEIVEL_LIBRARY_BESIDE_H

/**
 * @file
 * What the files named on the command line are.
 */

#include "written.h"

/**
 * The path of the one shared library in the folder of `declaration`, released through the standard's allocator; NULL
 * with `why` when there is none, more than one, or memory ran out.
 */
char *library_beside(const char *declaration, written_text *why);

/** Whether the file at `path` begins with `words`, into `*begins`; 0 with `why` when it cannot be read. */
int library_file_begins(const char *path, const char *words, int *begins, written_text *why);

#endif
