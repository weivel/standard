#include "symbols.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#include <string.h>

#include "allocation.h"

/** @implNote Only a library named by its whole path has the libraries beside it looked for there. */
static HMODULE load_whole(const wchar_t *path) {
    DWORD room = GetFullPathNameW(path, 0, NULL, NULL);
    wchar_t *whole = room == 0 ? NULL : weivel_standard_memory_allocate((size_t)room * sizeof *whole);
    DWORD length = whole == NULL ? 0 : GetFullPathNameW(path, room, whole, NULL);
    HMODULE module =
        length == 0 || length >= room ? NULL : LoadLibraryExW(whole, NULL, LOAD_WITH_ALTERED_SEARCH_PATH);
    weivel_standard_memory_release(whole);
    return module;
}

void *record_open(const char *path) {
    int length = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, NULL, 0);
    wchar_t *wide = length <= 0 ? NULL : weivel_standard_memory_allocate((size_t)length * sizeof *wide);
    HMODULE module = NULL;
    if (wide != NULL && MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, path, -1, wide, length) > 0) {
        module = load_whole(wide);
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
