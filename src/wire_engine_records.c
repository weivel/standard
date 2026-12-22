#include "wire_engine_internal.h"

#include "allocation.h"
#include "wire_bytes.h"

#include <string.h>

/** A record being made: its kind and length first, filled at the end. */
typedef struct record_maker {
    weivel_standard_wire_buffer buffer;
} record_maker;

static void begin(record_maker *maker, uint32_t kind) {
    memset(maker, 0, sizeof *maker);
    maker->buffer.size = (uint32_t)sizeof maker->buffer;
    engine_put_u32(&maker->buffer, kind);
    engine_put_u32(&maker->buffer, 0);
}

static void finish_unwoken(engine *engine, record_maker *maker, engine_connection *owner, int *wakes) {
    if (maker->buffer.bytes != NULL && maker->buffer.length >= 8) {
        wire_put_u32(maker->buffer.bytes + 4, (uint32_t)maker->buffer.length);
        *wakes |= engine_queue_record_unwoken(engine, owner, maker->buffer.bytes, maker->buffer.length);
    }
    weivel_standard_wire_buffer_release(&maker->buffer);
}

static void finish(engine *engine, record_maker *maker, engine_connection *owner) {
    int wakes = 0;
    finish_unwoken(engine, maker, owner, &wakes);
    if (wakes) {
        engine_wake(engine);
    }
}

void engine_record_u64(engine *engine, uint32_t kind, engine_connection *owner, uint64_t value) {
    record_maker maker;
    begin(&maker, kind);
    engine_put_u64(&maker.buffer, value);
    finish(engine, &maker, owner);
}

#define ENDED_DETAIL_AT 24u

int engine_record_reserve_ended(engine_connection *connection) {
    uint8_t room[ENDED_DETAIL_AT + sizeof connection->detail_ended] = {0};
    connection->ended_record = engine_record_make(NULL, room, sizeof room);
    return connection->ended_record != NULL;
}

void engine_record_ended(engine_connection *connection) {
    engine_record *record = connection->ended_record;
    size_t detail_length = strlen(connection->detail_ended);
    connection->ended_record = NULL;
    record->length = ENDED_DETAIL_AT + detail_length;
    wire_put_u32(record->bytes, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ENDED);
    wire_put_u32(record->bytes + 4, (uint32_t)record->length);
    wire_put_u64(record->bytes + 8, connection->id);
    wire_put_u32(record->bytes + 16, connection->why_ended);
    wire_put_u32(record->bytes + 20, (uint32_t)detail_length);
    memcpy(record->bytes + ENDED_DETAIL_AT, connection->detail_ended, detail_length);
    if (engine_record_link(connection->engine, record)) {
        engine_wake(connection->engine);
    }
}

void engine_record_mirror(engine *engine, engine_connection *connection, const engine_mirror_group *group, int *wakes) {
    record_maker maker;
    size_t at;
    begin(&maker, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR);
    engine_put_u64(&maker.buffer, connection->id);
    engine_put_u64(&maker.buffer, group->id);
    engine_put_text(&maker.buffer, group->members[0]->import_name);
    engine_put_text(&maker.buffer, group->members[0]->identity);
    engine_put_u32(&maker.buffer, (uint32_t)group->member_count);
    for (at = 0; at < group->member_count; at++) {
        const engine_mirror *entry = group->members[at];
        engine_put_u64(&maker.buffer, entry->id);
        engine_put_text(&maker.buffer, entry->capability);
        engine_put_u32(&maker.buffer, entry->operation_count);
        engine_put_bytes(&maker.buffer, entry->offered, (entry->operation_count + 7u) / 8u);
    }
    finish_unwoken(engine, &maker, connection, wakes);
}

void engine_record_listed(engine *engine, engine_connection *connection, uint32_t providers, int *wakes) {
    record_maker maker;
    begin(&maker, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LISTED);
    engine_put_u64(&maker.buffer, connection->id);
    engine_put_u32(&maker.buffer, providers);
    finish_unwoken(engine, &maker, connection, wakes);
}

void engine_record_deadline(engine *engine, uint32_t set, int64_t at) {
    record_maker maker;
    begin(&maker, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_DEADLINE);
    engine_put_u32(&maker.buffer, set);
    engine_put_u64(&maker.buffer, (uint64_t)at);
    finish(engine, &maker, NULL);
}

void engine_record_let_go(engine *engine, uint64_t token, uint64_t reference, uint64_t generation) {
    record_maker maker;
    begin(&maker, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LET_GO);
    engine_put_u64(&maker.buffer, token);
    engine_put_u64(&maker.buffer, reference);
    engine_put_u64(&maker.buffer, generation);
    finish(engine, &maker, NULL);
}

void engine_record_begin(weivel_standard_wire_buffer *buffer, uint32_t kind) {
    memset(buffer, 0, sizeof *buffer);
    buffer->size = (uint32_t)sizeof *buffer;
    engine_put_u32(buffer, kind);
    engine_put_u32(buffer, 0);
}

void engine_record_finish(engine *engine, weivel_standard_wire_buffer *buffer, engine_connection *owner) {
    record_maker maker;
    maker.buffer = *buffer;
    finish(engine, &maker, owner);
    memset(buffer, 0, sizeof *buffer);
}
