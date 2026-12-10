#ifndef WEIVEL_STANDARD_WIRE_ENDPOINT_INTERNAL_H
#define WEIVEL_STANDARD_WIRE_ENDPOINT_INTERNAL_H

#include "weivel/wire_endpoint.h"

#include <stddef.h>

#define WIRE_ENDPOINT_BUFFER_FIRST_SHAPE (offsetof(weivel_standard_wire_buffer, capacity) + sizeof(size_t))

/**
 * weivel_standard_wire_connect, its handshake speaking `version`, so a test can speak a version the library does
 * not.
 */
weivel_standard_wire_outcome weivel_standard_wire_connect_speaking(const char *endpoint, uint32_t version,
                                                                   const weivel_standard_wire_session *session,
                                                                   weivel_standard_wire_connection **connection,
                                                                   weivel_standard_refusal *refusal);

#endif
