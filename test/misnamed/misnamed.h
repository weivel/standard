#ifndef WEIVEL_STANDARD_TEST_MISNAMED_H
#define WEIVEL_STANDARD_TEST_MISNAMED_H

/**
 * @file
 * A library whose build names a function for its table that it does not have, as an author misspells one.
 */

#include <stdint.h>

#include "weivel/core.h"

#if defined(_WIN32)
#define MISNAMED_API __declspec(dllexport)
#else
#define MISNAMED_API __attribute__((visibility("default")))
#endif

/** First shape ends at `nothing`. @revision 1 */
typedef struct misnamed_definition {
    uint32_t size;
    void *context;
    /** Answers OK. */
    weivel_status (*nothing)(void *context);
} misnamed_definition;

MISNAMED_API const void *misnamed_table(void);
MISNAMED_API const char *misnamed_contracts(void);

#endif
