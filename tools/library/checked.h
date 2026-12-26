#ifndef WEIVEL_LIBRARY_CHECKED_H
#define WEIVEL_LIBRARY_CHECKED_H

/**
 * @file
 * What a made header asks of a type another header declares, when it is compiled as C11 or C++11: each struct is
 * spelled a second time as the text says it, under a name of the made header's own, and the compiler compares the two.
 * The sizes are the compiler's, so one header is right on every machine. No name of a text begins as these names do.
 */

#include "weivel/description.h"
#include "written.h"

/** `id` is that of the header's first contract, which every name of the header's own begins with. */
void checked_begin(written_text *text, const char *id);
void checked_end(written_text *text, const char *id);

/** The struct's size, and the place and the size of each member and operation. */
void checked_struct(written_text *text, const char *id, const weivel_standard_description *description,
                    const weivel_standard_described_type *type, const char *status);

/** The number of each entry. */
void checked_enum(written_text *text, const char *id, const weivel_standard_described_enum *described);

/** The size of the type operations answer, against an enum of weivel_status' numbers. */
void checked_status(written_text *text, const char *id, const char *status);

/** `id` in capitals, a letter, a digit or an underscore each, behind what every made header's macros begin with. */
void checked_put_macro(written_text *text, const char *id);

#endif
