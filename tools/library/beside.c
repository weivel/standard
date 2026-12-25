#include "beside.h"

#include <string.h>

#include "allocation.h"
#include "files.h"

/** The ending the platform gives a shared library. */
#if defined(_WIN32)
#define ENDING ".dll"
#elif defined(__APPLE__)
#define ENDING ".dylib"
#else
#define ENDING ".so"
#endif

static int is_library(const char *name) {
    size_t length = strlen(name);
    size_t ending = strlen(ENDING);
    return length > ending && strcmp(name + length - ending, ENDING) == 0;
}

static size_t folder_length(const char *path) {
    size_t length = strlen(path);
    while (length > 0 && path[length - 1] != '/' && path[length - 1] != '\\') {
        length--;
    }
    return length;
}

/** The one library of the names, or NULL with `why`. */
static const char *one_library(const weivel_standard_file_names *names, const char *declaration, written_text *why) {
    const char *found = NULL;
    size_t at;
    for (at = 0; at < names->count; at++) {
        if (!is_library(names->items[at])) {
            continue;
        }
        if (found != NULL) {
            written_put(why, "there is more than one library beside %s, `%s` and `%s`. Fix: name the one it declares "
                        "after it",
                        declaration, found, names->items[at]);
            return NULL;
        }
        found = names->items[at];
    }
    if (found == NULL) {
        written_put(why, "there is no library beside %s. Fix: name the library it declares after it", declaration);
    }
    return found;
}

char *library_beside(const char *declaration, written_text *why) {
    written_text folder = {NULL, 0, 0, 0};
    written_text path = {NULL, 0, 0, 0};
    weivel_standard_file_names names = {NULL, 0, 0};
    const char *found = NULL;
    size_t length = folder_length(declaration);
    written_put(&folder, "%.*s", (int)length, declaration);
    written_put(&path, "%s", folder.failed ? "" : folder.bytes);
    written_put(&folder, "%s", length == 0 ? "." : "");
    if (!folder.failed && weivel_standard_files_list(folder.bytes, &names) == WEIVEL_STANDARD_FILES_DONE) {
        found = one_library(&names, declaration, why);
    } else {
        written_put(why, "the folder of %s cannot be read. Fix: name the library it declares after it", declaration);
    }
    written_put(&path, "%s", found == NULL ? "" : found);
    why->failed = why->failed || folder.failed || path.failed;
    if (found == NULL || why->failed) {
        written_release(&path);
    }
    weivel_standard_file_names_release(&names);
    written_release(&folder);
    return path.bytes;
}

int library_file_begins(const char *path, const char *words, int *begins, written_text *why) {
    char *bytes = NULL;
    size_t length = 0;
    size_t wanted = strlen(words);
    if (weivel_standard_files_read(path, &bytes, &length) != WEIVEL_STANDARD_FILES_DONE) {
        written_put(why, "%s: it cannot be read. Fix: name a file that is there and can be read", path);
        return 0;
    }
    *begins = length >= wanted && memcmp(bytes, words, wanted) == 0;
    weivel_standard_memory_release(bytes);
    return 1;
}
