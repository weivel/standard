#ifndef PROBE_NO_REVISION_H
#define PROBE_NO_REVISION_H

/**
 * @file
 * A definition whose header states no revision, so it can be nested and is no contract.
 */

#include <stdint.h>

#include "weivel/core.h"

/** First shape ends at `wait`. */
typedef struct probe_waiter_plain {
    uint32_t size;
    void *context;
    weivel_status (*wait)(void *context, uint64_t ticket);
} probe_waiter_plain;

#endif
