#include "record.h"

#include <string.h>

/** A service nothing describes: its functions, each by its name, its kind and the facts it reads. */
static void put_functions(written_text *text, const weivel_standard_library_service *service) {
    size_t at;
    written_put(text, "contract %s %u\n", service->id, (unsigned)service->revision);
    for (at = 0; at < service->function_count; at++) {
        const weivel_standard_library_function *function = &service->functions[at];
        written_put(text, "function %s bytes %u\n", function->name, (unsigned)function->context);
    }
}

/** What the library carries, without the last line, which counts again once its functions follow. */
static void put_carried(written_text *text, const char *carried) {
    const char *line = carried;
    while (*line != '\0') {
        size_t length = strcspn(line, "\r\n");
        if (strncmp(line, "end ", 4) != 0) {
            written_put(text, "%.*s\n", (int)length, line);
        }
        line += length;
        line += *line == '\r';
        line += *line == '\n';
    }
}

int record_render(const record_source *source, written_text *text) {
    size_t at;
    if (source->carried != NULL) {
        put_carried(text, source->carried);
    } else {
        written_begin(text);
    }
    for (at = 0; at < source->library->service_count; at++) {
        if (source->library->services[at].function_count > 0) {
            put_functions(text, &source->library->services[at]);
        }
    }
    written_end(text);
    return !text->failed;
}
