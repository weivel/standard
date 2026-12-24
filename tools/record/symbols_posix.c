#include "symbols.h"

#include <dlfcn.h>
#include <string.h>

void *record_open(const char *path) {
    return dlopen(path, RTLD_NOW | RTLD_LOCAL);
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
