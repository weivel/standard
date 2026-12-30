#include "hosting.h"

#include "weivel/host.h"

static const weivel_standard_host HOST = {.size = (uint32_t)sizeof(weivel_standard_host)};

const void *hosting_definition(void) {
    return &HOST;
}
