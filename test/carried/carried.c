#if defined(_MSC_VER)
#define _CRT_SECURE_NO_WARNINGS
#endif

#include "carried.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#define CARRIED_API __declspec(dllexport)
#else
#define CARRIED_API __attribute__((visibility("default")))
#endif

#define GIVEN_ROOM (64 * 1024)

/** The text of carried.contracts, whose source the build writes. */
extern const char *carried_text(void);

static uint64_t counted;

static weivel_status add(void *context, uint32_t amount) {
    (void)context;
    counted += amount;
    return WEIVEL_STATUS_OK;
}

static weivel_status total(void *context, uint64_t *answer) {
    (void)context;
    *answer = counted;
    return WEIVEL_STATUS_OK;
}

static weivel_status clear(void *context) {
    (void)context;
    counted = 0;
    return WEIVEL_STATUS_OK;
}

static const carried_counter COUNTER = {(uint32_t)sizeof(carried_counter), NULL, add, total, clear};

CARRIED_API const char *carried_contracts(void);
CARRIED_API const char *carried_no_contracts(void);
CARRIED_API const char *carried_given_contracts(void);
CARRIED_API const void *carried_counter_table(void);
CARRIED_API const void *carried_counter_again(void);
CARRIED_API const void *carried_no_table(void);
CARRIED_API int32_t carried_echo(const uint8_t *input, size_t input_length, uint8_t **output, size_t *output_length);
CARRIED_API void carried_release(uint8_t *buffer);

const char *carried_contracts(void) {
    return carried_text();
}

const char *carried_no_contracts(void) {
    return NULL;
}

/** The text in the file the environment's CARRIED_TEXT names, so a test can hand the library a faulty one. */
const char *carried_given_contracts(void) {
    static char given[GIVEN_ROOM];
    const char *path = getenv("CARRIED_TEXT");
    FILE *file = path == NULL ? NULL : fopen(path, "rb");
    size_t length = file == NULL ? 0 : fread(given, 1, sizeof given - 1, file);
    if (file != NULL) {
        fclose(file);
    }
    given[length] = '\0';
    return given;
}

const void *carried_counter_table(void) {
    return &COUNTER;
}

const void *carried_counter_again(void) {
    return &COUNTER;
}

const void *carried_no_table(void) {
    return NULL;
}

int32_t carried_echo(const uint8_t *input, size_t input_length, uint8_t **output, size_t *output_length) {
    *output = malloc(input_length + 1);
    *output_length = *output == NULL ? 0 : input_length;
    if (*output != NULL && input_length > 0) {
        memcpy(*output, input, input_length);
    }
    return *output == NULL;
}

void carried_release(uint8_t *buffer) {
    free(buffer);
}
