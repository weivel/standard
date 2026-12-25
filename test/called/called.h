#ifndef WEIVEL_STANDARD_CALLED_H
#define WEIVEL_STANDARD_CALLED_H

/**
 * @file
 * A library whose operations take and answer every kind a calls file can write, for the tests of `weivel-library call`.
 */

#include "weivel/core.h"
#include "weivel/value.h"

typedef struct called_shelf called_shelf;

/** What an operation answers nothing of. First shape ends at `fix`. */
typedef struct called_refusal {
    uint32_t size;
    const char *detail;
    const char *fix;
} called_refusal;

typedef enum called_colour { CALLED_RED = 1, CALLED_BLUE = 2 } called_colour;

/** A place, held by value. */
typedef struct called_place {
    int64_t row;
    /** A called_colour. */
    uint32_t colour;
} called_place;

/** One of each kind a struct holds. First shape ends at `below`; `note` came later. */
typedef struct called_book {
    uint32_t size;
    called_place place;
    double weight;
    const char *const *authors;
    size_t author_count;
    const uint8_t *cover;
    size_t cover_length;
    /** An array of places. @length place_count */
    const called_place *places;
    size_t place_count;
    weivel_standard_value extra;
    const struct called_book *below;
    const char *note;
} called_book;

/** What `shelve` answers. First shape ends at `storage`; `pages` came later. */
typedef struct called_shelved {
    uint32_t size;
    called_book book;
    /** @release release_shelf */
    called_shelf *shelf;
    void *storage;
    uint32_t pages;
} called_shelved;

/** A shelf's own table. First shape ends at `count`. */
typedef struct called_reader {
    uint32_t size;
    void *context;
    weivel_status (*count)(void *context, uint64_t *count);
} called_reader;

/** A listener whose `ask` answers something, which a calls file cannot give. First shape ends at `ask`. */
typedef struct called_judge {
    uint32_t size;
    void *context;
    weivel_status (*ask)(void *context, uint32_t *answer);
} called_judge;

/** The table. First shape ends at `release_refusal`; `later` came later. */
typedef struct called_table {
    uint32_t size;
    void *context;
    weivel_status (*shelve)(void *context, const called_book *book, called_shelved *answer, called_refusal *refusal);
    weivel_status (*open)(void *context, called_shelf **shelf);
    weivel_status (*living)(void *context, const called_shelf *shelf, uint64_t *count);
    weivel_status (*read)(void *context, const called_shelf *shelf, const called_reader **reader);
    weivel_status (*echo)(void *context, const weivel_standard_value *value, weivel_standard_value_tree *answer);
    weivel_status (*judge)(void *context, const called_judge *judge);
    void (*release_shelved)(void *context, called_shelved *answer);
    void (*release_shelf)(void *context, called_shelf *shelf);
    void (*release_tree)(void *context, weivel_standard_value_tree *answer);
    void (*release_refusal)(void *context, called_refusal *refusal);
    weivel_status (*later)(void *context, uint32_t *answer);
} called_table;

#endif
