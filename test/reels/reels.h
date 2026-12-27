#ifndef WEIVEL_STANDARD_TEST_REELS_H
#define WEIVEL_STANDARD_TEST_REELS_H

/**
 * @file
 * A neutral library a language's tests load through its host, to hold it to one promise: a handle is released only once
 * every call it was handed to has returned. A player loads reels, and its blocking operations wait at a gate the test
 * shuts and opens, a reel in their hands. It is a test library only, linked into nothing the standard ships.
 *
 * A released reel is marked instead of freed, so a call that meets one is counted, not a crash.
 */

#include <stddef.h>
#include <stdint.h>

#include "weivel/core.h"

#if defined(_WIN32)
#if defined(REELS_BUILDING)
#define REELS_API __declspec(dllexport)
#else
#define REELS_API __declspec(dllimport)
#endif
#else
#define REELS_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/** How many reels the player loads after a `reels_begin`; one more is OUT_OF_MEMORY. */
#define REELS_CAPACITY 1024

/** One reel, opaque to everyone but the library. */
typedef struct reel reel;

/** A reel inside a struct, with how many of its frames to pass over. First shape ends at `skip`. */
typedef struct reel_clip {
    uint32_t size;
    reel *reel;
    uint64_t skip;
} reel_clip;

/** Loads reels as the player does, lent by it. First shape ends at `release_reel`. */
typedef struct reel_booth {
    uint32_t size;
    void *context;
    weivel_status (*load)(void *context, uint64_t start, reel **loaded);
    void (*release_reel)(void *context, reel *loaded);
} reel_booth;

/**
 * What `lend` answers, which `release_loan` takes back once every reel of its booth is released. First shape ends at
 * `booth`.
 */
typedef struct reel_loan {
    uint32_t size;
    const reel_booth *booth;
} reel_loan;

/**
 * Loads reels and plays them. First shape ends at `release_loan`.
 *
 * @revision 1
 */
typedef struct reel_player {
    uint32_t size;
    void *context;
    /** Loads a reel that stands at `start`. */
    weivel_status (*load)(void *context, uint64_t start, reel **loaded);
    /** The next frame of `playing`. @blocking until the gate is open. */
    weivel_status (*next)(void *context, reel *playing, uint64_t *frame);
    /** The next frame of the clip's reel, `skip` frames passed over. @blocking until the gate is open. */
    weivel_status (*splice)(void *context, const reel_clip *clip, uint64_t *frame);
    /** Lends a booth. */
    weivel_status (*lend)(void *context, reel_loan *loan);
    void (*release_reel)(void *context, reel *loaded);
    void (*release_loan)(void *context, reel_loan *loan);
} reel_player;

/** What the library saw since the last `reels_begin`. */
typedef struct reel_counts {
    /** Blocking calls that entered the library. */
    uint32_t entered;
    /** Reels released. */
    uint32_t released;
    /** Reels released while a call was inside with them. */
    uint32_t released_under_call;
    /** Calls that were handed a reel already released, or found theirs released once they went on. */
    uint32_t met_released;
    /** Loans released. */
    uint32_t loans_released;
    /** Reels released by a booth whose loan was gone already. */
    uint32_t released_after_loan;
} reel_counts;

/** Answers the player, one static reel_player living until the library is unloaded. */
REELS_API const void *reel_player_definition(void);

/** Answers the text of the player's contract, `reel-player`. */
REELS_API const char *reels_contracts(void);

/** Forgets every count and every reel and shuts the gate, or opens it. Called while no call is inside. */
REELS_API void reels_begin(int32_t shut);
REELS_API void reels_open_gate(void);
REELS_API void reels_count(reel_counts *counts);

#ifdef __cplusplus
}
#endif

#endif
