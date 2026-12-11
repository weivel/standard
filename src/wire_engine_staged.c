#include "wire_engine_internal.h"

/**
 * @file
 * The calls of a binding's own objects and calls in the staged form (spec 10.3), served to a binding of version 3 and
 * later; a binding of an older version is answered REFUSED, as it was before they were served.
 */

static engine *staged_engine(weivel_standard_wire_engine *handle, engine_outcome *refused) {
    engine *engine = ENGINE_OF(handle);
    if (engine == NULL) {
        *refused = WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
        return NULL;
    }
    if (engine->version < ENGINE_STAGED_VERSION) {
        *refused = WEIVEL_STANDARD_WIRE_ENGINE_REFUSED;
        return NULL;
    }
    return engine;
}

static int is_area(const weivel_standard_wire_engine_area *area) {
    return area != NULL && area->size >= offsetof(weivel_standard_wire_engine_area, out_length) + sizeof(size_t) &&
           (area->in != NULL || area->in_capacity == 0);
}

engine_outcome engine_adopt_call(weivel_standard_wire_engine *handle, const weivel_standard_wire_engine_adoption *adoption,
                                 uint64_t *reference, uint64_t *generation) {
    engine_outcome refused = WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    engine *engine = staged_engine(handle, &refused);
    if (engine == NULL) {
        return refused;
    }
    if (adoption == NULL || adoption->size < offsetof(weivel_standard_wire_engine_adoption, handle_type) +
                                                 sizeof adoption->handle_type ||
        reference == NULL || generation == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    return engine_adopt(engine, adoption, reference, generation);
}

engine_outcome engine_call_call(weivel_standard_wire_engine *handle, weivel_standard_wire_engine_area *area,
                                uint64_t target, uint32_t operation, uint64_t *call) {
    engine_outcome refused = WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    engine *engine = staged_engine(handle, &refused);
    if (engine == NULL) {
        return refused;
    }
    if (!is_area(area) || call == NULL || target == 0) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    return engine_staged_call(engine, area, target, operation, call);
}

engine_outcome engine_invoke_call(weivel_standard_wire_engine *handle, weivel_standard_wire_engine_area *area,
                                  const void *definition, const weivel_standard_description *description,
                                  uint32_t operation, uint64_t *call) {
    engine_outcome refused = WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    engine *engine = staged_engine(handle, &refused);
    if (engine == NULL) {
        return refused;
    }
    if (!is_area(area) || call == NULL || description == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    return engine_host_invoke(engine, area, definition, description, operation, call);
}

engine_outcome engine_answer_call(weivel_standard_wire_engine *handle, weivel_standard_wire_engine_area *area,
                                  uint64_t call, uint32_t status) {
    engine_outcome refused = WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    engine *engine = staged_engine(handle, &refused);
    if (engine == NULL) {
        return refused;
    }
    if (area != NULL && !is_area(area)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    return engine_host_answer(engine, area, call, status);
}

engine_outcome engine_release_call(weivel_standard_wire_engine *handle, uint64_t reference, uint32_t *pending) {
    engine_outcome refused = WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    engine *engine = staged_engine(handle, &refused);
    engine_outcome outcome;
    if (engine == NULL) {
        return refused;
    }
    outcome = engine_reference_release(engine, reference);
    if (pending != NULL) {
        *pending = engine_pending(engine);
    }
    return outcome;
}

engine_outcome engine_description_call(weivel_standard_wire_engine *handle, uint64_t reference,
                                       const weivel_standard_description **description) {
    engine_outcome refused = WEIVEL_STANDARD_WIRE_ENGINE_DONE;
    engine *engine = staged_engine(handle, &refused);
    if (engine == NULL) {
        return refused;
    }
    if (description == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    return engine_reference_description(engine, reference, description);
}
