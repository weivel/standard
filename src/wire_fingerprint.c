#include "hmac.h"
#include "report.h"
#include "wire_canonical.h"

#include "weivel/wire.h"

#include <string.h>

/** The domain the fingerprint's hash is taken in, so no other hash of the same bytes can stand for it. */
static const char FINGERPRINT_LABEL[] = "weivel.wire.fingerprint.2";

static int hash_bytes(void *context, const void *bytes, size_t length) {
    weivel_standard_sha256_add(context, bytes, length);
    return 1;
}

/** The fingerprint of a description the check passed; 0 when one of its names cannot cross. */
static int fingerprint_of(const weivel_standard_description *description,
                          uint8_t out[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES]) {
    weivel_standard_sha256_context context;
    wire_canonical_sink sink;
    weivel_standard_sha256_begin(&context);
    weivel_standard_sha256_add(&context, FINGERPRINT_LABEL, sizeof FINGERPRINT_LABEL);
    sink.context = &context;
    sink.put = hash_bytes;
    if (weivel_standard_wire_canonical_emit(description, 0, &sink) != WIRE_CANONICAL_DONE) {
        return 0;
    }
    weivel_standard_sha256_finish(&context, out);
    return 1;
}

weivel_status weivel_standard_wire_fingerprint(const weivel_standard_description *description,
                                               uint8_t out[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES],
                                               weivel_standard_refusal *refusal) {
    weivel_status status;
    if (refusal != NULL && weivel_standard_refusal_is_unusable(refusal)) {
        return WEIVEL_STATUS_MALFORMED;
    }
    if (out == NULL) {
        return weivel_standard_refuse_call(refusal, "where to write the fingerprint is NULL",
                                           "pass 32 bytes to write it into");
    }
    status = weivel_standard_description_check(description, refusal);
    if (status != WEIVEL_STATUS_OK) {
        return status;
    }
    if (!fingerprint_of(description, out)) {
        return weivel_standard_refuse_call(refusal, "a name of the description holds NUL or ill-formed UTF-8",
                                           "name every type, member, operation and parameter in UTF-8");
    }
    return WEIVEL_STATUS_OK;
}

weivel_status weivel_standard_wire_descriptions_equal(const weivel_standard_description *first,
                                                      const weivel_standard_description *second, int *equal) {
    uint8_t first_print[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES];
    uint8_t second_print[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES];
    weivel_status status;
    if (equal == NULL) {
        return WEIVEL_STATUS_MALFORMED;
    }
    *equal = 0;
    status = weivel_standard_wire_fingerprint(first, first_print, NULL);
    if (status == WEIVEL_STATUS_OK) {
        status = weivel_standard_wire_fingerprint(second, second_print, NULL);
    }
    if (status == WEIVEL_STATUS_OK) {
        *equal = memcmp(first_print, second_print, sizeof first_print) == 0;
    }
    return status;
}
