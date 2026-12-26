#ifndef WEIVEL_LIBRARY_DECLARED_H
#define WEIVEL_LIBRARY_DECLARED_H

/**
 * @file
 * How one struct or enum of a description is spelled in C, in the forms weivel-describe reads. The doc and the
 * declaration are apart, each without what surrounds it: a doc is its words alone.
 */

#include "weivel/description.h"
#include "written.h"

typedef struct declared_text {
    written_text doc;
    written_text body;
} declared_text;

/**
 * The struct `type` of `description` under the name `name`, with its operations when it is the definition itself,
 * answering a `status`.
 */
void declare_struct(declared_text *declared, const weivel_standard_description *description,
                    const weivel_standard_described_type *type, const char *name, const char *status);

void declare_enum(declared_text *declared, const weivel_standard_described_enum *described);

int declared_is_same(const declared_text *one, const declared_text *other);
void declared_release(declared_text *declared);

/** Whether C, C++ or the standard's own headers keep the name for themselves. */
int declared_is_reserved(const char *name);

/** The first name of the description that is reserved, or NULL. */
const char *declared_reserved_name(const weivel_standard_description *description);

#endif
