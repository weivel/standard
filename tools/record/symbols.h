#ifndef WEIVEL_RECORD_SYMBOLS_H
#define WEIVEL_RECORD_SYMBOLS_H

#include "weivel/description.h"

typedef const weivel_standard_description *(*record_description_symbol)(void);

/** Opens the library at the UTF-8 `path`, or NULL. */
void *record_open(const char *path);

/** The description symbol `name` of the opened library, or NULL when it exports none. */
record_description_symbol record_symbol(void *module, const char *name);

void record_close(void *module);

#endif
