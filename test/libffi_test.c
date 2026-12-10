#include <ffi.h>

#include <stdint.h>

#include "check.h"

typedef struct pair {
    uint32_t first;
    double second;
} pair;

static double mixed(uint32_t a, double b, const char *c, uint64_t d, float e, int64_t f, double g, uint32_t h,
                    double i) {
    return (double)a + b + (double)c[0] + (double)d + (double)e + (double)f + g + (double)h + i;
}

static double sum_pair(pair value, double scale) {
    return ((double)value.first + value.second) * scale;
}

static void check_call_of_nine_mixed_arguments(void) {
    ffi_cif cif;
    ffi_type *types[9] = {&ffi_type_uint32, &ffi_type_double, &ffi_type_pointer, &ffi_type_uint64, &ffi_type_float,
                          &ffi_type_sint64, &ffi_type_double, &ffi_type_uint32, &ffi_type_double};
    uint32_t a = 1;
    double b = 2.5;
    const char *c = "A";
    uint64_t d = 4;
    float e = 0.5f;
    int64_t f = -3;
    double g = 10.25;
    uint32_t h = 7;
    double i = 100.0;
    void *values[9] = {&a, &b, &c, &d, &e, &f, &g, &h, &i};
    double result = 0;
    CHECK(ffi_prep_cif(&cif, FFI_DEFAULT_ABI, 9, &ffi_type_double, types) == FFI_OK);
    ffi_call(&cif, FFI_FN(mixed), &result, values);
    CHECK(result == mixed(a, b, c, d, e, f, g, h, i));
}

static void check_call_with_a_struct_by_value(void) {
    ffi_type *members[3] = {&ffi_type_uint32, &ffi_type_double, NULL};
    ffi_type pair_type;
    ffi_type *types[2] = {&pair_type, &ffi_type_double};
    ffi_cif cif;
    pair value = {3, 0.5};
    double scale = 2.0;
    void *values[2] = {&value, &scale};
    double result = 0;
    pair_type.size = 0;
    pair_type.alignment = 0;
    pair_type.type = FFI_TYPE_STRUCT;
    pair_type.elements = members;
    CHECK(ffi_prep_cif(&cif, FFI_DEFAULT_ABI, 2, &ffi_type_double, types) == FFI_OK);
    ffi_call(&cif, FFI_FN(sum_pair), &result, values);
    CHECK(result == 7.0);
}

typedef double (*closure_signature)(uint32_t, double, uint64_t, double, uint32_t, uint32_t, uint32_t, double);

static void answer_closure(ffi_cif *cif, void *result, void **arguments, void *user_data) {
    double total = *(double *)user_data;
    (void)cif;
    total += (double)*(uint32_t *)arguments[0];
    total += *(double *)arguments[1];
    total += (double)*(uint64_t *)arguments[2];
    total += *(double *)arguments[3];
    total += (double)*(uint32_t *)arguments[4];
    total += (double)*(uint32_t *)arguments[5];
    total += (double)*(uint32_t *)arguments[6];
    total += *(double *)arguments[7];
    *(double *)result = total;
}

static void check_closure_of_eight_mixed_arguments(void) {
    ffi_cif cif;
    ffi_type *types[8] = {&ffi_type_uint32, &ffi_type_double, &ffi_type_uint64, &ffi_type_double,
                          &ffi_type_uint32, &ffi_type_uint32, &ffi_type_uint32, &ffi_type_double};
    void *code = NULL;
    ffi_closure *closure = ffi_closure_alloc(sizeof(ffi_closure), &code);
    double base = 1000.0;
    CHECK(closure != NULL && code != NULL);
    if (closure == NULL || code == NULL) {
        return;
    }
    CHECK(ffi_prep_cif(&cif, FFI_DEFAULT_ABI, 8, &ffi_type_double, types) == FFI_OK);
    CHECK(ffi_prep_closure_loc(closure, &cif, answer_closure, &base, code) == FFI_OK);
    {
        closure_signature function = (closure_signature)(uintptr_t)code;
        CHECK(function(1, 0.25, 2, 0.5, 3, 4, 5, 0.25) == 1016.0);
    }
    ffi_closure_free(closure);
}

int main(void) {
    check_call_of_nine_mixed_arguments();
    check_call_with_a_struct_by_value();
    check_closure_of_eight_mixed_arguments();
    return check_summary("libffi_test");
}
