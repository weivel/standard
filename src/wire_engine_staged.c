#include "wire_engine_internal.h"

engine_outcome engine_adopt_call(weivel_standard_wire_engine *handle, const weivel_standard_wire_engine_adoption *adoption,
                                 uint64_t *reference, uint64_t *generation) {
    (void)adoption;
    (void)reference;
    (void)generation;
    return handle == NULL ? WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED : WEIVEL_STANDARD_WIRE_ENGINE_REFUSED;
}

engine_outcome engine_call_call(weivel_standard_wire_engine *handle, weivel_standard_wire_engine_area *area,
                                uint64_t target, uint32_t operation, uint64_t *call) {
    (void)area;
    (void)target;
    (void)operation;
    (void)call;
    return handle == NULL ? WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED : WEIVEL_STANDARD_WIRE_ENGINE_REFUSED;
}

engine_outcome engine_invoke_call(weivel_standard_wire_engine *handle, weivel_standard_wire_engine_area *area,
                                  const void *definition, const weivel_standard_description *description,
                                  uint32_t operation, uint64_t *call) {
    (void)area;
    (void)definition;
    (void)description;
    (void)operation;
    (void)call;
    return handle == NULL ? WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED : WEIVEL_STANDARD_WIRE_ENGINE_REFUSED;
}

engine_outcome engine_answer_call(weivel_standard_wire_engine *handle, weivel_standard_wire_engine_area *area,
                                  uint64_t call, uint32_t status) {
    (void)area;
    (void)call;
    (void)status;
    return handle == NULL ? WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED : WEIVEL_STANDARD_WIRE_ENGINE_REFUSED;
}

engine_outcome engine_release_call(weivel_standard_wire_engine *handle, uint64_t reference, uint32_t *pending) {
    (void)reference;
    (void)pending;
    return handle == NULL ? WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED : WEIVEL_STANDARD_WIRE_ENGINE_REFUSED;
}

engine_outcome engine_description_call(weivel_standard_wire_engine *handle, uint64_t reference,
                                       const weivel_standard_description **description) {
    (void)reference;
    (void)description;
    return handle == NULL ? WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED : WEIVEL_STANDARD_WIRE_ENGINE_REFUSED;
}
