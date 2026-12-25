#include "allocation.h"
#include "check.h"
#include "weivel/contracts.h"

static const char *const SAMPLES[] = {
    "{\"importName\": \"echo\", \"version\": \"1\", \"release\": \"echo_release\", \"services\": ["
    "{\"id\": \"echo\", \"revision\": 1, \"functions\": [{\"name\": \"repeat\", \"symbol\": \"echo_repeat\","
    " \"kind\": \"bytes\","
    " \"context\": [\"home\"]}]},"
    "{\"id\": \"other\", \"revision\": 1, \"functions\": [{\"name\": \"a\", \"symbol\": \"a\", \"kind\": \"bytes\"},"
    " {\"name\": \"b\", \"symbol\": \"b\", \"kind\": \"bytes\"}]}]}",
    "{\"importName\": \"echo\", \"version\": \"1\", \"release\": \"echo_release\", \"services\": ["
    "{\"id\": \"echo\", \"revision\": 1, \"functions\": [{\"name\": \"echo\", \"symbol\": \"echo_echo\", \"kind\":"
    " \"bytes\"}]}]}",
    "{\"importName\": \"echo\", \"version\": \"1\", \"release\": \"r\", \"services\": ["
    "{\"id\": \"echo\", \"revision\": 1, \"functions\": [{\"name\": \"echo\", \"symbol\": \"echo_echo\", \"kind\":"
    " \"json\","
    " \"argument\": true, \"result\": true}]}]}",
    "{\"importName\": \"echo\", \"version\": \"1\", \"services\": ["
    "{\"id\": \"echo\", \"revision\": 1, \"functions\": [{\"name\": \"definition\", \"symbol\": \"echo_definition\","
    " \"kind\": \"definition\"}]}]}",
    "{\"importName\": \"echo\", \"version\": \"1\", \"services\": ["
    "{\"id\": \"echo\", \"revision\": 1, \"functions\": [{\"name\": \"echo\", \"symbol\": \"echo_echo\", \"kind\":"
    " \"bytes\"}]}]}",
    "{\"importName\": \"echo\", \"version\": \"1\", \"release\": \"r\", \"services\": ["
    "{\"id\": \"echo\", \"revision\": 1, \"functions\": [{\"name\": \"echo\", \"symbol\": \"echo_echo\", \"kind\":"
    " \"bytes\"},"
    " {\"name\": \"definition\", \"symbol\": \"echo_definition\", \"kind\": \"definition\"}]}]}",
    "{\"importName\": \"echo\", \"version\": \"1\", \"services\": ["
    "{\"id\": \"echo\", \"revision\": 1, \"functions\": [{\"name\": \"definition\", \"symbol\": \"echo_definition\","
    " \"kind\": \"definition\", \"context\": [\"home\"]}]}]}",
    "{\"importName\": \"echo\", \"version\": \"1\", \"services\": ["
    "{\"id\": \"echo\", \"revision\": 1, \"description\": \"echo_description\", \"functions\": [{\"name\":"
    " \"definition\","
    " \"symbol\": \"echo_definition\", \"kind\": \"definition\"}]},"
    "{\"id\": \"twice\", \"revision\": 1, \"functions\": [{\"name\": \"definition\", \"symbol\":"
    " \"twice_definition\","
    " \"kind\": \"definition\"}]}]}",
    "{\"importName\": \"echo\", \"version\": \"1\", \"services\": ["
    "{\"id\": \"echo\", \"revision\": 1, \"description\": 7, \"functions\": [{\"name\": \"definition\","
    " \"symbol\": \"echo_definition\", \"kind\": \"definition\"}]}]}",
    "{\"importName\": \"echo\", \"version\": \"1\", \"release\": \"r\", \"services\": [{\"id\": \"Echo\"}]}",
    "{\"importName\": \"echo\", \"version\": \"1\", \"services\": ["
    "{\"id\": \"echo\", \"revision\": 1, \"functions\": [{\"name\": \"definition\", \"symbol\": \"echo_definition\","
    " \"kind\": \"definition\"}]}], \"contracts\": ["
    "{\"capability\": \"echo.provider\", \"revision\": 1, \"description\": \"echo_provider_description\"},"
    " {\"capability\": \"echo.listener\", \"revision\": 1, \"description\": \"echo_listener_description\"}]}",
    "{\"importName\": \"echo\", \"version\": \"1\", \"services\": ["
    "{\"id\": \"echo\", \"revision\": 1, \"functions\": [{\"name\": \"definition\", \"symbol\": \"echo_definition\","
    " \"kind\": \"definition\"}]}], \"contracts\": ["
    "{\"capability\": \"echo.provider\", \"revision\": 1, \"description\": \"a\"},"
    " {\"capability\": \"echo.provider\", \"revision\": 1, \"description\": \"b\"}]}",
    ("{\"importName\": \"echo\", \"version\": \"1\", \"contracts\": ["
    "{\"capability\": \"echo.provider\", \"revision\": 1, \"description\": \"echo_provider_description\"}]}"),
    "{\"importName\": \"echo\", \"version\": \"1\", \"services\": []}",
    "{\"importName\": \"echo\", \"version\": \"1\", \"describedBy\": \"echo_contracts\", \"services\": ["
    "{\"id\": \"echo\", \"revision\": 1, \"kind\": \"definition\"}], \"contracts\": ["
    "{\"capability\": \"echo.provider\", \"revision\": 1}], \"madeAtRunTime\": ["
    "{\"id\": \"echo.scope\", \"revision\": 1}]}",
    "{\"importName\": \"echo\", \"version\": \"1\", \"services\": ["
    "{\"id\": \"echo\", \"revision\": 1, \"kind\": \"definition\"}]}",
    "{\"importName\": "};

/** Fails each allocation in turn until a read needs no more, and checks every failure leaves nothing behind. */
static void every_failed_allocation_leaves_nothing(const char *text) {
    uint64_t nth;
    for (nth = 1; nth < 10000; nth++) {
        weivel_standard_library library = WEIVEL_INIT(weivel_standard_library);
        weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
        weivel_status status;
        weivel_standard_memory_fail_at(nth);
        status = weivel_standard_read_library(text, strlen(text), &library, &refusal);
        if (!weivel_standard_memory_failed()) {
            weivel_standard_memory_fail_at(0);
            weivel_standard_library_release(&library);
            weivel_standard_refusal_release(&refusal);
            CHECK(weivel_standard_memory_live_blocks() == 0);
            return;
        }
        weivel_standard_memory_fail_at(0);
        CHECK(status == WEIVEL_STATUS_OUT_OF_MEMORY);
        CHECK(library.storage == NULL && library.services == NULL);
        weivel_standard_refusal_release(&refusal);
        CHECK(weivel_standard_memory_live_blocks() == 0);
    }
    CHECK(0);
}

/** A refusal of the check that cannot be told is OUT_OF_MEMORY, and leaves nothing. */
static void a_check_says_when_memory_runs_out(void) {
    static const weivel_standard_library_service SERVICE = {"echo", NULL, 0, 1, 0};
    weivel_standard_library library = WEIVEL_INIT(weivel_standard_library);
    uint64_t nth;
    int failed = 1;
    library.services = &SERVICE;
    library.service_count = 1;
    for (nth = 1; failed; nth++) {
        weivel_standard_refusal refusal = WEIVEL_INIT(weivel_standard_refusal);
        weivel_status status;
        weivel_standard_memory_fail_at(nth);
        status = weivel_standard_library_check(&library, NULL, &refusal);
        failed = weivel_standard_memory_failed();
        weivel_standard_memory_fail_at(0);
        CHECK(status == (failed ? WEIVEL_STATUS_OUT_OF_MEMORY : WEIVEL_STATUS_REFUSED));
        weivel_standard_refusal_release(&refusal);
        CHECK(weivel_standard_memory_live_blocks() == 0);
    }
    CHECK(nth > 2);
}

int main(void) {
    size_t at;
    for (at = 0; at < sizeof SAMPLES / sizeof SAMPLES[0]; at++) {
        every_failed_allocation_leaves_nothing(SAMPLES[at]);
    }
    a_check_says_when_memory_runs_out();
    return check_summary("library_memory_test");
}
