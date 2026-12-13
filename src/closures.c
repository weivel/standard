#include "closures_internal.h"

#if defined(_WIN32)
#if !defined(_WIN32_WINNT) || _WIN32_WINNT < 0x0602
#undef _WIN32_WINNT
#define _WIN32_WINNT 0x0602
#endif
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <errno.h>
#endif

#include "allocation.h"
#include "report.h"

#include <limits.h>
#include <stdint.h>
#include <string.h>

typedef struct closure_slot {
    weivel_standard_closures *made;
    size_t operation;
} closure_slot;

struct weivel_standard_closures {
    void *definition;
    ffi_closure **closures;
    closure_slot *slots;
    size_t operation_count;
    weivel_standard_closures_call call;
    void *context;
    weivel_standard_signature *owned_signatures;
};

static const char EXECUTABLE_FORBIDDEN[] =
    "the system forbids this process the executable memory a closure needs, as Windows' Arbitrary Code Guard does";
static const char EXECUTABLE_FORBIDDEN_FIX[] =
    "lift the policy forbidding dynamic code for this process, or serve the definition without closures";
static const char SIGNATURE_REFUSED[] = "libffi cannot make the call of one of the description's operations here";
static const char SIGNATURE_REFUSED_FIX[] = "describe operations whose parameters libffi passes on this platform";

#ifdef WEIVEL_STANDARD_TESTING
static int64_t live_closures;

int64_t weivel_standard_closures_live(void) {
    return live_closures;
}
#endif

#if defined(_WIN32)
static int forbids_executable_memory(void) {
    PROCESS_MITIGATION_DYNAMIC_CODE_POLICY policy;
    memset(&policy, 0, sizeof policy);
    return GetProcessMitigationPolicy(GetCurrentProcess(), ProcessDynamicCodePolicy, &policy, sizeof policy) &&
           policy.ProhibitDynamicCode;
}
#endif

/**
 * A closure from libffi; NULL with `*forbidden` set when the system refused it executable memory rather than memory
 * ran out, as far as the platform tells the two apart.
 */
static ffi_closure *allocate_closure(void **code, int *forbidden) {
    ffi_closure *closure;
#if !defined(_WIN32)
    errno = 0;
#endif
    closure = ffi_closure_alloc(sizeof(ffi_closure), code);
    if (closure == NULL) {
#if defined(_WIN32)
        *forbidden = forbids_executable_memory();
#else
        *forbidden = errno == EPERM || errno == EACCES;
#endif
        return NULL;
    }
#ifdef WEIVEL_STANDARD_TESTING
    live_closures++;
#endif
    return closure;
}

static void free_closure(ffi_closure *closure) {
#ifdef WEIVEL_STANDARD_TESTING
    live_closures--;
#endif
    ffi_closure_free(closure);
}

static ffi_type *size_type(void) {
    return sizeof(size_t) == sizeof(uint64_t) ? &ffi_type_uint64 : &ffi_type_uint32;
}

/** The C type a parameter is passed as: a scalar input as itself, everything else as a pointer. */
static ffi_type *parameter_type(const weivel_standard_described_parameter *parameter) {
    if (parameter->role != (uint32_t)WEIVEL_STANDARD_DESCRIBED_INPUT) {
        return &ffi_type_pointer;
    }
    switch (parameter->kind) {
    case WEIVEL_STANDARD_DESCRIBED_U32:
        return &ffi_type_uint32;
    case WEIVEL_STANDARD_DESCRIBED_U64:
        return &ffi_type_uint64;
    case WEIVEL_STANDARD_DESCRIBED_I64:
        return &ffi_type_sint64;
    case WEIVEL_STANDARD_DESCRIBED_F64:
        return &ffi_type_double;
    case WEIVEL_STANDARD_DESCRIBED_SIZE:
        return size_type();
    default:
        return &ffi_type_pointer;
    }
}

static int prepare_signature(const weivel_standard_described_operation *operation,
                             weivel_standard_signature *signature, int *refused) {
    size_t at;
    ffi_type *returns =
        operation->returns == (uint32_t)WEIVEL_STANDARD_DESCRIBED_STATUS ? &ffi_type_sint : &ffi_type_void;
    if (operation->parameter_count > UINT_MAX) {
        *refused = 1;
        return 0;
    }
    signature->argument_count = operation->parameter_count;
    signature->arguments = weivel_standard_memory_allocate_zeroed(
        operation->parameter_count == 0 ? 1 : operation->parameter_count, sizeof(ffi_type *));
    if (signature->arguments == NULL) {
        return 0;
    }
    for (at = 0; at < operation->parameter_count; at++) {
        signature->arguments[at] = at == 0 ? &ffi_type_pointer : parameter_type(&operation->parameters[at]);
    }
    signature->prepared = ffi_prep_cif(&signature->cif, FFI_DEFAULT_ABI, (unsigned int)operation->parameter_count,
                                       returns, signature->arguments) == FFI_OK;
    *refused = !signature->prepared;
    return signature->prepared;
}

weivel_standard_signature *weivel_standard_signatures_prepare(const weivel_standard_description *description,
                                                              int *refused) {
    size_t count = description->operation_count;
    size_t at;
    weivel_standard_signature *signatures =
        weivel_standard_memory_allocate_zeroed(count == 0 ? 1 : count, sizeof *signatures);
    *refused = 0;
    if (signatures == NULL) {
        return NULL;
    }
    for (at = 0; at < count; at++) {
        if (!prepare_signature(&description->operations[at], &signatures[at], refused)) {
            weivel_standard_signatures_free(signatures, count);
            return NULL;
        }
    }
    return signatures;
}

void weivel_standard_signatures_free(weivel_standard_signature *signatures, size_t count) {
    size_t at;
    for (at = 0; signatures != NULL && at < count; at++) {
        weivel_standard_memory_release(signatures[at].arguments);
    }
    weivel_standard_memory_release(signatures);
}

/** What every closure runs: the callback, handed the arguments after the context, and its status as the result. */
static void run_closure(ffi_cif *cif, void *result, void **values, void *user_data) {
    const closure_slot *slot = user_data;
    const weivel_standard_closures *made = slot->made;
    weivel_status status = made->call(made->context, slot->operation, values + 1);
    if (cif->rtype != &ffi_type_void) {
        *(ffi_arg *)result = (ffi_arg)(int)status;
    }
}

static const weivel_standard_described_type *definition_type(const weivel_standard_description *description) {
    size_t at;
    for (at = 0; at < description->type_count; at++) {
        if (strcmp(description->types[at].name, description->definition) == 0) {
            return &description->types[at];
        }
    }
    return NULL;
}

static const weivel_standard_described_member *context_member(const weivel_standard_described_type *type) {
    size_t at;
    for (at = 0; at < type->member_count; at++) {
        if (type->members[at].kind == (uint32_t)WEIVEL_STANDARD_DESCRIBED_CONTEXT) {
            return &type->members[at];
        }
    }
    return NULL;
}

static weivel_status make_closure(weivel_standard_closures *made, const weivel_standard_description *description,
                                  const weivel_standard_signature *signature, size_t operation,
                                  const char **refused_because) {
    void *code = NULL;
    int forbidden = 0;
    ffi_closure *closure = allocate_closure(&code, &forbidden);
    if (closure == NULL) {
        *refused_because = forbidden ? EXECUTABLE_FORBIDDEN : NULL;
        return forbidden ? WEIVEL_STATUS_REFUSED : WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    made->closures[operation] = closure;
    made->slots[operation].made = made;
    made->slots[operation].operation = operation;
    if (ffi_prep_closure_loc(closure, (ffi_cif *)&signature->cif, run_closure, &made->slots[operation], code) !=
        FFI_OK) {
        *refused_because = SIGNATURE_REFUSED;
        return WEIVEL_STATUS_REFUSED;
    }
    memcpy((char *)made->definition + description->operations[operation].offset, &code, sizeof code);
    return WEIVEL_STATUS_OK;
}

static weivel_status lay_out_struct(weivel_standard_closures *made, const weivel_standard_description *description) {
    const weivel_standard_described_type *type = definition_type(description);
    const weivel_standard_described_member *context;
    size_t operations = description->operation_count;
    uint32_t size;
    if (type == NULL || type->size > UINT32_MAX) {
        return WEIVEL_STATUS_MALFORMED;
    }
    size = (uint32_t)type->size;
    made->definition = weivel_standard_memory_allocate_zeroed(1, type->size < 8 ? 8 : type->size);
    made->closures = weivel_standard_memory_allocate_zeroed(operations == 0 ? 1 : operations, sizeof(void *));
    made->slots = weivel_standard_memory_allocate_zeroed(operations == 0 ? 1 : operations, sizeof *made->slots);
    if (made->definition == NULL || made->closures == NULL || made->slots == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    memcpy(made->definition, &size, sizeof size);
    context = context_member(type);
    if (context != NULL) {
        memcpy((char *)made->definition + context->offset, &made->context, sizeof made->context);
    }
    return WEIVEL_STATUS_OK;
}

weivel_status weivel_standard_closures_lay_out(const weivel_standard_description *description,
                                               const weivel_standard_signature *signatures,
                                               weivel_standard_closures_call call, void *context,
                                               weivel_standard_closures **made, void **definition,
                                               const char **refused_because) {
    weivel_standard_closures *making = weivel_standard_memory_allocate_zeroed(1, sizeof *making);
    const char *because = NULL;
    weivel_status status;
    size_t at;
    if (refused_because != NULL) {
        *refused_because = NULL;
    }
    *made = NULL;
    *definition = NULL;
    if (making == NULL) {
        return WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    making->operation_count = description->operation_count;
    making->call = call;
    making->context = context;
    status = lay_out_struct(making, description);
    for (at = 0; status == WEIVEL_STATUS_OK && at < description->operation_count; at++) {
        status = make_closure(making, description, &signatures[at], at, &because);
    }
    if (status != WEIVEL_STATUS_OK) {
        if (refused_because != NULL) {
            *refused_because = because;
        }
        weivel_standard_closures_release(making);
        return status;
    }
    *made = making;
    *definition = making->definition;
    return WEIVEL_STATUS_OK;
}

/** Fills a PLATFORM_REFUSED refusal for `detail` when one is given; REFUSED, or OUT_OF_MEMORY. */
static weivel_status refuse(weivel_standard_refusal *refusal, const char *detail) {
    weivel_standard_refusal_texts texts = {NULL, NULL, NULL};
    if (refusal == NULL) {
        return WEIVEL_STATUS_REFUSED;
    }
    texts.detail = weivel_standard_format_text("%s", detail);
    texts.fix = weivel_standard_format_text("%s", detail == EXECUTABLE_FORBIDDEN ? EXECUTABLE_FORBIDDEN_FIX
                                                                                 : SIGNATURE_REFUSED_FIX);
    texts.path = weivel_standard_format_text("%s", "");
    return weivel_standard_fill_refusal(refusal, WEIVEL_STANDARD_REFUSAL_PLATFORM_REFUSED, texts)
               ? WEIVEL_STATUS_REFUSED
               : WEIVEL_STATUS_OUT_OF_MEMORY;
}

weivel_status weivel_standard_signature_refuse(weivel_standard_refusal *refusal) {
    return refuse(refusal, SIGNATURE_REFUSED);
}

weivel_status weivel_standard_closures_make(const weivel_standard_description *description,
                                            weivel_standard_closures_call call, void *context,
                                            weivel_standard_refusal *refusal, weivel_standard_closures **made,
                                            const void **definition) {
    weivel_standard_signature *signatures;
    weivel_status status;
    void *laid_out = NULL;
    const char *because = NULL;
    int refused = 0;
    if (made != NULL) {
        *made = NULL;
    }
    if (definition != NULL) {
        *definition = NULL;
    }
    if (description == NULL || call == NULL || made == NULL || definition == NULL) {
        return WEIVEL_STATUS_MALFORMED;
    }
    status = weivel_standard_description_check(description, refusal);
    if (status != WEIVEL_STATUS_OK) {
        return status;
    }
    signatures = weivel_standard_signatures_prepare(description, &refused);
    if (signatures == NULL) {
        return refused ? weivel_standard_signature_refuse(refusal) : WEIVEL_STATUS_OUT_OF_MEMORY;
    }
    status = weivel_standard_closures_lay_out(description, signatures, call, context, made, &laid_out, &because);
    if (status != WEIVEL_STATUS_OK) {
        weivel_standard_signatures_free(signatures, description->operation_count);
        return status == WEIVEL_STATUS_REFUSED ? refuse(refusal, because) : status;
    }
    (*made)->owned_signatures = signatures;
    *definition = laid_out;
    return WEIVEL_STATUS_OK;
}

void weivel_standard_closures_release(weivel_standard_closures *made) {
    size_t at;
    if (made == NULL) {
        return;
    }
    for (at = 0; made->closures != NULL && at < made->operation_count; at++) {
        if (made->closures[at] != NULL) {
            free_closure(made->closures[at]);
        }
    }
    weivel_standard_signatures_free(made->owned_signatures, made->operation_count);
    weivel_standard_memory_release(made->closures);
    weivel_standard_memory_release(made->slots);
    weivel_standard_memory_release(made->definition);
    weivel_standard_memory_release(made);
}
