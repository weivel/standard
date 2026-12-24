#ifndef PROBE_CANCELS_H
#define PROBE_CANCELS_H

/**
 * @file
 * A definition with both forms of `@cancels`: one copying a scalar input by its own path, one copying through a pointer
 * to a struct, a leading `size` aside, with one input named from another path.
 */

#include <stddef.h>
#include <stdint.h>

#include "weivel/core.h"

/** How loud a note is. */
typedef enum probe_volume { PROBE_QUIET = 1, PROBE_LOUD = 2 } probe_volume;

/** A note a request points at. First shape ends at `volume`. */
typedef struct probe_note {
    uint32_t size;
    uint64_t token;
    const char *label;
    /** How loud it is, a probe_volume. */
    uint32_t volume;
} probe_note;

/** A request. First shape ends at `note`. */
typedef struct probe_request {
    uint32_t size;
    uint64_t token;
    const probe_note *note;
} probe_request;

/** A definition whose waits a dropped connection cancels. First shape ends at `cancel_handling`. @revision 4 */
typedef struct probe_waiter {
    uint32_t size;
    void *context;
    /** Waits for the ticket. @blocking until the ticket is called. */
    weivel_status (*wait)(void *context, uint64_t ticket);
    /** Ends a wait. @cancels wait as the ticket it waits for names it. */
    weivel_status (*cancel)(void *context, uint64_t ticket);
    /** Handles a request. @blocking until it is answered. */
    weivel_status (*handle)(void *context, const probe_request *argument);
    /** Ends a handling. @cancels handle receipt=argument.token and every other input by its own path. */
    weivel_status (*cancel_handling)(void *context, const probe_request *argument, uint64_t receipt);
} probe_waiter;

#endif
