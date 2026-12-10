#ifndef WEIVEL_STANDARD_TEST_WIRE_SAMPLES_H
#define WEIVEL_STANDARD_TEST_WIRE_SAMPLES_H

/**
 * @file
 * What the codec's tests share: the probe's operations by name, a sample reaching every member kind, an outline of
 * any depth, deep comparisons, and handles that cross as the address they stand for.
 */

#include "probe.h"

#include "weivel/wire.h"

#include <stddef.h>

typedef enum probe_operation {
    PROBE_REFLECT = 0,
    PROBE_TREE = 1,
    PROBE_FIND = 2,
    PROBE_SCALARS = 3,
    PROBE_OPEN = 4,
    PROBE_STEP = 5,
    PROBE_OUTLINE = 6,
    PROBE_RELEASE_REFLECTION = 7,
    PROBE_RELEASE_TREE = 8,
    PROBE_RELEASE_OUTLINE = 9,
    PROBE_RELEASE_CURSOR = 10,
    PROBE_RELEASE_REFUSAL = 11
} probe_operation;

/** The value tree the sample holds: a record reaching every value kind, nested. */
const weivel_standard_value *sample_tree(void);

/** A sample holding something in every member. */
probe_sample full_sample(void);

/** A sample holding nothing: every text, pointer and array NULL, every count 0, every value NONE. */
probe_sample empty_sample(void);

int samples_equal(const probe_sample *expected, const probe_sample *actual);
int values_equal(const weivel_standard_value *expected, const weivel_standard_value *actual);

/** An outline `length` nodes long through `next`, each holding one node in `content`, freed with outline_free. */
probe_node *outline_chain(size_t length);
void outline_free(probe_node *root);
int outlines_equal(const probe_node *expected, const probe_node *actual);

/** Handles that cross as the address they stand for; `refuse` makes every call refuse. */
weivel_standard_wire_handles address_handles(int *refuse);

/** Makes a contract from a description, failing the test when it cannot. */
weivel_standard_wire_contract *contract_of(const weivel_standard_description *description);

#endif
