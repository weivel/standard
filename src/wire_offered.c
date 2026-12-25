#include "report.h"
#include "sized.h"

#include "weivel/wire.h"

#include <string.h>

static const weivel_standard_described_type *type_named(const weivel_standard_description *description,
                                                        const char *name) {
    size_t at;
    for (at = 0; at < description->type_count; at++) {
        if (strcmp(description->types[at].name, name) == 0) {
            return &description->types[at];
        }
    }
    return NULL;
}

static int begins_with_its_size(const weivel_standard_described_type *type) {
    return type->member_count > 0 && type->members[0].offset == 0 &&
           type->members[0].kind == WEIVEL_STANDARD_DESCRIBED_U32 && strcmp(type->members[0].name, "size") == 0;
}

/** How many bytes of the definition its caller declares: its `size`, or the whole struct when it carries none. */
static size_t declared_bytes(const weivel_standard_described_type *type, const void *definition) {
    return begins_with_its_size(type) ? weivel_standard_sized_size(definition) : type->size;
}

weivel_status weivel_standard_wire_offered(const weivel_standard_description *description, const void *definition,
                                           uint8_t *mask, size_t mask_length) {
    weivel_standard_description own;
    const weivel_standard_described_type *type;
    size_t declared;
    size_t at;
    weivel_status status = weivel_standard_description_check(description, NULL);
    if (definition == NULL || mask == NULL || status != WEIVEL_STATUS_OK) {
        return status == WEIVEL_STATUS_OUT_OF_MEMORY ? status : WEIVEL_STATUS_MALFORMED;
    }
    weivel_standard_sized_read(&own, sizeof own, description);
    type = type_named(&own, own.definition);
    declared = declared_bytes(type, definition);
    if (mask_length != (own.operation_count + 7) / 8 || declared < type->first_shape) {
        return WEIVEL_STATUS_MALFORMED;
    }
    memset(mask, 0, mask_length);
    for (at = 0; at < own.operation_count; at++) {
        size_t offset = own.operations[at].offset;
        void (*function)(void) = NULL;
        if (offset + sizeof function > declared || offset + sizeof function > type->size) {
            continue;
        }
        memcpy(&function, (const unsigned char *)definition + offset, sizeof function);
        if (function != NULL) {
            mask[at / 8] = (uint8_t)(mask[at / 8] | (1u << (at % 8)));
        }
    }
    return WEIVEL_STATUS_OK;
}
