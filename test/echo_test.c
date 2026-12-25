#include <stddef.h>
#include <string.h>

#include "check.h"
#include "echo/echo.h"
#include "weivel/contracts.h"

typedef struct body {
    int32_t status;
    uint8_t *bytes;
    size_t length;
} body;

typedef int32_t (*echo_call)(const uint8_t *, size_t, uint8_t **, size_t *);

static body call(echo_call function, const char *input) {
    body answered = {99, NULL, 0};
    answered.status = function((const uint8_t *)input, strlen(input), &answered.bytes, &answered.length);
    return answered;
}

static void echo_answers_its_input(void) {
    body answered = call(echo_echo, "hello");
    CHECK(answered.status == 0);
    CHECK(answered.length == 5 && memcmp(answered.bytes, "hello", 5) == 0);
    echo_release(answered.bytes);

    body empty = call(echo_echo, "");
    CHECK(empty.status == 0);
    CHECK(empty.length == 0 && empty.bytes != NULL);
    echo_release(empty.bytes);
}

static void fail_refuses_with_a_text(void) {
    body answered = call(echo_fail, "anything");
    CHECK(answered.status == 1);
    CHECK(answered.length == strlen("echo refused on purpose"));
    CHECK(answered.bytes != NULL && memcmp(answered.bytes, "echo refused on purpose", answered.length) == 0);
    echo_release(answered.bytes);
}

static void garbage_answers_bytes_that_are_not_text(void) {
    body answered = call(echo_garbage, "");
    CHECK(answered.status == 0);
    CHECK(answered.length == 2 && answered.bytes[0] == 0xFF && answered.bytes[1] == 0xFE);
    echo_release(answered.bytes);
    echo_release(NULL);
}

static uint64_t answered_number(echo_call function, const uint8_t *input, size_t input_length) {
    body answered = {99, NULL, 0};
    uint64_t number = 0;
    answered.status = function(input, input_length, &answered.bytes, &answered.length);
    CHECK(answered.status == 0);
    CHECK(answered.length == sizeof number && answered.bytes != NULL);
    if (answered.length == sizeof number && answered.bytes != NULL) {
        memcpy(&number, answered.bytes, sizeof number);
    }
    echo_release(answered.bytes);
    return number;
}

static void where_answers_the_address_it_was_handed(void) {
    static const uint8_t first[] = {1, 2, 3};
    static const uint8_t second[] = {4, 5, 6, 7};
    CHECK(answered_number(echo_where, first, sizeof first) == (uint64_t)(uintptr_t)first);
    CHECK(answered_number(echo_where, second, sizeof second) == (uint64_t)(uintptr_t)second);
    CHECK(answered_number(echo_where, second + 1, 0) == (uint64_t)(uintptr_t)(second + 1));
}

static void released_counts_every_body_released(void) {
    uint64_t before = answered_number(echo_released, NULL, 0);
    body echoed = call(echo_echo, "counted");
    echo_release(echoed.bytes);
    CHECK(answered_number(echo_released, NULL, 0) == before + 2);
}

static void released_does_not_count_a_null_release(void) {
    uint64_t before = answered_number(echo_released, NULL, 0);
    echo_release(NULL);
    CHECK(answered_number(echo_released, NULL, 0) == before + 1);
}

static const echo_definition *definition(void) {
    return (const echo_definition *)echo_service_definition();
}

static void a_definition_is_one_static_struct_of_its_own_size(void) {
    const echo_definition *answered = definition();
    CHECK(answered != NULL);
    CHECK(answered == definition());
    CHECK(answered->size == sizeof(echo_definition));
    CHECK(answered->echo != NULL && answered->release != NULL && answered->count_unloads != NULL);
}

static void echoes_through(const echo_definition *answered) {
    echo_answer echoed = WEIVEL_INIT(echo_answer);
    uint64_t before = answered_number(echo_released, NULL, 0);
    CHECK(answered->echo(answered->context, (const uint8_t *)"through", 7, &echoed) == WEIVEL_STATUS_OK);
    CHECK(echoed.length == 7 && echoed.bytes != NULL && memcmp(echoed.bytes, "through", 7) == 0);
    answered->release(answered->context, &echoed);
    CHECK(echoed.bytes == NULL && echoed.length == 0);
    answered->release(answered->context, &echoed);
    answered->release(answered->context, NULL);
    CHECK(answered_number(echo_released, NULL, 0) == before + 2);
}

static void a_definition_refuses_a_malformed_call(void) {
    const echo_definition *answered = definition();
    int foreign = 0;
    echo_answer echoed = WEIVEL_INIT(echo_answer);
    CHECK(answered->echo(&foreign, (const uint8_t *)"x", 1, &echoed) == WEIVEL_STATUS_MALFORMED);
    CHECK(answered->echo(answered->context, (const uint8_t *)"x", 1, NULL) == WEIVEL_STATUS_MALFORMED);
    echoed.size = (uint32_t)(offsetof(echo_answer, length) + sizeof echoed.length - 1);
    CHECK(answered->echo(answered->context, (const uint8_t *)"x", 1, &echoed) == WEIVEL_STATUS_MALFORMED);
    CHECK(echoed.bytes == NULL && echoed.length == 0);
}

static void another_definition_is_a_struct_of_its_own(void) {
    const echo_definition *other = (const echo_definition *)echo_other_service_definition();
    CHECK(other != NULL && other != definition());
    CHECK(other == echo_other_service_definition());
    CHECK(other->size == sizeof(echo_definition));
    echoes_through(other);
}

/** The text names `symbol` for `id`, whose table states `above` bytes more than the text comes to. */
static void says_the_size(const char *text, const char *id, const char *symbol, const void *table, int above) {
    weivel_standard_contracts *contracts = NULL;
    const weivel_standard_contract *contract;
    CHECK(weivel_standard_read_contracts(text, strlen(text), &contracts, NULL) == WEIVEL_STATUS_OK);
    contract = weivel_standard_contract_named(contracts, id);
    CHECK(contract != NULL && strcmp(contract->answered_by, symbol) == 0);
    if (contract != NULL && table != NULL) {
        const weivel_standard_description *description = contract->description;
        uint32_t size;
        memcpy(&size, table, sizeof size);
        CHECK((int)size == (int)description->types[description->type_count - 1].size + above);
    }
    weivel_standard_contracts_release(contracts);
}

/** Each table is off the size its text says by exactly what a host is to refuse. */
static void every_text_says_what_the_header_does(void) {
    says_the_size(echo_contracts(), "echo", "echo_service_definition", echo_service_definition(), 0);
    says_the_size(echo_both_contracts(), "echo", "echo_service_definition", echo_service_definition(), 0);
    says_the_size(echo_both_contracts(), "echo-other", "echo_other_service_definition",
                  echo_other_service_definition(), 0);
    says_the_size(echo_small_contracts(), "echo", "echo_small_definition", echo_small_definition(), 0);
    says_the_size(echo_short_contracts(), "echo", "echo_one_byte_short_definition", echo_one_byte_short_definition(),
                  -1);
    says_the_size(echo_long_contracts(), "echo", "echo_one_byte_long_definition", echo_one_byte_long_definition(), 1);
    says_the_size(echo_null_contracts(), "echo", "echo_null_definition", NULL, 0);
    CHECK(echo_null_definition() == NULL);
}

int main(void) {
    a_definition_is_one_static_struct_of_its_own_size();
    echoes_through(definition());
    a_definition_refuses_a_malformed_call();
    another_definition_is_a_struct_of_its_own();
    every_text_says_what_the_header_does();
    echo_answers_its_input();
    fail_refuses_with_a_text();
    garbage_answers_bytes_that_are_not_text();
    where_answers_the_address_it_was_handed();
    released_counts_every_body_released();
    released_does_not_count_a_null_release();
    return check_summary("echo_test");
}
