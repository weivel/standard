#ifndef WEIVEL_STANDARD_DESCRIBED_PATHS_H
#define WEIVEL_STANDARD_DESCRIBED_PATHS_H

/**
 * @file
 * The paths a cancel's copies name (`include/weivel/description.h`): an INPUT parameter's name, then a `.member` step
 * through each POINTER to a struct. The check resolves them against a description; the engine follows them through a
 * call's decoded inputs, laid out one pointer per parameter after the context.
 */

#include <stddef.h>
#include <stdint.h>

#include "weivel/description.h"

/** Where a path ends: its parameter's index (the context is 0), and the leaf's kind and `type`. */
typedef struct described_path_end {
    size_t parameter;
    uint32_t kind;
    const char *type;
} described_path_end;

/** A struct's leading `size`, a U32 named `size` at offset 0, which is layout and never copied. */
int described_is_leading_size(const weivel_standard_described_member *member);

/** Whether a kind is one a copy carries: a scalar or a TEXT. */
int described_is_copied_kind(uint32_t kind);

/** The struct of `description` named `name`, or NULL. */
const weivel_standard_described_type *described_type_named(const weivel_standard_description *description,
                                                           const char *name);

/**
 * Resolves `path` against the INPUTs of `operation`, into `*end`: 1 when it ends at a scalar or a TEXT that is no
 * leading `size`, each step through a POINTER to a struct of the description; 0 otherwise.
 */
int described_path_resolve(const weivel_standard_description *description,
                           const weivel_standard_described_operation *operation, const char *path,
                           described_path_end *end);

/**
 * The address of what a resolved `path` names in `arguments`, one pointer per parameter after the context, each at
 * its parameter's value; NULL when a pointer on the way is NULL.
 */
void *described_path_address(const weivel_standard_description *description,
                             const weivel_standard_described_operation *operation, const char *path,
                             void *const *arguments);

/** Makes a zeroed struct of `type`, its leading `size` set, for a NULL pointer a path passes; NULL when it cannot. */
typedef void *(*described_struct_maker)(void *context, const weivel_standard_described_type *type);

/**
 * As `described_path_address`, but a NULL pointer on the way is first pointed at a struct `make` makes, so the path
 * always leads somewhere; NULL only when `make` answers NULL or the path resolves to nothing.
 */
void *described_path_address_making(const weivel_standard_description *description,
                                    const weivel_standard_described_operation *operation, const char *path,
                                    void *const *arguments, described_struct_maker make, void *context);

/** The bytes a copied kind takes in a parameter or a member. */
size_t described_copied_size(uint32_t kind);

#endif
