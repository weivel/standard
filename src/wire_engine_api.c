#include "wire_engine_internal.h"

/**
 * @file
 * The calls that hand a binding a C definition for a reference, and those of a binding's own objects and calls in the
 * staged form, which this version of the engine does not serve yet: each answers REFUSED.
 */

engine_mirror *engine_mirror_of(engine *engine, uint64_t id);
engine_outcome engine_mirror_stand_in(engine *engine, engine_mirror *mirror, const void **definition);

static engine_stand_in *stand_in_of_reference(engine *engine, uint64_t reference) {
    engine_stand_in *stand_in;
    weivel_standard_lock_acquire(engine->counts);
    for (stand_in = engine->kept_stand_ins; stand_in != NULL && stand_in->reference != reference;
         stand_in = stand_in->next_kept) {
    }
    weivel_standard_lock_release(engine->counts);
    return stand_in;
}

engine_outcome engine_stand_in_call_api(weivel_standard_wire_engine *handle, uint64_t reference,
                                        const void **definition) {
    engine *engine = ENGINE_OF(handle);
    engine_mirror *mirror;
    engine_stand_in *stand_in;
    if (engine == NULL || definition == NULL || reference == 0) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    mirror = engine_mirror_of(engine, reference);
    if (mirror != NULL) {
        return engine_mirror_stand_in(engine, mirror, definition);
    }
    stand_in = stand_in_of_reference(engine, reference);
    if (stand_in == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    *definition = stand_in->definition;
    return WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}
