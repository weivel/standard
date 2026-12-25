#ifndef WEIVEL_DESCRIBE_TEXT_PROGRAM_H
#define WEIVEL_DESCRIBE_TEXT_PROGRAM_H

/**
 * @file
 * weivel-describe run for the text of a library's contracts: `--text` writes the text of one contract from its header,
 * and `--join` puts several texts together into the one a library carries.
 */

#include <stddef.h>

#define DESCRIBE_TEXT_USAGE                                                                                       \
    "       weivel-describe --text <file> --contract <id> --definition <struct>\n"                                \
    "                       --answered-by <function> | --provided-by-plugins | --made-at-run-time\n"              \
    "                       [--text-of <a text holding contracts it nests>]...\n"                                 \
    "                       [--status <type>] [--refusal <type>] [--value <type>] [--tree <type>] <header>...\n" \
    "       weivel-describe --join <file> <text>...\n"

/** Whether the arguments ask for a text, by beginning with `--text` or `--join`. */
int describe_is_for_texts(char **arguments, size_t count);

/** Runs it as describe_program does, with the same exit codes. */
int describe_text_program(char **arguments, size_t count);

#endif
