#ifndef WEIVEL_STANDARD_DESCRIPTIONS_H
#define WEIVEL_STANDARD_DESCRIPTIONS_H

/**
 * @file
 * The descriptions of the standard's definitions that a program makes for each plugin at run time, as
 * `weivel/description.h` defines a description, read from the text the standard carries. Whoever makes such a table, or
 * hands one out beside its description, takes the description from here. Each answers one that lives until the library
 * is unloaded, or NULL when memory ran out reading the text, the one way it can fail, since
 * the tests of every build read it. The five are read at once, so when one is there all are,
 * and after a NULL the next call tries again.
 *
 * A library serving one of the standard's services carries the contract in its own text, copied whole with
 * weivel-describe from the standard's header.
 */

#include "weivel/description.h"
#include "weivel/standard_api.h"

/** weivel_standard_config, `weivel/services.h`. */
WEIVEL_STANDARD_API const weivel_standard_description *weivel_standard_config_description(void);
/** weivel_standard_secrets, `weivel/services.h`. */
WEIVEL_STANDARD_API const weivel_standard_description *weivel_standard_secrets_description(void);
/** weivel_standard_paths, `weivel/services.h`. */
WEIVEL_STANDARD_API const weivel_standard_description *weivel_standard_paths_description(void);
/** weivel_standard_log, `weivel/services.h`. */
WEIVEL_STANDARD_API const weivel_standard_description *weivel_standard_log_description(void);
/**
 * weivel_standard_events, `weivel/events.h`, nesting the listener a plugin hands in. The event bus serves every
 * plugin's events (`weivel/event_bus.h`), and makes each plugin's definition at run time.
 */
WEIVEL_STANDARD_API const weivel_standard_description *weivel_standard_events_description(void);

#endif
