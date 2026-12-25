#ifndef WEIVEL_STANDARD_TEST_WIRE_RELEASING_H
#define WEIVEL_STANDARD_TEST_WIRE_RELEASING_H

/**
 * @file
 * A contract whose answers keep their storage where the probe's do not: a struct without a leading size, a struct
 * holding a definition, and a tree answered beside a text no release frees.
 */

#include <stddef.h>
#include <stdint.h>

#include "kinds.h"
#include "weivel/services.h"
#include "weivel/value.h"

/** What `count` answers: no size, its first member below every member's offset. */
typedef struct tally {
    uint32_t count;
    const char *label;
    void *storage;
} tally;

/** What `lend` answers, a definition beside what `storage` owns. First shape ends at `storage`. */
typedef struct lease {
    uint32_t size;
    const listener *lent;
    const char *label;
    void *storage;
} lease;

/** First shape ends at `release_tree`. @revision 1 */
typedef struct releasing {
    uint32_t size;
    void *context;
    /**
     * Counts.
     *
     * @param answer the consumer's empty answer. Required.
     */
    weivel_status (*count)(void *context, uint64_t amount, tally *answer);
    /**
     * Lends a listener.
     *
     * @param answer the consumer's empty answer. Required.
     */
    weivel_status (*lend)(void *context, uint64_t amount, lease *answer);
    /**
     * Answers a tree and a name.
     *
     * @param tree the consumer's empty answer. Required.
     * @param name answers a text the provider keeps. Required.
     */
    weivel_status (*weigh)(void *context, uint64_t amount, weivel_standard_value_tree *tree, const char **name);
    void (*release_tally)(void *context, tally *answer);
    void (*release_lease)(void *context, lease *answer);
    void (*release_tree)(void *context, weivel_standard_value_tree *tree);
} releasing;

/** Its description, written by weivel-describe into the test that uses it. */
const weivel_standard_description *releasing_description(void);

#endif
