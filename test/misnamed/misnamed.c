#include "misnamed.h"

static weivel_status nothing(void *context) {
    (void)context;
    return WEIVEL_STATUS_OK;
}

const void *misnamed_table(void) {
    static const misnamed_definition TABLE = {(uint32_t)sizeof(misnamed_definition), 0, nothing};
    return &TABLE;
}
