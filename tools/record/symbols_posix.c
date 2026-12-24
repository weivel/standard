#define _XOPEN_SOURCE 700

#include "symbols.h"

#include <dlfcn.h>
#include <stdlib.h>
#include <string.h>

/** @implNote A path of no slash is searched for in the system's folders and not where it stands, so it is made whole. */
void *record_open(const char *path) {
    char *whole = realpath(path, NULL);
    void *module = whole == NULL ? NULL : dlopen(whole, RTLD_NOW | RTLD_LOCAL);
    free(whole);
    return module;
}

/** @implNote dlsym answers an object pointer, which ISO C forbids casting to a function pointer, so it is copied. */
record_description_symbol record_symbol(void *module, const char *name) {
    void *found = dlsym(module, name);
    record_description_symbol function = NULL;
    memcpy(&function, &found, sizeof function);
    return function;
}

void record_close(void *module) {
    dlclose(module);
}
