#ifndef WEIVEL_STANDARD_NATURAL_LAYOUT_H
#define WEIVEL_STANDARD_NATURAL_LAYOUT_H

/**
 * @file
 * The offsets of a description that names its members without any, by this platform's C rules: members in order, each
 * at its own alignment, a definition's function pointers after them.
 */

#include <stddef.h>
#include <stdint.h>

#include "weivel/description.h"

/** A description being laid out in memory its maker still owns, which the layout writes sizes and offsets into. */
typedef struct natural_layout {
    const weivel_standard_description *description;
    /** One per struct of the description, set for each as it is laid out. */
    size_t *alignments;
    /** Lays out the struct at `at`, which another holds by value, before its holder; 0 stops the holder's layout. */
    int (*lay_out_held)(void *context, size_t at);
    void *context;
    /** Why a struct cannot be laid out, NULL when none was refused here. */
    const char *refused;
} natural_layout;

/** The alignment of a member of a kind held by value but a struct. */
size_t weivel_standard_kind_alignment(uint32_t kind);

/** 1 when the struct at `at` is the one the description's definition names. */
int weivel_standard_is_definition_struct(const weivel_standard_description *description, size_t at);

/**
 * Lays out the struct at `at`: its members' offsets and sizes, its size and alignment, and, for the definition's, its
 * operations' offsets. The first shape is the caller's to set. 0 when it holds no member, grows past 1 MiB, or a held
 * struct stopped it.
 */
int weivel_standard_lay_out_naturally(natural_layout *layout, size_t at);

#endif
