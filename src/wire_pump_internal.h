#ifndef WEIVEL_STANDARD_WIRE_PUMP_INTERNAL_H
#define WEIVEL_STANDARD_WIRE_PUMP_INTERNAL_H

#include "weivel/wire_pump.h"

/** Where the pump calls `pump_pause_at`: a connection opened and started, the pump's lock let go. */
#define PUMP_PAUSE_OPENED 1
/** A stop told the engine of a connection's end, its transport not interrupted yet. */
#define PUMP_PAUSE_STOPPED 2

/**
 * NULL unless a test sets it: called at each pause point, so a test can act inside a window no record marks. Set only
 * while no pump runs.
 */
extern void (*pump_pause_at)(weivel_standard_wire_pump *pump, int point);

#endif
