#include "symbols.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <string.h>

#include "allocation.h"

void *record_open(const char *path) {
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    wchar_t *wide = length <= 0 ? NULL : weivel_standard_memory_allocate((size_t)length * sizeof *wide);
    HMODULE module = NULL;
    if (wide != NULL && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, length) > 0) {
        module = LoadLibraryW(wide);
    }
    weivel_standard_memory_release(wide);
    return (void *)module;
}

record_description_symbol record_symbol(void *module, const char *name) {
    FARPROC found = GetProcAddress((HMODULE)module, name);
    record_description_symbol function = NULL;
    memcpy(&function, &found, sizeof function);
    return function;
}

void record_close(void *module) {
    FreeLibrary((HMODULE)module);
}
