#include "wire_engine_internal.h"

/**
 * @file
 * The calls of a binding's own objects and calls in the staged form (spec 10.3).
 */

static int is_area(const weivel_standard_wire_engine_area *area) {
    return area != NULL && area->size >= offsetof(weivel_standard_wire_engine_area, out_length) + sizeof(size_t) &&
           (area->in != NULL || area->in_capacity == 0);
}

engine_outcome engine_adopt_call(weivel_standard_wire_engine *handle, const weivel_standard_wire_engine_adoption *adoption,
                                 uint64_t *reference, uint64_t *generation) {
    engine *engine = ENGINE_OF(handle);
    if (engine == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    if (adoption == NULL || adoption->size < offsetof(weivel_standard_wire_engine_adoption, handle_type) +
                                                 sizeof adoption->handle_type ||
        reference == NULL || generation == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    return engine_adopt(engine, adoption, reference, generation);
}

engine_outcome engine_call_call(weivel_standard_wire_engine *handle, weivel_standard_wire_engine_area *area,
                                uint64_t target, uint32_t operation, uint64_t within, uint64_t *call) {
    engine *engine = ENGINE_OF(handle);
    if (engine == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    if (!is_area(area) || call == NULL || target == 0) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    return engine_staged_call(engine, area, target, operation, within, call);
}

engine_outcome engine_invoke_call(weivel_standard_wire_engine *handle, weivel_standard_wire_engine_area *area,
                                  const void *definition, const weivel_standard_description *description,
                                  uint32_t operation, uint64_t *call) {
    engine *engine = ENGINE_OF(handle);
    if (engine == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    if (!is_area(area) || call == NULL || description == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    return engine_host_invoke(engine, area, definition, description, operation, call);
}

engine_outcome engine_answer_call(weivel_standard_wire_engine *handle, weivel_standard_wire_engine_area *area,
                                  uint64_t call, uint32_t status) {
    engine *engine = ENGINE_OF(handle);
    if (engine == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    if (area != NULL && !is_area(area)) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    return engine_host_answer(engine, area, call, status);
}

engine_outcome engine_release_call(weivel_standard_wire_engine *handle, uint64_t reference, uint32_t *pending) {
    engine *engine = ENGINE_OF(handle);
    engine_outcome outcome;
    if (engine == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    outcome = engine_reference_release(engine, reference);
    if (pending != NULL) {
        *pending = engine_pending(engine);
    }
    return outcome;
}

engine_outcome engine_description_call(weivel_standard_wire_engine *handle, uint64_t reference,
                                       const weivel_standard_description **description) {
    engine *engine = ENGINE_OF(handle);
    if (engine == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    if (description == NULL) {
        return WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED;
    }
    return engine_reference_description(engine, reference, description);
}
