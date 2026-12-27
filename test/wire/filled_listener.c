#include "filled_listener.h"

#include "endpoints.h"
#include "wire_endpoint_internal.h"

#include <string.h>

#define FILLING_MILLISECONDS 100u

void fill_listener_at(const char *endpoint, filled_listener *filled) {
    memset(filled, 0, sizeof *filled);
    filled->listener = listen_at(endpoint);
    while (filled->count < FILLING_MOST) {
        filled->refused_as = weivel_standard_wire_connect_unproven(endpoint, FILLING_MILLISECONDS, NULL,
                                                                   &filled->connections[filled->count], NULL);
        if (filled->refused_as != WEIVEL_STANDARD_WIRE_DONE) {
            return;
        }
        filled->count++;
    }
}

void empty_listener(filled_listener *filled) {
    while (filled->count > 0) {
        weivel_standard_wire_connection_close(filled->connections[--filled->count]);
    }
    weivel_standard_wire_listener_close(filled->listener);
}
