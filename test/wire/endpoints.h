#ifndef WEIVEL_STANDARD_TEST_WIRE_ENDPOINTS_H
#define WEIVEL_STANDARD_TEST_WIRE_ENDPOINTS_H

/**
 * @file
 * What the transport's tests share: a private directory or pipe prefix for fresh endpoints, sessions, listening, and
 * a raw connection that speaks no handshake at all, as a hostile or careless process of the same user would.
 */

#include "weivel/wire.h"
#include "weivel/wire_endpoint.h"

#include <stddef.h>
#include <stdint.h>

extern const uint8_t TEST_SECRET[33];
extern const uint8_t TEST_WRONG_SECRET[33];

/** Makes the directory endpoints live in, on POSIX one of mode 0700; 0 when it cannot. */
int endpoints_begin(void);
void endpoints_end(void);
/** The directory endpoints live in, on POSIX. */
const char *endpoints_directory(void);
void fresh_endpoint(char *endpoint, size_t capacity);

/** A session over `secret`, its length the secret's less the NUL, and a deadline of `milliseconds`, 0 the default. */
weivel_standard_wire_session session_of(const uint8_t *secret, size_t secret_length, uint32_t milliseconds);

/** Listens, failing the run when it cannot. */
weivel_standard_wire_listener *listen_at(const char *endpoint);

/** An endpoint a connect must not trust: a pipe that lets nobody in, or a path in a directory others can reach. */
typedef struct untrusted_endpoint {
    char endpoint[600];
#if defined(_WIN32)
    void *pipe;
#else
    char directory[560];
#endif
} untrusted_endpoint;

/** 0 when it cannot be made. */
int make_untrusted_endpoint(untrusted_endpoint *made);
void remove_untrusted_endpoint(untrusted_endpoint *made);

weivel_standard_wire_buffer empty_buffer(void);

/** A connection made with the platform's own calls, checking nothing and sending nothing; 0 when it fails. */
typedef struct raw_connection {
#if defined(_WIN32)
    void *pipe;
#else
    int socket;
#endif
} raw_connection;

int raw_connect(const char *endpoint, raw_connection *connection);
/** Reads what arrives within `milliseconds`, up to `capacity` bytes; how many came. */
size_t raw_read(raw_connection *connection, uint8_t *bytes, size_t capacity, unsigned milliseconds);
int raw_write(raw_connection *connection, const uint8_t *bytes, size_t length);
void raw_close(raw_connection *connection);

#endif
