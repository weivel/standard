#ifndef WEIVEL_CONTRACTS_LOADED_H
#define WEIVEL_CONTRACTS_LOADED_H

/** Any exported function; cast to its own type before it is called. */
typedef void (*loaded_function)(void);

/** Opens the library at the UTF-8 `path`, or NULL. */
void *loaded_open(const char *path);

/** The function the opened library exports as `name`, or NULL when it exports none. */
loaded_function loaded_symbol(void *module, const char *name);

void loaded_close(void *module);

#endif
