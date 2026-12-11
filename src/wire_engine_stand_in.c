#include "wire_engine_internal.h"

#include "allocation.h"

#include <string.h>

static const char NOT_HELD[] = "the definition this program handed across is no longer held";
static const char NOT_OFFERED[] = "the definition across does not offer this operation";

static int offers(const engine_stand_in *stand_in, size_t operation) {
    return stand_in->offered == NULL || (stand_in->offered[operation / 8] >> (operation % 8)) & 1u;
}

/** Counts a call in while the stand-in is held, as one step under the lock its release takes (S1). */
static int count_call_in(engine_stand_in *stand_in) {
    int held;
    weivel_standard_lock_acquire(stand_in->engine->counts);
    held = stand_in->held != 0;
    if (held) {
        stand_in->calls++;
    }
    weivel_standard_lock_release(stand_in->engine->counts);
    return held;
}

static void count_call_out(engine_stand_in *stand_in) {
    weivel_standard_lock_acquire(stand_in->engine->counts);
    stand_in->calls--;
    weivel_standard_lock_release(stand_in->engine->counts);
    weivel_standard_lock_wake_waiters(stand_in->engine->counts);
}

static weivel_status refuse(engine_stand_in *stand_in, size_t operation, void **arguments, const char *detail) {
    const weivel_standard_described_operation *described = &stand_in->shape->description->operations[operation];
    if (engine_takes_refusal(stand_in->shape, operation)) {
        void *refusal = NULL;
        memcpy(&refusal, arguments[described->parameter_count - 2], sizeof refusal);
        engine_fill_refusal(stand_in->shape, operation, refusal, detail);
    }
    return WEIVEL_STATUS_REFUSED;
}

/** What every closure of a stand-in runs: the call across, or a refusal once it was let go. */
static void answer_closure(ffi_cif *cif, void *result, void **values, void *user_data) {
    engine_closure_context *context = user_data;
    engine_stand_in *stand_in = context->stand_in;
    size_t operation = context->operation;
    weivel_status status;
    (void)cif;
    if (stand_in->shape->description->operations[operation].returns == (uint32_t)WEIVEL_STANDARD_DESCRIBED_NOTHING) {
        engine_stand_in_call(stand_in, operation, values + 1);
        return;
    }
    if (!offers(stand_in, operation)) {
        status = refuse(stand_in, operation, values + 1, NOT_OFFERED);
    } else if (!count_call_in(stand_in)) {
        status = refuse(stand_in, operation, values + 1, NOT_HELD);
    } else {
        status = engine_stand_in_call(stand_in, operation, values + 1);
        count_call_out(stand_in);
    }
    if (stand_in->shape->description->operations[operation].returns == (uint32_t)WEIVEL_STANDARD_DESCRIBED_STATUS) {
        *(ffi_arg *)result = (ffi_arg)(int)status;
    }
}

static int make_closure(engine_stand_in *stand_in, size_t operation) {
    void *code = NULL;
    ffi_closure *closure = ffi_closure_alloc(sizeof(ffi_closure), &code);
    if (closure == NULL) {
        return 0;
    }
    stand_in->closures[operation] = closure;
    stand_in->contexts[operation].stand_in = stand_in;
    stand_in->contexts[operation].operation = operation;
    if (ffi_prep_closure_loc(closure, &stand_in->shape->signatures[operation].cif, answer_closure,
                             &stand_in->contexts[operation], code) != FFI_OK) {
        return 0;
    }
    memcpy((char *)stand_in->definition + stand_in->shape->description->operations[operation].offset, &code,
           sizeof code);
    return 1;
}

static void free_stand_in(engine_stand_in *stand_in) {
    size_t at;
    for (at = 0; stand_in->closures != NULL && at < stand_in->shape->operation_count; at++) {
        if (stand_in->closures[at] != NULL) {
            ffi_closure_free(stand_in->closures[at]);
        }
    }
    for (at = 0; at < stand_in->kept_count; at++) {
        weivel_standard_wire_storage_release(stand_in->kept[at]);
    }
    weivel_standard_memory_release(stand_in->kept);
    weivel_standard_memory_release(stand_in->closures);
    weivel_standard_memory_release(stand_in->contexts);
    weivel_standard_memory_release(stand_in->offered);
    weivel_standard_memory_release(stand_in->definition);
    while (stand_in->holdings != NULL) {
        engine_holding *holding = stand_in->holdings;
        stand_in->holdings = holding->next;
        weivel_standard_memory_release(holding);
    }
    weivel_standard_memory_release(stand_in);
}

static int lay_out(engine_stand_in *stand_in) {
    const weivel_standard_described_type *type = stand_in->shape->definition;
    size_t operations = stand_in->shape->operation_count;
    size_t at;
    uint32_t size = (uint32_t)type->size;
    stand_in->definition = weivel_standard_memory_allocate_zeroed(1, type->size < 8 ? 8 : type->size);
    stand_in->closures = weivel_standard_memory_allocate_zeroed(operations == 0 ? 1 : operations, sizeof(void *));
    stand_in->contexts = weivel_standard_memory_allocate_zeroed(operations == 0 ? 1 : operations,
                                                                sizeof *stand_in->contexts);
    if (stand_in->definition == NULL || stand_in->closures == NULL || stand_in->contexts == NULL) {
        return 0;
    }
    memcpy(stand_in->definition, &size, sizeof size);
    if (stand_in->shape->context_offset != SIZE_MAX) {
        memcpy((char *)stand_in->definition + stand_in->shape->context_offset, &stand_in, sizeof stand_in);
    }
    for (at = 0; at < operations; at++) {
        if (!make_closure(stand_in, at)) {
            return 0;
        }
    }
    return 1;
}

/** Counts a stand-in against the program's bound of those kept until destroy; 0 past it. */
static int keep(engine *engine, engine_stand_in *stand_in) {
    int kept = 0;
    weivel_standard_lock_acquire(engine->counts);
    if (engine->kept_stand_in_count < engine->bounds.kept_stand_ins) {
        stand_in->next_kept = engine->kept_stand_ins;
        engine->kept_stand_ins = stand_in;
        engine->kept_stand_in_count++;
        kept = 1;
    }
    weivel_standard_lock_release(engine->counts);
    return kept;
}

engine_stand_in *engine_stand_in_make(engine *engine, engine_shape *shape, uint32_t backend,
                                      const uint8_t *offered) {
    engine_stand_in *stand_in = weivel_standard_memory_allocate_zeroed(1, sizeof *stand_in);
    size_t mask_length = (shape->operation_count + 7) / 8;
    if (stand_in == NULL) {
        return NULL;
    }
    stand_in->engine = engine;
    stand_in->shape = shape;
    stand_in->backend = backend;
    stand_in->held = 1;
    if (offered != NULL && mask_length > 0) {
        stand_in->offered = weivel_standard_memory_allocate(mask_length);
        if (stand_in->offered == NULL) {
            free_stand_in(stand_in);
            return NULL;
        }
        memcpy(stand_in->offered, offered, mask_length);
    }
    if (!lay_out(stand_in) || !keep(engine, stand_in)) {
        free_stand_in(stand_in);
        return NULL;
    }
    return stand_in;
}

void engine_stand_in_let_go(engine_stand_in *stand_in) {
    weivel_standard_lock_acquire(stand_in->engine->counts);
    stand_in->held = 0;
    weivel_standard_lock_release(stand_in->engine->counts);
}

void engine_stand_ins_free(engine *engine) {
    while (engine->kept_stand_ins != NULL) {
        engine_stand_in *stand_in = engine->kept_stand_ins;
        engine->kept_stand_ins = stand_in->next_kept;
        free_stand_in(stand_in);
    }
    engine->kept_stand_in_count = 0;
}

int engine_stand_in_owns(engine *engine, const void *definition, engine_stand_in **found) {
    engine_stand_in *stand_in;
    weivel_standard_lock_acquire(engine->counts);
    for (stand_in = engine->kept_stand_ins; stand_in != NULL && stand_in->definition != definition;
         stand_in = stand_in->next_kept) {
    }
    weivel_standard_lock_release(engine->counts);
    if (found != NULL) {
        *found = stand_in;
    }
    return stand_in != NULL;
}

int engine_is_stand_in_call(weivel_standard_wire_engine *handle, const void *definition) {
    engine *engine = ENGINE_OF(handle);
    return engine != NULL && definition != NULL && engine_stand_in_owns(engine, definition, NULL);
}
