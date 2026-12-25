#ifndef WEIVEL_STANDARD_TEST_ECHO_H
#define WEIVEL_STANDARD_TEST_ECHO_H

/**
 * @file
 * A neutral library a language's tests load through its host: bytes functions, a definition that counts when its binary
 * closes, and tables that are not what their text says. It is a test library only, linked into nothing the standard ships.
 */

#include <stddef.h>
#include <stdint.h>

#include "weivel/core.h"

#if defined(_WIN32)
#if defined(ECHO_BUILDING)
#define ECHO_API __declspec(dllexport)
#else
#define ECHO_API __declspec(dllimport)
#endif
#else
#define ECHO_API __attribute__((visibility("default")))
#endif

#ifdef __cplusplus
extern "C" {
#endif

/*
 * The bytes functions. Each answers a status and a body the caller frees with echo_release: 0 with the body asked for,
 * 1 with an English text saying why it refused, 2 with no body when memory ran out.
 */

/** Answers 0 and a copy of the input's bytes. */
ECHO_API int32_t echo_echo(const uint8_t *input, size_t input_length, uint8_t **output, size_t *output_length);

/** Refuses whatever it is given: answers 1 and a text saying so. */
ECHO_API int32_t echo_fail(const uint8_t *input, size_t input_length, uint8_t **output, size_t *output_length);

/** Answers 0 and two bytes that are not UTF-8, so a binding can prove it refuses to read them as text. */
ECHO_API int32_t echo_garbage(const uint8_t *input, size_t input_length, uint8_t **output, size_t *output_length);

/**
 * Answers 0 and 8 bytes holding, in the platform's byte order, the address of the input it was handed, so a binding
 * can prove whether its caller's bytes reached the library without a copy.
 */
ECHO_API int32_t echo_where(const uint8_t *input, size_t input_length, uint8_t **output, size_t *output_length);

/**
 * Answers 0 and 8 bytes holding, in the platform's byte order, how many non-NULL bodies echo_release has freed so
 * far, so a binding can prove it releases every body it was answered. A read counts itself: the body it answers is
 * counted once released, so two reads in a row, each released, differ by one.
 *
 * @implNote The count is kept without synchronisation and stays so, so it may be read only while no other thread
 * releases: a test that releases from several threads must not assert on it.
 */
ECHO_API int32_t echo_released(const uint8_t *input, size_t input_length, uint8_t **output, size_t *output_length);

/** Frees a body any call answered; NULL is a no-op. */
ECHO_API void echo_release(uint8_t *buffer);

/** What echo_definition's `echo` answers. First shape ends at `length`. */
typedef struct echo_answer {
    uint32_t size;
    /** A copy of the input's bytes. */
    const uint8_t *bytes;
    size_t length;
} echo_answer;

/** Where the library counts, a `uint64_t` of the caller's under a name of its own. */
typedef struct echo_unloads echo_unloads;

/** Echoes, and counts when its binary closes. First shape ends at `count_unloads`. @revision 1 */
typedef struct echo_definition {
    uint32_t size;
    void *context;
    /**
     * Answers the input's bytes.
     *
     * @param answer the consumer's empty answer, which `release` frees. Required.
     * @return OK; MALFORMED for any context but the definition's own, a NULL `answer` or one below its first shape;
     *     OUT_OF_MEMORY.
     */
    weivel_status (*echo)(void *context, const uint8_t *input, size_t length, echo_answer *answer);
    /** Frees what `echo` answered; NULL and an empty answer are a no-op. */
    void (*release)(void *context, echo_answer *answer);
    /**
     * Hands the library a counter it adds one to when its binary is closed. A binary keeps nothing once closed, so the
     * count lives in the caller's memory, which must outlive the binary (process exit closes it too), and a binary loaded
     * again counts nothing until it is handed a counter.
     *
     * @param unloads the address of the caller's `uint64_t`. Optional; NULL stops counting.
     */
    void (*count_unloads)(void *context, echo_unloads *unloads);
} echo_definition;

/** Answers one static echo_definition, the same on every call, living until the library is unloaded. */
ECHO_API const void *echo_service_definition(void);

/**
 * A second echo_definition, a struct of its own beside echo_service_definition's with the same operations and
 * context, so a library can declare two such services and a host can prove it closes the binary only once both are
 * released.
 */
ECHO_API const void *echo_other_service_definition(void);

/**
 * A definition of one operation, whose table is answered at its size, a byte below it and a byte above it.
 * First shape ends at `nothing`. @revision 1
 */
typedef struct echo_small {
    uint32_t size;
    void *context;
    /** Answers OK. */
    weivel_status (*nothing)(void *context);
} echo_small;

/** An echo_small whose `size` is what its text comes to, so a host loads it. */
ECHO_API const void *echo_small_definition(void);

/** An echo_small whose `size` is one byte below what its text comes to, so a host refuses the load. */
ECHO_API const void *echo_one_byte_short_definition(void);

/** An echo_small whose `size` is one byte above what its text comes to, so a host refuses the load. */
ECHO_API const void *echo_one_byte_long_definition(void);

/** Answers NULL for an echo_small, so a host refuses the load. */
ECHO_API const void *echo_null_definition(void);

/* The texts, one for each set of tables a declaration can name. Each calls its contract `echo`. */

/** `echo`, answered by echo_service_definition. */
ECHO_API const char *echo_contracts(void);

/** `echo` as echo_contracts, and `echo-other`, answered by echo_other_service_definition. */
ECHO_API const char *echo_both_contracts(void);

/** `echo`, answered by echo_small_definition. */
ECHO_API const char *echo_small_contracts(void);

/** `echo`, answered by echo_one_byte_short_definition. */
ECHO_API const char *echo_short_contracts(void);

/** `echo`, answered by echo_one_byte_long_definition. */
ECHO_API const char *echo_long_contracts(void);

/** `echo`, answered by echo_null_definition. */
ECHO_API const char *echo_null_contracts(void);

#ifdef __cplusplus
}
#endif

#endif
