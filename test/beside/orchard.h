#ifndef BESIDE_ORCHARD_H
#define BESIDE_ORCHARD_H

/**
 * @file
 * A header a project wrote itself, with types its contracts name too, so a header made of those contracts has to
 * include this one and declare none of them again.
 */

#include <stddef.h>
#include <stdint.h>

typedef enum orchard_status {
    ORCHARD_OK = 0,
    ORCHARD_NONE = 1,
    ORCHARD_MALFORMED = 2,
    ORCHARD_REFUSED = 3,
    ORCHARD_OUT_OF_MEMORY = 4
} orchard_status;

/** Why nothing was picked. First shape ends at `storage`. */
typedef struct orchard_refusal {
    uint32_t size;
    const char *detail;
    const char *fix;
    void *storage;
} orchard_refusal;

/** Who hears of what is picked. First shape ends at `hear`. */
typedef struct orchard_ear {
    uint32_t size;
    void *context;
    orchard_status (*hear)(void *context, const char *text);
} orchard_ear;

typedef struct orchard_ladder orchard_ladder;

typedef enum orchard_ripeness { ORCHARD_GREEN = 0, ORCHARD_RIPE = 1 } orchard_ripeness;

typedef struct orchard_spot {
    uint32_t row;
    uint32_t tree;
} orchard_spot;

typedef struct orchard_fruit {
    /** An orchard_ripeness. */
    uint32_t ripeness;
    const orchard_spot *spot;
} orchard_fruit;

#endif
