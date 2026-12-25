#ifndef CARRIED_H
#define CARRIED_H

/**
 * @file
 * What the carried library serves: a counter, a listener plugins provide, and a scope made for each plugin, which nests
 * the standard's config.
 */

#include <stdint.h>

#include "weivel/services.h"

/** Counts for whoever asks. First shape ends at `total`. @revision 2 */
typedef struct carried_counter {
    uint32_t size;
    void *context;
    weivel_status (*add)(void *context, uint32_t amount);
    weivel_status (*total)(void *context, uint64_t *total);
    /** Later than the first shape, so a table without it is an older one. */
    weivel_status (*clear)(void *context);
} carried_counter;

/** What a plugin hears with. First shape ends at `hear`. @revision 1 */
typedef struct carried_heard {
    uint32_t size;
    void *context;
    weivel_status (*hear)(void *context, const char *word);
} carried_heard;

/** What one plugin is given. First shape ends at `settings`. @revision 1 */
typedef struct carried_scope {
    uint32_t size;
    void *context;
    weivel_status (*settings)(void *context, const weivel_standard_config **config);
} carried_scope;

#endif
