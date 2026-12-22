/**
 * @file
 * The kinds that cross as more than bytes: a definition handed in, answered, handed back and described beside its
 * description, an answer held for the definition it carries, a description laid out by the reader, and every refusal
 * of bytes that are not those.
 */

#include "check.h"
#include "wire/kinds.h"
#include "wire/samples.h"

#include "weivel/wire.h"

#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#define MOST_PARAMETERS 8
#define MOST_ENTRIES 64
#define KINDS_FUZZ_ITERATIONS 20000

enum { TAKES_SUBSCRIBE, TAKES_VISIT };
enum { CARRIES_BORROW, CARRIES_RELEASE_LOAN };
enum { OFFER, OFFER_FIRST, RELEASE_OFFERED, RELEASE_OFFERED_FIRST };

/** One thing the table knows: a definition of this side's, or a stand-in for one of the other side's. */
typedef struct crossing_entry {
    const void *pointer;
    uint64_t id;
    int stands_in;
    const weivel_standard_description *description;
} crossing_entry;

/** A side's table of what crossed, as a host program keeps one per connection. */
typedef struct crossing_table {
    crossing_entry entries[MOST_ENTRIES];
    size_t count;
    uint64_t next_id;
    uint64_t next_held;
    int refuse;
    int records_nothing;
    const weivel_standard_description *recorded;
    uint64_t held[MOST_PARAMETERS];
    uint8_t offered[8];
} crossing_table;

static weivel_status stand_in_operation(void) {
    return WEIVEL_STATUS_OK;
}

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

/** A stand-in laid out by `description`, offering the operations `offered` marks, each answering OK. */
static void *make_stand_in(const weivel_standard_description *description, const uint8_t *offered) {
    const weivel_standard_described_type *type = type_named(description, description->definition);
    unsigned char *made = calloc(1, type->size);
    uint32_t size = (uint32_t)type->size;
    void (*operation)(void) = (void (*)(void))stand_in_operation;
    size_t at;
    memcpy(made, &size, sizeof size);
    for (at = 0; at < description->operation_count; at++) {
        if ((offered[at / 8] >> (at % 8)) & 1u) {
            memcpy(made + description->operations[at].offset, &operation, sizeof operation);
        }
    }
    return made;
}

static crossing_entry *entry_of(crossing_table *table, const void *pointer) {
    size_t at;
    for (at = 0; at < table->count; at++) {
        if (table->entries[at].pointer == pointer) {
            return &table->entries[at];
        }
    }
    return NULL;
}

static crossing_entry *entry_with(crossing_table *table, uint64_t id, int stands_in) {
    size_t at;
    for (at = 0; at < table->count; at++) {
        if (table->entries[at].id == id && table->entries[at].stands_in == stands_in) {
            return &table->entries[at];
        }
    }
    return NULL;
}

static crossing_entry *add_entry(crossing_table *table, const void *pointer, uint64_t id, int stands_in,
                                 const weivel_standard_description *description) {
    crossing_entry *made = &table->entries[table->count++];
    made->pointer = pointer;
    made->id = id;
    made->stands_in = stands_in;
    made->description = description;
    return made;
}

static weivel_status name_definition(void *context, const weivel_standard_description *description,
                                     const void *definition, uint32_t *whose, uint64_t *id) {
    crossing_table *table = context;
    crossing_entry *known = entry_of(table, definition);
    if (table->refuse) {
        return WEIVEL_STATUS_REFUSED;
    }
    if (known == NULL) {
        known = add_entry(table, definition, ++table->next_id, 0, description);
    }
    *whose = known->stands_in ? WEIVEL_STANDARD_WIRE_RECEIVERS : WEIVEL_STANDARD_WIRE_SENDERS;
    *id = known->id;
    return WEIVEL_STATUS_OK;
}

static weivel_status find_definition(void *context, const weivel_standard_description *description, uint32_t whose,
                                     uint64_t id, const uint8_t *offered, size_t offered_length,
                                     const weivel_standard_description **recorded, const void **definition) {
    crossing_table *table = context;
    crossing_entry *known = entry_with(table, id, whose == WEIVEL_STANDARD_WIRE_SENDERS);
    if (table->refuse) {
        return WEIVEL_STATUS_REFUSED;
    }
    if (offered_length > sizeof table->offered) {
        return WEIVEL_STATUS_REFUSED;
    }
    memcpy(table->offered, offered == NULL ? table->offered : offered, offered_length);
    if (known == NULL && whose == WEIVEL_STANDARD_WIRE_RECEIVERS) {
        return WEIVEL_STATUS_REFUSED;
    }
    if (known == NULL) {
        known = add_entry(table, make_stand_in(description, offered), id, 1, description);
    }
    *recorded = table->records_nothing ? NULL : table->recorded != NULL ? table->recorded : known->description;
    *definition = known->pointer;
    return WEIVEL_STATUS_OK;
}

static weivel_status hold_answer(void *context, size_t parameter, const void *answer, uint64_t *id) {
    crossing_table *table = context;
    (void)parameter;
    (void)answer;
    *id = 1000 + ++table->next_held;
    return WEIVEL_STATUS_OK;
}

static weivel_status held_answer(void *context, size_t parameter, const void *answer, uint64_t id) {
    crossing_table *table = context;
    (void)answer;
    table->held[parameter] = id;
    return WEIVEL_STATUS_OK;
}

static weivel_standard_wire_handles handles_of(crossing_table *table) {
    weivel_standard_wire_handles handles;
    memset(&handles, 0, sizeof handles);
    handles.size = (uint32_t)sizeof handles;
    handles.context = table;
    handles.name_definition = name_definition;
    handles.find_definition = find_definition;
    handles.hold_answer = hold_answer;
    handles.held_answer = held_answer;
    return handles;
}

static void free_table(crossing_table *table) {
    size_t at;
    for (at = 0; at < table->count; at++) {
        if (table->entries[at].stands_in) {
            free((void *)table->entries[at].pointer);
        }
    }
    memset(table, 0, sizeof *table);
}

static weivel_standard_wire_buffer empty_buffer(void) {
    weivel_standard_wire_buffer buffer;
    memset(&buffer, 0, sizeof buffer);
    buffer.size = (uint32_t)sizeof buffer;
    return buffer;
}

static weivel_standard_refusal empty_refusal(void) {
    weivel_standard_refusal refusal;
    memset(&refusal, 0, sizeof refusal);
    refusal.size = (uint32_t)sizeof refusal;
    return refusal;
}

static weivel_status heard_nothing(void *context, uint64_t value) {
    (void)context;
    (void)value;
    return WEIVEL_STATUS_OK;
}

static weivel_status woke(void *context) {
    (void)context;
    return WEIVEL_STATUS_OK;
}

static listener a_listener(int with_wake) {
    listener made;
    memset(&made, 0, sizeof made);
    made.size = (uint32_t)sizeof made;
    made.hear = heard_nothing;
    made.wake = with_wake ? woke : NULL;
    return made;
}

static unsigned hex_digit(char digit) {
    return digit >= 'a' ? (unsigned)(digit - 'a' + 10) : (unsigned)(digit - '0');
}

/** The byte two lowercase hex digits at `at` spell. */
static uint8_t hex_byte(const char *at) {
    return (uint8_t)(hex_digit(at[0]) * 16 + hex_digit(at[1]));
}

static weivel_status offers_nothing(void *context, uint64_t amount, offered *answer) {
    (void)context;
    (void)amount;
    (void)answer;
    return WEIVEL_STATUS_OK;
}

static weivel_status offers_nothing_first(void *context, uint64_t amount, offered_first *answer) {
    (void)context;
    (void)amount;
    (void)answer;
    return WEIVEL_STATUS_OK;
}

static void releases_offered(void *context, offered *answer) {
    (void)context;
    (void)answer;
}

static void releases_offered_first(void *context, offered_first *answer) {
    (void)context;
    (void)answer;
}

static weivel_status offers_many_nothing(void *context, uint64_t amount, offer_list *answer) {
    (void)context;
    (void)amount;
    (void)answer;
    return WEIVEL_STATUS_OK;
}

static void releases_offer_list(void *context, offer_list *answer) {
    (void)context;
    (void)answer;
}

/** A carries_description of every operation, to cross as a described definition its own description describes. */
static carries_description a_carrier(void) {
    carries_description made;
    memset(&made, 0, sizeof made);
    made.size = (uint32_t)sizeof made;
    made.offer = offers_nothing;
    made.offer_first = offers_nothing_first;
    made.release_offered = releases_offered;
    made.release_offered_first = releases_offered_first;
    made.offer_many = offers_many_nothing;
    made.release_offer_list = releases_offer_list;
    return made;
}

static int bytes_are(const weivel_standard_wire_buffer *buffer, const char *hex) {
    size_t length = strlen(hex) / 2;
    size_t at;
    if (buffer->length != length) {
        fprintf(stderr, "expected %zu bytes, got %zu\n", length, buffer->length);
        return 0;
    }
    for (at = 0; at < length; at++) {
        unsigned value = hex_byte(hex + 2 * at);
        if (buffer->bytes[at] != (uint8_t)value) {
            fprintf(stderr, "byte %zu: expected %02x, got %02x\n", at, value, buffer->bytes[at]);
            return 0;
        }
    }
    return 1;
}

static void a_definition_handed_in_crosses_as_the_senders_id_with_what_it_offers(void) {
    weivel_standard_wire_contract *contract = contract_of(wire_takes_definition_description());
    crossing_table sender;
    crossing_table receiver;
    weivel_standard_wire_handles sending;
    weivel_standard_wire_handles receiving;
    weivel_standard_wire_buffer buffer = empty_buffer();
    weivel_standard_wire_buffer again = empty_buffer();
    listener heard = a_listener(0);
    uint64_t topic = 7;
    const listener *given = &heard;
    void *arguments[2] = {&topic, &given};
    uint64_t arrived_topic = 0;
    const listener *arrived = NULL;
    void *into[2] = {&arrived_topic, &arrived};
    void *storages[2] = {0};
    memset(&sender, 0, sizeof sender);
    memset(&receiver, 0, sizeof receiver);
    sending = handles_of(&sender);
    receiving = handles_of(&receiver);
    CHECK(weivel_standard_wire_encode(contract, TAKES_SUBSCRIBE, WEIVEL_STANDARD_WIRE_INPUTS, arguments, &sending, NULL,
                                      &buffer, NULL) == WEIVEL_STATUS_OK);
    CHECK(bytes_are(&buffer, "0700000000000000" "01" "0100000000000000" "02000000" "01"));
    CHECK(weivel_standard_wire_decode(contract, TAKES_SUBSCRIBE, WEIVEL_STANDARD_WIRE_INPUTS, buffer.bytes,
                                      buffer.length, into, &receiving, NULL, storages, NULL) == WEIVEL_STATUS_OK);
    CHECK(arrived_topic == 7 && arrived != NULL && arrived->hear != NULL && arrived->wake == NULL &&
          arrived->size == sizeof(listener));
    CHECK(receiver.offered[0] == 1);
    into[1] = &arrived;
    arguments[1] = &arrived;
    CHECK(weivel_standard_wire_encode(contract, TAKES_SUBSCRIBE, WEIVEL_STANDARD_WIRE_INPUTS, arguments, &receiving,
                                      NULL, &again, NULL) == WEIVEL_STATUS_OK);
    CHECK(bytes_are(&again, "0700000000000000" "02" "0100000000000000"));
    arrived = NULL;
    CHECK(weivel_standard_wire_decode(contract, TAKES_SUBSCRIBE, WEIVEL_STANDARD_WIRE_INPUTS, again.bytes,
                                      again.length, into, &sending, NULL, storages, NULL) == WEIVEL_STATUS_OK);
    CHECK(arrived == &heard);
    given = NULL;
    arguments[1] = &given;
    buffer.length = 0;
    CHECK(weivel_standard_wire_encode(contract, TAKES_SUBSCRIBE, WEIVEL_STANDARD_WIRE_INPUTS, arguments, &sending, NULL,
                                      &buffer, NULL) == WEIVEL_STATUS_OK);
    CHECK(bytes_are(&buffer, "0700000000000000" "00"));
    CHECK(weivel_standard_wire_operation_borrows(contract, TAKES_VISIT));
    CHECK(!weivel_standard_wire_operation_borrows(contract, TAKES_SUBSCRIBE));
    CHECK(weivel_standard_wire_contract_reaches_definitions(contract));
    CHECK(weivel_standard_wire_contract_nested(contract, "listener") != NULL);
    CHECK(weivel_standard_wire_contract_nested(contract, "loan") == NULL);
    weivel_standard_wire_buffer_release(&buffer);
    weivel_standard_wire_buffer_release(&again);
    free_table(&sender);
    free_table(&receiver);
    weivel_standard_wire_contract_release(contract);
}

static void an_unreadable_definition_is_refused(const char *hex, const char *why) {
    weivel_standard_wire_contract *contract = contract_of(wire_takes_definition_description());
    crossing_table receiver;
    weivel_standard_wire_handles receiving;
    weivel_standard_refusal refusal = empty_refusal();
    uint8_t bytes[64];
    size_t length = strlen(hex) / 2;
    uint64_t topic = 0;
    const listener *arrived = NULL;
    void *into[2] = {&topic, &arrived};
    void *storages[2] = {0};
    size_t at;
    memset(&receiver, 0, sizeof receiver);
    receiving = handles_of(&receiver);
    for (at = 0; at < length; at++) {
        bytes[at] = hex_byte(hex + 2 * at);
    }
    CHECK(weivel_standard_wire_decode(contract, TAKES_SUBSCRIBE, WEIVEL_STANDARD_WIRE_INPUTS, bytes, length, into,
                                      &receiving, NULL, storages, &refusal) == WEIVEL_STATUS_MALFORMED);
    CHECK(refusal.detail != NULL && strstr(refusal.detail, why) != NULL);
    if (refusal.detail != NULL && strstr(refusal.detail, why) == NULL) {
        fprintf(stderr, "detail was: %s\n", refusal.detail);
    }
    CHECK(receiver.count == 0 && arrived == NULL && storages[0] == NULL && storages[1] == NULL);
    weivel_standard_refusal_release(&refusal);
    weivel_standard_wire_contract_release(contract);
}

static void bytes_that_are_no_definition_are_refused(void) {
    an_unreadable_definition_is_refused("0700000000000000" "03" "0100000000000000", "neither 0, 1 nor 2");
    an_unreadable_definition_is_refused("0700000000000000" "01" "0000000000000000" "02000000" "01",
                                        "id is 0");
    an_unreadable_definition_is_refused("0700000000000000" "01" "0100000000000000" "02000000" "05",
                                        "bit past its operations");
    an_unreadable_definition_is_refused("0700000000000000" "01" "0100000000000000" "03000000" "01",
                                        "does not fit its description");
    an_unreadable_definition_is_refused("0700000000000000" "01" "0100000000000000" "02000000",
                                        "end before what they say follows");
}

static void a_refused_definition_name_or_find_refuses_the_part(void) {
    weivel_standard_wire_contract *contract = contract_of(wire_takes_definition_description());
    crossing_table table;
    weivel_standard_wire_handles handles;
    weivel_standard_wire_buffer buffer = empty_buffer();
    listener heard = a_listener(1);
    uint64_t topic = 3;
    const listener *given = &heard;
    void *arguments[2] = {&topic, &given};
    void *storages[2] = {0};
    memset(&table, 0, sizeof table);
    handles = handles_of(&table);
    CHECK(weivel_standard_wire_encode(contract, TAKES_SUBSCRIBE, WEIVEL_STANDARD_WIRE_INPUTS, arguments, &handles, NULL,
                                      &buffer, NULL) == WEIVEL_STATUS_OK);
    CHECK(bytes_are(&buffer, "0300000000000000" "01" "0100000000000000" "02000000" "03"));
    table.refuse = 1;
    CHECK(weivel_standard_wire_decode(contract, TAKES_SUBSCRIBE, WEIVEL_STANDARD_WIRE_INPUTS, buffer.bytes,
                                      buffer.length, arguments, &handles, NULL, storages, NULL) ==
          WEIVEL_STATUS_MALFORMED);
    CHECK(given == NULL && storages[0] == NULL);
    given = &heard;
    buffer.length = 0;
    CHECK(weivel_standard_wire_encode(contract, TAKES_SUBSCRIBE, WEIVEL_STANDARD_WIRE_INPUTS, arguments, &handles, NULL,
                                      &buffer, NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(buffer.length == 0);
    CHECK(weivel_standard_wire_encode(contract, TAKES_SUBSCRIBE, WEIVEL_STANDARD_WIRE_INPUTS, arguments, NULL, NULL,
                                      &buffer, NULL) == WEIVEL_STATUS_MALFORMED);
    weivel_standard_wire_buffer_release(&buffer);
    free_table(&table);
    weivel_standard_wire_contract_release(contract);
}

static void an_answered_definition_crosses_as_its_id(void) {
    weivel_standard_wire_contract *contract = contract_of(wire_answers_definition_description());
    crossing_table sender;
    crossing_table receiver;
    weivel_standard_wire_handles sending;
    weivel_standard_wire_handles receiving;
    weivel_standard_wire_buffer buffer = empty_buffer();
    static listener lent;
    const listener *answer = &lent;
    const listener *arrived = NULL;
    const listener **answer_at = &answer;
    const listener **arrived_at = &arrived;
    void *arguments[1] = {&answer_at};
    void *into[1] = {&arrived_at};
    void *storages[1] = {0};
    lent = a_listener(1);
    memset(&sender, 0, sizeof sender);
    memset(&receiver, 0, sizeof receiver);
    sending = handles_of(&sender);
    receiving = handles_of(&receiver);
    CHECK(!weivel_standard_wire_answer_is_held(contract, 0, 0));
    CHECK(weivel_standard_wire_encode(contract, 0, WEIVEL_STANDARD_WIRE_ANSWERS, arguments, &sending, NULL, &buffer,
                                      NULL) == WEIVEL_STATUS_OK);
    CHECK(bytes_are(&buffer, "01" "0100000000000000" "02000000" "03"));
    CHECK(weivel_standard_wire_decode(contract, 0, WEIVEL_STANDARD_WIRE_ANSWERS, buffer.bytes, buffer.length, into,
                                      &receiving, NULL, storages, NULL) == WEIVEL_STATUS_OK);
    CHECK(arrived != NULL && arrived->hear != NULL && arrived->wake != NULL && storages[0] == NULL);
    weivel_standard_wire_buffer_release(&buffer);
    free_table(&sender);
    free_table(&receiver);
    weivel_standard_wire_contract_release(contract);
}

static void an_answer_holding_a_definition_crosses_its_held_id_first(void) {
    weivel_standard_wire_contract *contract = contract_of(wire_carries_definition_description());
    crossing_table sender;
    crossing_table receiver;
    weivel_standard_wire_handles sending;
    weivel_standard_wire_handles receiving;
    weivel_standard_wire_buffer buffer = empty_buffer();
    listener lent = a_listener(0);
    loan answer;
    loan arrived;
    loan *answer_at = &answer;
    loan *arrived_at = &arrived;
    void *arguments[2] = {NULL, &answer_at};
    void *into[2] = {NULL, &arrived_at};
    void *storages[2] = {0};
    uint64_t amount = 0;
    arguments[0] = &amount;
    into[0] = &amount;
    memset(&answer, 0, sizeof answer);
    answer.size = (uint32_t)sizeof answer;
    answer.lent = &lent;
    answer.amount = 9;
    memset(&arrived, 0, sizeof arrived);
    arrived.size = (uint32_t)sizeof arrived;
    memset(&sender, 0, sizeof sender);
    memset(&receiver, 0, sizeof receiver);
    sending = handles_of(&sender);
    receiving = handles_of(&receiver);
    CHECK(weivel_standard_wire_answer_is_held(contract, CARRIES_BORROW, 1));
    CHECK(weivel_standard_wire_operation_crosses(contract, CARRIES_RELEASE_LOAN));
    CHECK(weivel_standard_wire_operation_releases_a_held_answer(contract, CARRIES_RELEASE_LOAN));
    CHECK(weivel_standard_wire_encode(contract, CARRIES_BORROW, WEIVEL_STANDARD_WIRE_ANSWERS, arguments, &sending, NULL,
                                      &buffer, NULL) == WEIVEL_STATUS_OK);
    CHECK(bytes_are(&buffer, "e903000000000000" "01" "0100000000000000" "02000000" "01" "0900000000000000"));
    CHECK(weivel_standard_wire_decode(contract, CARRIES_BORROW, WEIVEL_STANDARD_WIRE_ANSWERS, buffer.bytes,
                                      buffer.length, into, &receiving, NULL, storages, NULL) == WEIVEL_STATUS_OK);
    CHECK(arrived.lent != NULL && arrived.amount == 9 && receiver.held[1] == 1001);
    weivel_standard_wire_storage_release(storages[1]);
    answer.lent = NULL;
    buffer.length = 0;
    CHECK(weivel_standard_wire_encode(contract, CARRIES_BORROW, WEIVEL_STANDARD_WIRE_ANSWERS, arguments, &sending, NULL,
                                      &buffer, NULL) == WEIVEL_STATUS_OK);
    CHECK(bytes_are(&buffer, "0000000000000000" "00" "0900000000000000"));
    CHECK(sender.next_held == 1);
    buffer.bytes[0] = 5;
    CHECK(weivel_standard_wire_decode(contract, CARRIES_BORROW, WEIVEL_STANDARD_WIRE_ANSWERS, buffer.bytes,
                                      buffer.length, into, &receiving, NULL, storages, NULL) ==
          WEIVEL_STATUS_MALFORMED);
    weivel_standard_wire_buffer_release(&buffer);
    {
        static const uint8_t unheld[] = {0, 0, 0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 1,
                                         9, 0, 0, 0, 0, 0, 0, 0};
        CHECK(weivel_standard_wire_decode(contract, CARRIES_BORROW, WEIVEL_STANDARD_WIRE_ANSWERS, unheld,
                                          sizeof unheld, into, &receiving, NULL, storages, NULL) ==
              WEIVEL_STATUS_MALFORMED);
    }
    free_table(&sender);
    free_table(&receiver);
    weivel_standard_wire_contract_release(contract);
}

/** Crosses an `offer` answer whose described definition is `served`, described by `description`. */
static weivel_status cross_an_offer(weivel_standard_wire_contract *contract, const void *served,
                                    const weivel_standard_description *description, crossing_table *receiver,
                                    offered *arrived, void **storage, weivel_standard_wire_buffer *buffer) {
    crossing_table sender;
    weivel_standard_wire_handles sending;
    weivel_standard_wire_handles receiving = handles_of(receiver);
    offered answer;
    offered *answer_at = &answer;
    offered *arrived_at = arrived;
    uint64_t amount = 0;
    void *arguments[2] = {&amount, &answer_at};
    void *into[2] = {&amount, &arrived_at};
    void *storages[2] = {0};
    weivel_status status;
    memset(&sender, 0, sizeof sender);
    sending = handles_of(&sender);
    memset(&answer, 0, sizeof answer);
    answer.size = (uint32_t)sizeof answer;
    answer.served = served;
    answer.served_description = description;
    memset(arrived, 0, sizeof *arrived);
    arrived->size = (uint32_t)sizeof *arrived;
    buffer->length = 0;
    status = weivel_standard_wire_encode(contract, OFFER, WEIVEL_STANDARD_WIRE_ANSWERS, arguments, &sending, NULL,
                                         buffer, NULL);
    if (status == WEIVEL_STATUS_OK) {
        status = weivel_standard_wire_decode(contract, OFFER, WEIVEL_STANDARD_WIRE_ANSWERS, buffer->bytes,
                                             buffer->length, into, &receiving, NULL, storages, NULL);
    }
    *storage = storages[1];
    free_table(&sender);
    return status;
}

static int laid_out_alike(const weivel_standard_description *laid_out, const weivel_standard_description *compiled) {
    size_t type;
    size_t member;
    if (laid_out->type_count != compiled->type_count) {
        return 0;
    }
    for (type = 0; type < compiled->type_count; type++) {
        const weivel_standard_described_type *mine = type_named(laid_out, compiled->types[type].name);
        if (mine == NULL || mine->size != compiled->types[type].size) {
            return 0;
        }
        for (member = 0; member < mine->member_count; member++) {
            if (mine->members[member].offset != compiled->types[type].members[member].offset) {
                return 0;
            }
        }
    }
    for (type = 0; type < compiled->operation_count; type++) {
        if (laid_out->operations[type].offset != compiled->operations[type].offset) {
            return 0;
        }
    }
    return 1;
}

static void a_described_definition_crosses_with_its_description_laid_out_here(void) {
    weivel_standard_wire_contract *contract = contract_of(wire_carries_description_description());
    weivel_standard_wire_buffer buffer = empty_buffer();
    crossing_table receiver;
    offered arrived;
    void *storage = NULL;
    listener served = a_listener(1);
    carries_description carrier = a_carrier();
    int equal = 0;
    memset(&receiver, 0, sizeof receiver);
    CHECK(cross_an_offer(contract, &served, wire_takes_definition_description(), &receiver, &arrived, &storage,
                         &buffer) == WEIVEL_STATUS_OK);
    CHECK(arrived.served != NULL && arrived.served_description != NULL);
    CHECK(arrived.served_description != wire_takes_definition_description());
    CHECK(weivel_standard_description_check(arrived.served_description, NULL) == WEIVEL_STATUS_OK);
    CHECK(laid_out_alike(arrived.served_description, wire_takes_definition_description()));
    CHECK(weivel_standard_wire_descriptions_equal(arrived.served_description, wire_takes_definition_description(),
                                                  &equal) == WEIVEL_STATUS_OK &&
          equal);
    CHECK(receiver.held[1] != 0);
    weivel_standard_wire_storage_release(storage);
    free_table(&receiver);
    memset(&receiver, 0, sizeof receiver);
    CHECK(cross_an_offer(contract, &carrier, wire_carries_description_description(), &receiver, &arrived, &storage,
                         &buffer) == WEIVEL_STATUS_OK);
    CHECK(arrived.served_description == wire_carries_description_description());
    weivel_standard_wire_storage_release(storage);
    CHECK(cross_an_offer(contract, &served, wire_carries_description_description(), &receiver, &arrived, &storage,
                         &buffer) == WEIVEL_STATUS_MALFORMED);
    CHECK(storage == NULL);
    free_table(&receiver);
    memset(&receiver, 0, sizeof receiver);
    receiver.recorded = wire_answers_definition_description();
    CHECK(cross_an_offer(contract, &served, wire_takes_definition_description(), &receiver, &arrived, &storage,
                         &buffer) == WEIVEL_STATUS_MALFORMED);
    CHECK(storage == NULL);
    free_table(&receiver);
    memset(&receiver, 0, sizeof receiver);
    CHECK(cross_an_offer(contract, &served, NULL, &receiver, &arrived, &storage, &buffer) == WEIVEL_STATUS_MALFORMED);
    CHECK(cross_an_offer(contract, NULL, NULL, &receiver, &arrived, &storage, &buffer) == WEIVEL_STATUS_OK);
    CHECK(arrived.served == NULL && arrived.served_description == NULL && receiver.held[1] == 0);
    CHECK(bytes_are(&buffer, "0000000000000000" "00" "00"));
    weivel_standard_wire_storage_release(storage);
    free_table(&receiver);
    weivel_standard_wire_buffer_release(&buffer);
    weivel_standard_wire_contract_release(contract);
}

/** Bytes as a description's canonical form is written, built by hand to say what no encoder would. */
typedef struct handmade {
    uint8_t bytes[256 * 1024];
    size_t length;
} handmade;

static void put_u8(handmade *made, uint8_t value) {
    made->bytes[made->length++] = value;
}

static void put_u32(handmade *made, uint32_t value) {
    put_u8(made, (uint8_t)value);
    put_u8(made, (uint8_t)(value >> 8));
    put_u8(made, (uint8_t)(value >> 16));
    put_u8(made, (uint8_t)(value >> 24));
}

static void put_u64(handmade *made, uint64_t value) {
    put_u32(made, (uint32_t)value);
    put_u32(made, (uint32_t)(value >> 32));
}

static void put_text(handmade *made, const char *text) {
    if (text == NULL) {
        put_u8(made, 0);
        return;
    }
    put_u8(made, 1);
    put_u32(made, (uint32_t)strlen(text));
    memcpy(made->bytes + made->length, text, strlen(text));
    made->length += strlen(text);
}

static void put_member(handmade *made, const char *name, uint32_t kind, const char *type) {
    put_text(made, name);
    put_u32(made, kind);
    put_u32(made, 0);
    put_text(made, type);
    put_text(made, NULL);
    put_text(made, NULL);
}

/** A definition `name` holding only its size and context, no operation, nesting `nested` more of its kind. */
static void put_bare_description(handmade *made, const char *name, unsigned nested) {
    put_text(made, name);
    put_u32(made, 1);
    put_text(made, name);
    put_u32(made, 2);
    put_member(made, "size", WEIVEL_STANDARD_DESCRIBED_U32, NULL);
    put_member(made, "context", WEIVEL_STANDARD_DESCRIBED_CONTEXT, NULL);
    put_u32(made, 0);
    put_u32(made, 0);
    put_u32(made, 0);
    put_u32(made, 0);
    put_u32(made, 0);
    put_u32(made, nested > 0 ? 1 : 0);
    if (nested > 0) {
        char inner[16];
        snprintf(inner, sizeof inner, "d%u", nested);
        put_bare_description(made, inner, nested - 1);
    }
}

/** An `offer` answer of held id 1, a sender's described definition of no operation, then `description` written. */
static void begin_offer(handmade *made) {
    made->length = 0;
    put_u64(made, 1);
    put_u8(made, 1);
    put_u64(made, 5);
    put_u32(made, 0);
    put_u8(made, 1);
}

static void an_offer_is_refused(const handmade *made, const char *why) {
    weivel_standard_wire_contract *contract = contract_of(wire_carries_description_description());
    crossing_table receiver;
    weivel_standard_wire_handles receiving;
    weivel_standard_refusal refusal = empty_refusal();
    offered arrived;
    offered *arrived_at = &arrived;
    uint64_t amount = 0;
    void *into[2] = {&amount, &arrived_at};
    void *storages[2] = {0};
    memset(&receiver, 0, sizeof receiver);
    receiving = handles_of(&receiver);
    memset(&arrived, 0, sizeof arrived);
    arrived.size = (uint32_t)sizeof arrived;
    CHECK(weivel_standard_wire_decode(contract, OFFER, WEIVEL_STANDARD_WIRE_ANSWERS, made->bytes, made->length, into,
                                      &receiving, NULL, storages, &refusal) == WEIVEL_STATUS_MALFORMED);
    CHECK(refusal.detail != NULL && strstr(refusal.detail, why) != NULL);
    if (refusal.detail != NULL && strstr(refusal.detail, why) == NULL) {
        fprintf(stderr, "detail was: %s\n", refusal.detail);
    }
    CHECK(receiver.count == 0 && arrived.served == NULL && storages[1] == NULL);
    weivel_standard_refusal_release(&refusal);
    weivel_standard_wire_contract_release(contract);
}

static void an_offer_arrives(const handmade *made) {
    weivel_standard_wire_contract *contract = contract_of(wire_carries_description_description());
    crossing_table receiver;
    weivel_standard_wire_handles receiving;
    offered arrived;
    offered *arrived_at = &arrived;
    uint64_t amount = 0;
    void *into[2] = {&amount, &arrived_at};
    void *storages[2] = {0};
    memset(&receiver, 0, sizeof receiver);
    receiving = handles_of(&receiver);
    memset(&arrived, 0, sizeof arrived);
    arrived.size = (uint32_t)sizeof arrived;
    CHECK(weivel_standard_wire_decode(contract, OFFER, WEIVEL_STANDARD_WIRE_ANSWERS, made->bytes, made->length, into,
                                      &receiving, NULL, storages, NULL) == WEIVEL_STATUS_OK);
    CHECK(arrived.served != NULL && arrived.served_description != NULL);
    weivel_standard_wire_storage_release(storages[1]);
    free_table(&receiver);
    weivel_standard_wire_contract_release(contract);
}

static void a_received_description_within_its_limits_arrives_and_past_them_is_refused(void) {
    static handmade made;
    size_t at;
    begin_offer(&made);
    put_bare_description(&made, "d", 8);
    an_offer_arrives(&made);
    begin_offer(&made);
    put_bare_description(&made, "d", 9);
    an_offer_is_refused(&made, "nests deeper");
    begin_offer(&made);
    put_text(&made, "d");
    put_u32(&made, 1);
    put_text(&made, "d");
    put_u32(&made, 5000);
    for (at = 0; at < 5000; at++) {
        char name[16];
        snprintf(name, sizeof name, "m%zu", at);
        put_member(&made, name, WEIVEL_STANDARD_DESCRIBED_U32, NULL);
    }
    put_u32(&made, 0);
    put_u32(&made, 0);
    put_u32(&made, 0);
    put_u32(&made, 0);
    put_u32(&made, 0);
    put_u32(&made, 0);
    an_offer_is_refused(&made, "more nodes than the description limit");
    begin_offer(&made);
    put_text(&made, "d");
    put_u32(&made, 257);
    for (at = 0; at < 257; at++) {
        char name[16];
        snprintf(name, sizeof name, "t%zu", at);
        put_text(&made, at == 0 ? "d" : name);
        put_u32(&made, 1);
        put_member(&made, "size", WEIVEL_STANDARD_DESCRIBED_U32, NULL);
    }
    an_offer_is_refused(&made, "more structs than the description limit");
}

static void put_two_structs(handmade *made, uint32_t second_kind, const char *second_type, const char *third_name) {
    put_text(made, "d");
    put_u32(made, 3);
    put_text(made, "d");
    put_u32(made, 3);
    put_member(made, "size", WEIVEL_STANDARD_DESCRIBED_U32, NULL);
    put_member(made, "context", WEIVEL_STANDARD_DESCRIBED_CONTEXT, NULL);
    put_member(made, "first", WEIVEL_STANDARD_DESCRIBED_STRUCT, "a");
    put_text(made, "a");
    put_u32(made, 1);
    put_member(made, "second", second_kind, second_type);
    put_text(made, third_name);
    put_u32(made, 1);
    put_member(made, "back", WEIVEL_STANDARD_DESCRIBED_STRUCT, "a");
    put_u32(made, 0);
    put_u32(made, 0);
    put_u32(made, 0);
    put_u32(made, 0);
    put_u32(made, 0);
    put_u32(made, 0);
}

static void a_received_description_laid_out_to_nonsense_is_refused(void) {
    static handmade made;
    begin_offer(&made);
    put_two_structs(&made, WEIVEL_STANDARD_DESCRIBED_STRUCT, "b", "b");
    an_offer_is_refused(&made, "holds itself by value");
    begin_offer(&made);
    put_two_structs(&made, 99, NULL, "b");
    an_offer_is_refused(&made, "fails its check once laid out");
    begin_offer(&made);
    put_two_structs(&made, WEIVEL_STANDARD_DESCRIBED_U64, NULL, "offered");
    an_offer_is_refused(&made, "named like one this program knows");
    begin_offer(&made);
    put_two_structs(&made, WEIVEL_STANDARD_DESCRIBED_U64, NULL, "b");
    an_offer_arrives(&made);
    begin_offer(&made);
    put_text(&made, NULL);
    put_u32(&made, 0);
    put_u32(&made, 0);
    put_u32(&made, 0);
    put_u32(&made, 0);
    put_u32(&made, 0);
    put_u32(&made, 0);
    an_offer_is_refused(&made, "name is absent where one is required");
    begin_offer(&made);
    put_two_structs(&made, WEIVEL_STANDARD_DESCRIBED_U64, NULL, NULL);
    an_offer_is_refused(&made, "name is absent where one is required");
    begin_offer(&made);
    put_two_structs(&made, WEIVEL_STANDARD_DESCRIBED_U64, NULL, "b");
    made.bytes[made.length - 1] = 0;
    made.length -= 4;
    an_offer_is_refused(&made, "end before what they say follows");
}

static void a_definition_lacking_a_release_is_never_sent(void) {
    weivel_standard_wire_contract *contract = contract_of(wire_carries_description_description());
    crossing_table sender;
    weivel_standard_wire_handles sending;
    weivel_standard_wire_buffer buffer = empty_buffer();
    weivel_standard_refusal refusal = empty_refusal();
    carries_description served = a_carrier();
    offered answer;
    offered *answer_at = &answer;
    uint64_t amount = 0;
    void *arguments[2] = {&amount, &answer_at};
    served.release_offered = NULL;
    memset(&sender, 0, sizeof sender);
    sending = handles_of(&sender);
    memset(&answer, 0, sizeof answer);
    answer.size = (uint32_t)sizeof answer;
    answer.served = &served;
    answer.served_description = wire_carries_description_description();
    CHECK(weivel_standard_wire_encode(contract, OFFER, WEIVEL_STANDARD_WIRE_ANSWERS, arguments, &sending, NULL, &buffer,
                                      &refusal) == WEIVEL_STATUS_MALFORMED);
    CHECK(buffer.length == 0 && refusal.detail != NULL && strstr(refusal.detail, "lacks a release") != NULL);
    weivel_standard_refusal_release(&refusal);
    weivel_standard_wire_buffer_release(&buffer);
    free_table(&sender);
    weivel_standard_wire_contract_release(contract);
}

static void the_offered_operations_are_the_ones_held_within_its_size(void) {
    listener heard = a_listener(1);
    uint8_t mask = 0xff;
    CHECK(weivel_standard_wire_offered(wire_takes_definition_description()->definitions[0], &heard, &mask, 1) ==
          WEIVEL_STATUS_OK);
    CHECK(mask == 3);
    heard.size = (uint32_t)(offsetof(listener, hear) + sizeof heard.hear);
    CHECK(weivel_standard_wire_offered(wire_takes_definition_description()->definitions[0], &heard, &mask, 1) ==
          WEIVEL_STATUS_OK);
    CHECK(mask == 1);
    heard.size = 4;
    CHECK(weivel_standard_wire_offered(wire_takes_definition_description()->definitions[0], &heard, &mask, 1) ==
          WEIVEL_STATUS_MALFORMED);
    CHECK(weivel_standard_wire_offered(wire_takes_definition_description()->definitions[0], &heard, &mask, 2) ==
          WEIVEL_STATUS_MALFORMED);
}

static void a_fingerprint_reads_nested_definitions_and_borrowing_but_not_blocking(void) {
    const weivel_standard_description *original = wire_takes_definition_description();
    weivel_standard_description changed = *original;
    weivel_standard_description nested = *original->definitions[0];
    const weivel_standard_description *nested_list[1];
    weivel_standard_described_operation operations[2];
    static const char *const none[1] = {"hear"};
    uint8_t first[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES];
    uint8_t second[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES];
    CHECK(weivel_standard_wire_fingerprint(original, first, NULL) == WEIVEL_STATUS_OK);
    memcpy(operations, nested.operations, nested.operation_count * sizeof *operations);
    operations[1].name = "rise";
    nested.operations = operations;
    nested_list[0] = &nested;
    changed.definitions = nested_list;
    CHECK(weivel_standard_wire_fingerprint(&changed, second, NULL) == WEIVEL_STATUS_OK);
    CHECK(memcmp(first, second, sizeof first) != 0);
    changed = *original;
    changed.borrowing = NULL;
    changed.borrowing_count = 0;
    CHECK(weivel_standard_wire_fingerprint(&changed, second, NULL) == WEIVEL_STATUS_OK);
    CHECK(memcmp(first, second, sizeof first) != 0);
    changed = *original;
    changed.blocking = none;
    changed.blocking_count = 0;
    nested = *original->definitions[0];
    nested.blocking = none;
    nested.blocking_count = 1;
    nested_list[0] = &nested;
    changed.definitions = nested_list;
    CHECK(weivel_standard_wire_fingerprint(&changed, second, NULL) == WEIVEL_STATUS_OK);
    CHECK(memcmp(first, second, sizeof first) == 0);
}

/** A description crossing carries its cancels and their copies, which the fingerprint leaves out as it does `blocking`. */
static void a_description_crosses_its_cancels_which_the_fingerprint_leaves_out(void) {
    const weivel_standard_description *original = wire_cancellable_description();
    weivel_standard_wire_contract *contract = contract_of(wire_carries_description_description());
    weivel_standard_wire_buffer buffer = empty_buffer();
    weivel_standard_description changed = *original;
    uint8_t first[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES];
    uint8_t second[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES];
    crossing_table receiver;
    offered arrived;
    void *storage = NULL;
    cancellable served;
    const weivel_standard_description *laid_out;
    size_t at;
    memset(&served, 0, sizeof served);
    served.size = (uint32_t)sizeof served;
    memset(&receiver, 0, sizeof receiver);
    CHECK(original->cancel_count == 2);
    CHECK(cross_an_offer(contract, &served, original, &receiver, &arrived, &storage, &buffer) == WEIVEL_STATUS_OK);
    laid_out = arrived.served_description;
    CHECK(laid_out != NULL && laid_out != original);
    if (laid_out != NULL && laid_out != original) {
        CHECK(weivel_standard_description_check(laid_out, NULL) == WEIVEL_STATUS_OK);
        CHECK(laid_out->cancel_count == original->cancel_count);
        for (at = 0; at < laid_out->cancel_count && at < original->cancel_count; at++) {
            const weivel_standard_described_cancel *read = &laid_out->cancels[at];
            const weivel_standard_described_cancel *sent = &original->cancels[at];
            CHECK(strcmp(read->operation, sent->operation) == 0 && strcmp(read->cancelled, sent->cancelled) == 0);
            CHECK(read->copy_count == 1 && sent->copy_count == 1);
            CHECK(strcmp(read->copies[0].to, sent->copies[0].to) == 0 &&
                  strcmp(read->copies[0].from, sent->copies[0].from) == 0);
        }
    }
    weivel_standard_wire_storage_release(storage);
    free_table(&receiver);
    weivel_standard_wire_buffer_release(&buffer);
    weivel_standard_wire_contract_release(contract);
    CHECK(weivel_standard_wire_fingerprint(original, first, NULL) == WEIVEL_STATUS_OK);
    changed.cancels = NULL;
    changed.cancel_count = 0;
    CHECK(weivel_standard_wire_fingerprint(&changed, second, NULL) == WEIVEL_STATUS_OK);
    CHECK(memcmp(first, second, sizeof first) == 0);
}

static void put_described_member(handmade *made, const char *name, uint32_t kind, uint32_t element, const char *type) {
    put_text(made, name);
    put_u32(made, kind);
    put_u32(made, element);
    put_text(made, type);
    put_text(made, NULL);
    put_text(made, NULL);
}

static void put_input(handmade *made, const char *name, uint32_t kind, uint32_t element, const char *type) {
    put_text(made, name);
    put_u32(made, kind);
    put_u32(made, WEIVEL_STANDARD_DESCRIBED_INPUT);
    put_u32(made, element);
    put_text(made, type);
    put_text(made, NULL);
    put_text(made, NULL);
}

static void put_taking_the_chain(handmade *made, const char *name) {
    put_text(made, name);
    put_u32(made, WEIVEL_STANDARD_DESCRIBED_STATUS);
    put_u32(made, 2);
    put_input(made, "context", WEIVEL_STANDARD_DESCRIBED_CONTEXT, 0, NULL);
    put_input(made, "argument", WEIVEL_STANDARD_DESCRIBED_POINTER, WEIVEL_STANDARD_DESCRIBED_STRUCT, "link_0");
}

/** `levels` structs, each pointing twice at the next, the last holding a U64. */
static void put_doubling_links(handmade *made, unsigned levels) {
    char name[16];
    char next[16];
    unsigned at;
    for (at = 0; at < levels; at++) {
        snprintf(name, sizeof name, "link_%u", at);
        snprintf(next, sizeof next, "link_%u", at + 1);
        put_text(made, name);
        put_u32(made, 3);
        put_described_member(made, "size", WEIVEL_STANDARD_DESCRIBED_U32, 0, NULL);
        put_described_member(made, "a", WEIVEL_STANDARD_DESCRIBED_POINTER, WEIVEL_STANDARD_DESCRIBED_STRUCT, next);
        put_described_member(made, "b", WEIVEL_STANDARD_DESCRIBED_POINTER, WEIVEL_STANDARD_DESCRIBED_STRUCT, next);
    }
    snprintf(name, sizeof name, "link_%u", levels);
    put_text(made, name);
    put_u32(made, 2);
    put_described_member(made, "size", WEIVEL_STANDARD_DESCRIBED_U32, 0, NULL);
    put_described_member(made, "v", WEIVEL_STANDARD_DESCRIBED_U64, 0, NULL);
}

/** A received definition whose `cancel_handling` takes a chain of `levels` structs, each pointing twice at the next. */
static void put_doubling_chain(handmade *made, unsigned levels) {
    put_text(made, "w");
    put_u32(made, levels + 2);
    put_text(made, "w");
    put_u32(made, 2);
    put_described_member(made, "size", WEIVEL_STANDARD_DESCRIBED_U32, 0, NULL);
    put_described_member(made, "context", WEIVEL_STANDARD_DESCRIBED_CONTEXT, 0, NULL);
    put_doubling_links(made, levels);
    put_u32(made, 0);
    put_u32(made, 2);
    put_taking_the_chain(made, "handle");
    put_taking_the_chain(made, "cancel_handling");
    put_u32(made, 0);
    put_u32(made, 0);
    put_u32(made, 1);
    put_text(made, "cancel_handling");
    put_text(made, "handle");
    put_u32(made, 0);
    put_u32(made, 0);
}

/**
 * A received description whose cancel's inputs reach one struct twice is refused as it is read. Walked path by path,
 * this one would take 2^40 steps on the reader thread.
 */
static void a_received_cancel_reaching_one_struct_twice_is_refused_at_once(void) {
    static handmade made;
    clock_t began = clock();
    begin_offer(&made);
    put_doubling_chain(&made, 40);
    an_offer_is_refused(&made, "fails its check");
    CHECK(clock() - began < 5 * CLOCKS_PER_SEC);
}

static void put_answer(handmade *made, uint32_t kind, uint32_t element, const char *type, const char *release) {
    put_text(made, "answer");
    put_u32(made, kind);
    put_u32(made, WEIVEL_STANDARD_DESCRIBED_ANSWER);
    put_u32(made, element);
    put_text(made, type);
    put_text(made, NULL);
    put_text(made, release);
}

/** `ask` answers a `small`, which `free_it` frees as an answer of `kind`, `element` and `type`. */
static void put_asking_definition(handmade *made, uint32_t kind, uint32_t element, const char *type) {
    put_text(made, "asked");
    put_u32(made, 3);
    put_text(made, "asked");
    put_u32(made, 2);
    put_described_member(made, "size", WEIVEL_STANDARD_DESCRIBED_U32, 0, NULL);
    put_described_member(made, "context", WEIVEL_STANDARD_DESCRIBED_CONTEXT, 0, NULL);
    put_text(made, "small");
    put_u32(made, 1);
    put_described_member(made, "count", WEIVEL_STANDARD_DESCRIBED_U32, 0, NULL);
    put_text(made, "large");
    put_u32(made, 2);
    put_described_member(made, "count", WEIVEL_STANDARD_DESCRIBED_U64, 0, NULL);
    put_described_member(made, "storage", WEIVEL_STANDARD_DESCRIBED_STORAGE, 0, NULL);
    put_u32(made, 0);
    put_u32(made, 2);
    put_text(made, "ask");
    put_u32(made, WEIVEL_STANDARD_DESCRIBED_STATUS);
    put_u32(made, 2);
    put_input(made, "context", WEIVEL_STANDARD_DESCRIBED_CONTEXT, 0, NULL);
    put_answer(made, WEIVEL_STANDARD_DESCRIBED_POINTER, WEIVEL_STANDARD_DESCRIBED_STRUCT, "small", "free_it");
    put_text(made, "free_it");
    put_u32(made, WEIVEL_STANDARD_DESCRIBED_NOTHING);
    put_u32(made, 2);
    put_input(made, "context", WEIVEL_STANDARD_DESCRIBED_CONTEXT, 0, NULL);
    put_answer(made, kind, element, type, NULL);
    put_u32(made, 0);
    put_u32(made, 0);
    put_u32(made, 0);
    put_u32(made, 0);
}

/** As begin_offer, of a definition offering its two operations. */
static void begin_offer_of_two(handmade *made) {
    made->length = 0;
    put_u64(made, 1);
    put_u8(made, 1);
    put_u64(made, 5);
    put_u32(made, 2);
    put_u8(made, 3);
    put_u8(made, 1);
}

/** Its stand-in would write and free the release's struct or tree over the smaller answer the consumer holds. */
static void a_received_release_freeing_another_thing_than_its_answer_is_refused(void) {
    static handmade made;
    begin_offer_of_two(&made);
    put_asking_definition(&made, WEIVEL_STANDARD_DESCRIBED_POINTER, WEIVEL_STANDARD_DESCRIBED_STRUCT, "small");
    an_offer_arrives(&made);
    begin_offer_of_two(&made);
    put_asking_definition(&made, WEIVEL_STANDARD_DESCRIBED_POINTER, WEIVEL_STANDARD_DESCRIBED_STRUCT, "large");
    an_offer_is_refused(&made, "fails its check");
    begin_offer_of_two(&made);
    put_asking_definition(&made, WEIVEL_STANDARD_DESCRIBED_VALUE, WEIVEL_STANDARD_DESCRIBED_NONE, NULL);
    an_offer_is_refused(&made, "fails its check");
}

static uint64_t fuzz_state = 0xC2B2AE3D27D4EB4Full;

static uint64_t next_random(void) {
    fuzz_state ^= fuzz_state << 13;
    fuzz_state ^= fuzz_state >> 7;
    fuzz_state ^= fuzz_state << 17;
    return fuzz_state;
}

/** Decodes bytes as an offer's answer, whatever they are, and frees what arrived. */
static weivel_status decode_any_offer(const weivel_standard_wire_contract *contract, const uint8_t *bytes,
                                      size_t length) {
    crossing_table receiver;
    weivel_standard_wire_handles receiving;
    offered arrived;
    offered *arrived_at = &arrived;
    uint64_t amount = 0;
    void *into[2] = {&amount, &arrived_at};
    void *storages[2] = {0};
    weivel_status status;
    memset(&receiver, 0, sizeof receiver);
    receiving = handles_of(&receiver);
    memset(&arrived, 0, sizeof arrived);
    arrived.size = (uint32_t)sizeof arrived;
    status = weivel_standard_wire_decode(contract, OFFER, WEIVEL_STANDARD_WIRE_ANSWERS, bytes, length, into,
                                         &receiving, NULL, storages, NULL);
    weivel_standard_wire_storage_release(storages[1]);
    free_table(&receiver);
    return status;
}

static void mutated_kinds_never_reach_past_the_payload(void) {
    weivel_standard_wire_contract *contract = contract_of(wire_carries_description_description());
    weivel_standard_wire_buffer buffer = empty_buffer();
    crossing_table receiver;
    offered arrived;
    void *storage = NULL;
    carries_description carrier = a_carrier();
    uint8_t *mutated;
    size_t iteration;
    int every_answer_expected = 1;
    memset(&receiver, 0, sizeof receiver);
    CHECK(cross_an_offer(contract, &carrier, wire_carries_description_description(), &receiver, &arrived, &storage,
                         &buffer) == WEIVEL_STATUS_OK);
    weivel_standard_wire_storage_release(storage);
    free_table(&receiver);
    mutated = malloc(buffer.length);
    for (iteration = 0; iteration < KINDS_FUZZ_ITERATIONS; iteration++) {
        size_t flips = 1 + (size_t)(next_random() % 4);
        size_t length = buffer.length - (size_t)(next_random() % 3 == 0 ? next_random() % buffer.length : 0);
        weivel_status status;
        memcpy(mutated, buffer.bytes, buffer.length);
        while (flips-- > 0) {
            mutated[next_random() % buffer.length] = (uint8_t)next_random();
        }
        status = decode_any_offer(contract, length == 0 ? NULL : mutated, length);
        if (status != WEIVEL_STATUS_OK && status != WEIVEL_STATUS_MALFORMED) {
            every_answer_expected = 0;
        }
    }
    CHECK(every_answer_expected);
    free(mutated);
    weivel_standard_wire_buffer_release(&buffer);
    weivel_standard_wire_contract_release(contract);
}

static void an_operation_count_past_the_bytes_is_refused_on_any_width(void) {
    static handmade made;
    made.length = 0;
    put_u64(&made, 1);
    put_u8(&made, 1);
    put_u64(&made, 5);
    put_u32(&made, 0xFFFFFFFFu);
    put_u8(&made, 0);
    an_offer_is_refused(&made, "end before what they say follows");
}

/** Crosses an offer whose described definition the sender stands in for, so it crosses as the receiver's own. */
static weivel_status offer_back(crossing_table *receiver, const weivel_standard_description *description) {
    weivel_standard_wire_contract *contract = contract_of(wire_carries_description_description());
    weivel_standard_wire_buffer buffer = empty_buffer();
    crossing_table sender;
    weivel_standard_wire_handles sending;
    weivel_standard_wire_handles receiving = handles_of(receiver);
    answers_definition lender;
    offered answer;
    offered arrived;
    offered *answer_at = &answer;
    offered *arrived_at = &arrived;
    uint64_t amount = 0;
    void *arguments[2] = {&amount, &answer_at};
    void *into[2] = {&amount, &arrived_at};
    void *storages[2] = {0};
    weivel_status status;
    memset(&lender, 0, sizeof lender);
    lender.size = (uint32_t)sizeof lender;
    lender.lend = (weivel_status(*)(void *, const listener **))(void (*)(void))stand_in_operation;
    memset(&sender, 0, sizeof sender);
    add_entry(&sender, &lender, 77, 1, description);
    sending = handles_of(&sender);
    memset(&answer, 0, sizeof answer);
    answer.size = (uint32_t)sizeof answer;
    answer.served = &lender;
    answer.served_description = description;
    memset(&arrived, 0, sizeof arrived);
    arrived.size = (uint32_t)sizeof arrived;
    status = weivel_standard_wire_encode(contract, OFFER, WEIVEL_STANDARD_WIRE_ANSWERS, arguments, &sending, NULL,
                                         &buffer, NULL);
    if (status == WEIVEL_STATUS_OK) {
        status = weivel_standard_wire_decode(contract, OFFER, WEIVEL_STANDARD_WIRE_ANSWERS, buffer.bytes,
                                             buffer.length, into, &receiving, NULL, storages, NULL);
    }
    weivel_standard_wire_storage_release(storages[1]);
    weivel_standard_wire_buffer_release(&buffer);
    weivel_standard_wire_contract_release(contract);
    return status;
}

static void the_handles_must_record_the_description_of_each_id(void) {
    crossing_table receiver;
    listener own = a_listener(1);
    answers_definition lent;
    memset(&lent, 0, sizeof lent);
    memset(&receiver, 0, sizeof receiver);
    add_entry(&receiver, &own, 77, 0, wire_takes_definition_description()->definitions[0]);
    CHECK(offer_back(&receiver, wire_answers_definition_description()) == WEIVEL_STATUS_MALFORMED);
    memset(&receiver, 0, sizeof receiver);
    add_entry(&receiver, &lent, 77, 0, wire_answers_definition_description());
    CHECK(offer_back(&receiver, wire_answers_definition_description()) == WEIVEL_STATUS_OK);
    memset(&receiver, 0, sizeof receiver);
    add_entry(&receiver, &lent, 77, 0, wire_answers_definition_description());
    receiver.records_nothing = 1;
    CHECK(offer_back(&receiver, wire_answers_definition_description()) == WEIVEL_STATUS_MALFORMED);
}

static void a_refused_encode_names_nothing(void) {
    weivel_standard_wire_contract *contract = contract_of(wire_takes_definition_description());
    crossing_table sender;
    weivel_standard_wire_handles sending;
    weivel_standard_wire_buffer buffer = empty_buffer();
    weivel_standard_wire_limits limits;
    listener heard = a_listener(0);
    uint64_t topic = 7;
    const listener *given = &heard;
    void *arguments[2] = {&topic, &given};
    memset(&sender, 0, sizeof sender);
    sending = handles_of(&sender);
    memset(&limits, 0, sizeof limits);
    limits.size = (uint32_t)sizeof limits;
    limits.frame_bytes = 12;
    CHECK(weivel_standard_wire_encode(contract, TAKES_SUBSCRIBE, WEIVEL_STANDARD_WIRE_INPUTS, arguments, &sending,
                                      &limits, &buffer, NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(sender.count == 0 && buffer.length == 0);
    weivel_standard_wire_buffer_release(&buffer);
    free_table(&sender);
    weivel_standard_wire_contract_release(contract);
}

static void the_definitions_a_part_holds_count_against_its_memory(void) {
    weivel_standard_wire_contract *contract = contract_of(wire_takes_definition_description());
    crossing_table receiver;
    weivel_standard_wire_handles receiving;
    weivel_standard_wire_limits limits;
    static const uint8_t bytes[] = {7, 0, 0, 0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 0, 0, 0, 2, 0, 0, 0, 1};
    uint64_t topic = 0;
    const listener *arrived = NULL;
    void *into[2] = {&topic, &arrived};
    void *storages[2] = {0};
    memset(&receiver, 0, sizeof receiver);
    receiving = handles_of(&receiver);
    memset(&limits, 0, sizeof limits);
    limits.size = (uint32_t)sizeof limits;
    limits.memory_bytes = 8;
    CHECK(weivel_standard_wire_decode(contract, TAKES_SUBSCRIBE, WEIVEL_STANDARD_WIRE_INPUTS, bytes, sizeof bytes,
                                      into, &receiving, &limits, storages, NULL) == WEIVEL_STATUS_MALFORMED);
    CHECK(receiver.count == 0 && arrived == NULL);
    limits.memory_bytes = 0;
    CHECK(weivel_standard_wire_decode(contract, TAKES_SUBSCRIBE, WEIVEL_STANDARD_WIRE_INPUTS, bytes, sizeof bytes,
                                      into, &receiving, &limits, storages, NULL) == WEIVEL_STATUS_OK);
    free_table(&receiver);
    weivel_standard_wire_contract_release(contract);
}

enum { OFFER_MANY = 4 };

/** Encodes a list of `count` offers of one listener, each beside its description. */
static weivel_status offer_many(size_t count, weivel_standard_wire_buffer *buffer) {
    weivel_standard_wire_contract *contract = contract_of(wire_carries_description_description());
    crossing_table sender;
    weivel_standard_wire_handles sending;
    listener served = a_listener(1);
    offered offers[WEIVEL_STANDARD_WIRE_DESCRIPTIONS_PER_PART + 1];
    offer_list answer;
    offer_list *answer_at = &answer;
    uint64_t amount = 0;
    void *arguments[2] = {&amount, &answer_at};
    weivel_status status;
    size_t at;
    memset(&sender, 0, sizeof sender);
    sending = handles_of(&sender);
    for (at = 0; at < count; at++) {
        memset(&offers[at], 0, sizeof offers[at]);
        offers[at].size = (uint32_t)sizeof offers[at];
        offers[at].served = &served;
        offers[at].served_description = wire_takes_definition_description()->definitions[0];
    }
    memset(&answer, 0, sizeof answer);
    answer.size = (uint32_t)sizeof answer;
    answer.offers = offers;
    answer.offer_count = count;
    status = weivel_standard_wire_encode(contract, OFFER_MANY, WEIVEL_STANDARD_WIRE_ANSWERS, arguments, &sending,
                                         NULL, buffer, NULL);
    free_table(&sender);
    weivel_standard_wire_contract_release(contract);
    return status;
}

static weivel_status decode_offers(const uint8_t *bytes, size_t length) {
    weivel_standard_wire_contract *contract = contract_of(wire_carries_description_description());
    crossing_table receiver;
    weivel_standard_wire_handles receiving;
    offer_list arrived;
    offer_list *arrived_at = &arrived;
    uint64_t amount = 0;
    void *into[2] = {&amount, &arrived_at};
    void *storages[2] = {0};
    weivel_status status;
    memset(&receiver, 0, sizeof receiver);
    receiving = handles_of(&receiver);
    memset(&arrived, 0, sizeof arrived);
    arrived.size = (uint32_t)sizeof arrived;
    status = weivel_standard_wire_decode(contract, OFFER_MANY, WEIVEL_STANDARD_WIRE_ANSWERS, bytes, length, into,
                                         &receiving, NULL, storages, NULL);
    weivel_standard_wire_storage_release(storages[1]);
    free_table(&receiver);
    weivel_standard_wire_contract_release(contract);
    return status;
}

static void a_part_carries_a_bounded_number_of_descriptions(void) {
    enum { MOST = WEIVEL_STANDARD_WIRE_DESCRIPTIONS_PER_PART };
    weivel_standard_wire_buffer buffer = empty_buffer();
    uint8_t *more;
    size_t entry;
    CHECK(offer_many(MOST + 1, &buffer) == WEIVEL_STATUS_MALFORMED);
    CHECK(offer_many(MOST, &buffer) == WEIVEL_STATUS_OK);
    CHECK(decode_offers(buffer.bytes, buffer.length) == WEIVEL_STATUS_OK);
    entry = (buffer.length - 12) / MOST;
    more = malloc(buffer.length + entry);
    memcpy(more, buffer.bytes, buffer.length);
    memcpy(more + buffer.length, buffer.bytes + 12, entry);
    more[8] = (uint8_t)(MOST + 1);
    CHECK(decode_offers(more, buffer.length + entry) == WEIVEL_STATUS_MALFORMED);
    free(more);
    weivel_standard_wire_buffer_release(&buffer);
}

/** A description of `d` beside a struct `offered_first` of the local form, its enum's second entry `rare`. */
static void put_shaded_description(handmade *made, uint32_t rare) {
    put_text(made, "d");
    put_u32(made, 2);
    put_text(made, "d");
    put_u32(made, 2);
    put_member(made, "size", WEIVEL_STANDARD_DESCRIBED_U32, NULL);
    put_member(made, "context", WEIVEL_STANDARD_DESCRIBED_CONTEXT, NULL);
    put_text(made, "offered_first");
    put_u32(made, 4);
    put_member(made, "size", WEIVEL_STANDARD_DESCRIBED_U32, NULL);
    put_member(made, "served_description", WEIVEL_STANDARD_DESCRIBED_DESCRIPTION, NULL);
    put_member(made, "served", WEIVEL_STANDARD_DESCRIBED_DESCRIBED_DEFINITION, "served_description");
    put_member(made, "shade", WEIVEL_STANDARD_DESCRIBED_U32, "offer_shade");
    put_u32(made, 1);
    put_text(made, "offer_shade");
    put_u32(made, 2);
    put_text(made, "OFFER_SHADE_PLAIN");
    put_u32(made, 1);
    put_text(made, "OFFER_SHADE_RARE");
    put_u32(made, rare);
    put_u32(made, 0);
    put_u32(made, 0);
    put_u32(made, 0);
    put_u32(made, 0);
    put_u32(made, 0);
}

static void a_known_struct_is_held_to_its_form_enums_and_definitions_included(void) {
    static handmade made;
    begin_offer(&made);
    put_shaded_description(&made, 2);
    an_offer_arrives(&made);
    begin_offer(&made);
    put_shaded_description(&made, 3);
    an_offer_is_refused(&made, "named like one this program knows and has another form");
    begin_offer(&made);
    put_bare_description(&made, "offered", 0);
    an_offer_is_refused(&made, "definition's struct is named like a struct this program knows");
}

static int handles_named;

static weivel_status count_identify(void *context, const char *type, void *handle, uint64_t *id) {
    (void)context;
    (void)type;
    (void)handle;
    handles_named++;
    *id = 7;
    return WEIVEL_STATUS_OK;
}

/** A part measured before it is written names each handle once, in the writing walk, as each definition is named. */
static void a_handle_is_named_once_however_the_part_is_walked(void) {
    weivel_standard_wire_contract *contract = NULL;
    weivel_standard_wire_buffer buffer = empty_buffer();
    weivel_standard_wire_handles handles;
    int subscribed = 1;
    void *handle = &subscribed;
    void **answered = &handle;
    void *arguments[2] = {NULL, &answered};
    memset(&handles, 0, sizeof handles);
    handles.size = (uint32_t)sizeof handles;
    handles.identify = count_identify;
    handles_named = 0;
    CHECK(weivel_standard_wire_contract_make(wire_subscriptions_description(), &contract, NULL) == WEIVEL_STATUS_OK);
    CHECK(weivel_standard_wire_encode(contract, 0, WEIVEL_STANDARD_WIRE_ANSWERS, arguments, &handles, NULL, &buffer,
                                      NULL) == WEIVEL_STATUS_OK);
    CHECK(handles_named == 1);
    CHECK(buffer.length == 8 && buffer.bytes[0] == 7);
    weivel_standard_wire_buffer_release(&buffer);
    weivel_standard_wire_contract_release(contract);
}

int main(void) {
    a_handle_is_named_once_however_the_part_is_walked();
    a_definition_handed_in_crosses_as_the_senders_id_with_what_it_offers();
    bytes_that_are_no_definition_are_refused();
    a_refused_definition_name_or_find_refuses_the_part();
    an_answered_definition_crosses_as_its_id();
    an_answer_holding_a_definition_crosses_its_held_id_first();
    a_described_definition_crosses_with_its_description_laid_out_here();
    a_received_description_within_its_limits_arrives_and_past_them_is_refused();
    a_received_description_laid_out_to_nonsense_is_refused();
    a_definition_lacking_a_release_is_never_sent();
    the_offered_operations_are_the_ones_held_within_its_size();
    a_fingerprint_reads_nested_definitions_and_borrowing_but_not_blocking();
    a_description_crosses_its_cancels_which_the_fingerprint_leaves_out();
    a_received_cancel_reaching_one_struct_twice_is_refused_at_once();
    a_received_release_freeing_another_thing_than_its_answer_is_refused();
    mutated_kinds_never_reach_past_the_payload();
    an_operation_count_past_the_bytes_is_refused_on_any_width();
    the_handles_must_record_the_description_of_each_id();
    a_refused_encode_names_nothing();
    the_definitions_a_part_holds_count_against_its_memory();
    a_part_carries_a_bounded_number_of_descriptions();
    a_known_struct_is_held_to_its_form_enums_and_definitions_included();
    return check_summary("wire_kinds_test");
}
