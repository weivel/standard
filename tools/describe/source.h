#ifndef WEIVEL_DESCRIBE_SOURCE_H
#define WEIVEL_DESCRIBE_SOURCE_H

/**
 * @file
 * The two C sources a library written in C is built with: its text as bytes beside the function answering it, and a
 * program printing where the compiler put what the text describes.
 */

#include <stddef.h>

#include "weivel/contracts.h"
#include "written.h"

/** What declares the function: its name, the macro it is exported by and the header defining that, or NULL for none. */
typedef struct source_function {
    const char *name;
    const char *export_macro;
    const char *include;
} source_function;

/** A source defining `const char *<name>(void)`, which answers `text`. Memory running out is `source->failed`. */
void source_embed(const char *text, const source_function *function, written_text *source);

/**
 * A program including `headers` that prints a line as `weivel-library layout` does, without kinds and first shapes, for
 * each struct, member and operation of the contracts. A nested definition copied from another contract is left out, since
 * whoever wrote it holds it to its own header.
 */
void source_offsets(const weivel_standard_contracts *contracts, const char *const *headers, size_t header_count,
                    written_text *source);

#endif
