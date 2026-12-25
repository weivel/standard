#include "output.h"

#include <stdio.h>
#include <string.h>

#include "allocation.h"
#include "files.h"
#include "platform.h"
#include "program.h"

static void print_refusal(const describe_refusal *refusal) {
    if (refusal->file == NULL) {
        fprintf(stderr, "weivel-describe: %s\n", refusal->message);
    } else {
        fprintf(stderr, "%s:%u: %s\n", refusal->file, (unsigned)refusal->line, refusal->message);
    }
}

int describe_finish(describe_outcome outcome, describe_refusal *refusal, const char *output) {
    describe_remove_file(output);
    if (outcome == DESCRIBE_REFUSED) {
        print_refusal(refusal);
        describe_refusal_release(refusal);
        return DESCRIBE_EXIT_REFUSED;
    }
    fprintf(stderr, "weivel-describe: out of memory\n");
    return DESCRIBE_EXIT_FAILED;
}

/**
 * @implNote An unchanged source is left untouched so its modification time stays, and a build does not recompile
 * every description whenever weivel-describe itself is rebuilt.
 */
static weivel_standard_files_outcome holds_already(const char *path, const char *written, size_t written_length,
                                                   int *same) {
    char *bytes = NULL;
    size_t length = 0;
    weivel_standard_files_outcome outcome = weivel_standard_files_read(path, &bytes, &length);
    *same = outcome == WEIVEL_STANDARD_FILES_DONE && length == written_length &&
            memcmp(bytes, written, length) == 0;
    weivel_standard_memory_release(bytes);
    return outcome;
}

int describe_put_output(const char *path, const char *bytes, size_t length) {
    int same = 0;
    if (holds_already(path, bytes, length, &same) == WEIVEL_STANDARD_FILES_OUT_OF_MEMORY) {
        return describe_finish(DESCRIBE_OUT_OF_MEMORY, NULL, path);
    }
    if (!same && !describe_write_file(path, bytes, length)) {
        describe_remove_file(path);
        fprintf(stderr, "weivel-describe: %s cannot be written\n", path);
        return DESCRIBE_EXIT_FAILED;
    }
    return DESCRIBE_EXIT_DESCRIBED;
}
