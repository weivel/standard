#ifndef WEIVEL_STANDARD_TEST_WIRE_FILLED_LISTENER_H
#define WEIVEL_STANDARD_TEST_WIRE_FILLED_LISTENER_H

#include "weivel/wire_endpoint.h"

#include <stddef.h>

/** More connections than any system holds for a listener that accepts none. */
#define FILLING_MOST 64

/** A listener that accepts nothing, and the connections that fill it, so the next one finds it busy. */
typedef struct filled_listener {
    weivel_standard_wire_listener *listener;
    weivel_standard_wire_connection *connections[FILLING_MOST];
    size_t count;
    /** What the first connection too many was answered. */
    weivel_standard_wire_outcome refused_as;
} filled_listener;

void fill_listener_at(const char *endpoint, filled_listener *filled);
void empty_listener(filled_listener *filled);

#endif
