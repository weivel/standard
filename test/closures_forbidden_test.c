#include "check.h"
#include "weivel/closures.h"
#include "wire/probe.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

static weivel_status answers_nothing(void *context, size_t operation, void **arguments) {
    (void)context;
    (void)operation;
    (void)arguments;
    return WEIVEL_STATUS_OK;
}

/** Arbitrary Code Guard, turned on before any closure was made, so libffi holds no executable page to reuse. */
static int forbid_dynamic_code(void) {
    PROCESS_MITIGATION_DYNAMIC_CODE_POLICY policy;
    memset(&policy, 0, sizeof policy);
    policy.ProhibitDynamicCode = 1;
    return SetProcessMitigationPolicy(ProcessDynamicCodePolicy, &policy, sizeof policy) != 0;
}

int main(void) {
    weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
    weivel_standard_closures *made = NULL;
    const void *definition = NULL;
    if (!forbid_dynamic_code()) {
        fprintf(stderr, "closures_forbidden_test: Arbitrary Code Guard could not be turned on\n");
        return 1;
    }
    CHECK(weivel_standard_closures_make(wire_probe_description(), answers_nothing, NULL, &refusal, &made,
                                        &definition) == WEIVEL_STATUS_REFUSED);
    CHECK(made == NULL && definition == NULL);
    CHECK(refusal.code == WEIVEL_STANDARD_REFUSAL_PLATFORM_REFUSED);
    check_text(refusal.path, "", "the refusal's path");
    CHECK(refusal.detail != NULL && strstr(refusal.detail, "Arbitrary Code Guard") != NULL);
    weivel_standard_refusal_release(&refusal);
    return check_summary("closures_forbidden_test");
}
