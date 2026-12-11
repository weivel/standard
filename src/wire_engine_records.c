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

static void finish(engine *engine, record_maker *maker, engine_connection *owner) {
    if (maker->buffer.bytes != NULL && maker->buffer.length >= 8) {
        wire_put_u32(maker->buffer.bytes + 4, (uint32_t)maker->buffer.length);
        engine_queue_record(engine, owner, maker->buffer.bytes, maker->buffer.length);
    }
    weivel_standard_wire_buffer_release(&maker->buffer);
}

void engine_record_u64(engine *engine, uint32_t kind, engine_connection *owner, uint64_t value) {
    record_maker maker;
    begin(&maker, kind);
    engine_put_u64(&maker.buffer, value);
    finish(engine, &maker, owner);
}

void engine_record_ended(engine *engine, engine_connection *connection, uint32_t why, const char *detail) {
    record_maker maker;
    begin(&maker, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ENDED);
    engine_put_u64(&maker.buffer, connection->id);
    engine_put_u32(&maker.buffer, why);
    engine_put_text(&maker.buffer, detail == NULL ? "" : detail);
    finish(engine, &maker, NULL);
}

void engine_record_mirror(engine *engine, engine_connection *connection, const engine_mirror *mirror) {
    record_maker maker;
    begin(&maker, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR);
    engine_put_u64(&maker.buffer, connection->id);
    engine_put_u64(&maker.buffer, mirror->id);
    engine_put_u32(&maker.buffer, mirror->verdict);
    engine_put_text(&maker.buffer, mirror->capability);
    engine_put_text(&maker.buffer, mirror->import_name);
    engine_put_text(&maker.buffer, mirror->identity);
    engine_put_u32(&maker.buffer, mirror->operation_count);
    engine_put_bytes(&maker.buffer, mirror->offered, (mirror->operation_count + 7u) / 8u);
    finish(engine, &maker, connection);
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
