#ifndef WEIVEL_STANDARD_TEST_WIRE_PROBE_H
#define WEIVEL_STANDARD_TEST_WIRE_PROBE_H

/**
 * @file
 * A contract that reaches every kind the wire carries, described by weivel-describe into the shared test library
 * `weivel_standard_wire_probe` for the codec's tests and the conformance kit's byte vectors. Nothing implements it:
 * the tests encode what a consumer would hand in and decode it as a provider would receive it.
 */

#include <stddef.h>
#include <stdint.h>

#include "export.h"
#include "weivel/description.h"
#include "weivel/services.h"
#include "weivel/value.h"

/** An open walk, opaque, which crosses as an id. */
typedef struct probe_cursor probe_cursor;

/** A shade, bound to its member by the member's own doc. */
typedef enum probe_shade { PROBE_SHADE_LIGHT = 1, PROBE_SHADE_DARK = 2 } probe_shade;

/** One point: no size, and it never grows. */
typedef struct probe_point {
    const char *label;
    int64_t x;
    double y;
} probe_point;

/** Every member kind the wire carries. First shape ends at `ratio_count`, so a caller may predate the values. */
typedef struct probe_sample {
    uint32_t size;
    /** A probe_shade. */
    uint32_t shade;
    uint64_t big;
    int64_t delta;
    double ratio;
    size_t amount;
    const char *label;
    const char *const *tags;
    size_t tag_count;
    const uint8_t *bytes;
    size_t length;
    probe_point origin;
    const probe_point *best;
    const probe_point *points;
    size_t point_count;
    const uint32_t *numbers;
    size_t number_count;
    const double *ratios;
    size_t ratio_count;
    weivel_standard_value held;
    const weivel_standard_value *extra;
    const weivel_standard_value *values;
    size_t value_count;
} probe_sample;

/** What `reflect` answers: the sample, everything under it owned by `storage`. First shape ends at `storage`. */
typedef struct probe_reflection {
    uint32_t size;
    probe_sample sample;
    void *storage;
} probe_reflection;

/** One node of an outline, pointing at its own kind through `next` and `content`. */
typedef struct probe_node {
    const char *label;
    uint32_t depth;
    const struct probe_node *next;
    const struct probe_node *content;
    size_t content_count;
} probe_node;

/** What `outline` answers. First shape ends at `storage`. */
typedef struct probe_outline {
    uint32_t size;
    probe_node root;
    void *storage;
} probe_outline;

/**
 * The probe. First shape ends at `release_refusal`.
 *
 * @revision 1
 */
typedef struct probe {
    uint32_t size;
    void *context;
    /**
     * Answers the sample.
     *
     * @param reflection the consumer's empty answer. Required.
     * @param refusal the consumer's empty refusal, or NULL for none.
     */
    weivel_status (*reflect)(void *context, const probe_sample *sample, probe_reflection *reflection,
                             weivel_standard_service_refusal *refusal);
    /**
     * Answers a tree.
     *
     * @param tree the consumer's empty answer. Required.
     * @param refusal the consumer's empty refusal, or NULL for none.
     */
    weivel_status (*tree)(void *context, const weivel_standard_value *value, weivel_standard_value_tree *tree,
                          weivel_standard_service_refusal *refusal);
    /**
     * Finds a text.
     *
     * @param found answers a text the provider keeps. Required.
     * @param refusal the consumer's empty refusal, or NULL for none.
     */
    weivel_status (*find)(void *context, const char *key, const char *const *keys, size_t key_count,
                          const uint8_t *bytes, size_t length, const char **found,
                          weivel_standard_service_refusal *refusal);
    /**
     * Answers each scalar.
     *
     * @param inverted answers `~flags`. Required.
     */
    weivel_status (*scalars)(void *context, uint32_t flags, uint64_t big, int64_t delta, double ratio, size_t amount,
                             uint32_t *inverted, uint64_t *doubled, int64_t *negated, double *half, size_t *grown);
    /**
     * Opens a walk.
     *
     * @param cursor the consumer's empty handle, freed by `release_cursor`. Required.
     * @param refusal the consumer's empty refusal, or NULL for none.
     */
    weivel_status (*open)(void *context, const char *label, probe_cursor **cursor,
                          weivel_standard_service_refusal *refusal);
    /**
     * Steps a walk.
     *
     * @param position answers where it lands. Required.
     */
    weivel_status (*step)(void *context, probe_cursor *cursor, const probe_point *points, size_t point_count,
                          double *position);
    /**
     * Copies an outline.
     *
     * @param copy the consumer's empty answer. Required.
     * @param refusal the consumer's empty refusal, or NULL for none.
     */
    weivel_status (*outline)(void *context, const probe_node *node, probe_outline *copy,
                             weivel_standard_service_refusal *refusal);
    void (*release_reflection)(void *context, probe_reflection *reflection);
    void (*release_tree)(void *context, weivel_standard_value_tree *tree);
    void (*release_outline)(void *context, probe_outline *copy);
    void (*release_cursor)(void *context, probe_cursor *cursor);
    void (*release_refusal)(void *context, weivel_standard_service_refusal *refusal);
} probe;

/** The text of every contract the library describes, `test/contracts/wire.contracts`; `library.json` declares them. */
WIRE_PROBE_API const char *wire_contracts(void);

/** The probe's description, written by weivel-describe. */
WIRE_PROBE_API const weivel_standard_description *wire_probe_description(void);

#endif
