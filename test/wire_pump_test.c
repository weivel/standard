#include "test_threads.h"

#include "check.h"
#include "lock.h"
#include "thread.h"
#include "wire/endpoints.h"
#include "wire/probe.h"
#include "wire_bytes.h"
#include "weivel/wire_pump.h"

#include <stdlib.h>
#include <string.h>

/**
 * @file
 * The pump alone, as a host that drains records itself uses it: each side here is a pump whose records one thread of
 * the test drains, as a TypeScript event loop would, and whose other runs a thread per run makes.
 */

#define RECORD_AREA ((size_t)64 * 1024)
#define SCALARS_OPERATION 3u
#define FIND_OPERATION 2u
#define SCALARS_INPUTS 36u
#define LARGE_BYTES ((size_t)1024 * 1024)
#define WATCH_MILLISECONDS 10000u
#define CALLS 200

typedef struct submitted_run {
    struct submitted_run *next;
    struct pump_host *host;
    uint64_t run;
    weivel_standard_thread *thread;
} submitted_run;

/** One side: its pump, what its drain saw, and the runs its `submit` was handed. */
typedef struct pump_host {
    const weivel_standard_wire_pump_functions *pumping;
    const weivel_standard_wire_engine_functions *api;
    weivel_standard_wire_pump *pump;
    weivel_standard_wire_engine *engine;
    weivel_standard_lock *lock;
    int woken;
    uint32_t submitted;
    submitted_run *runs;
    weivel_standard_wire_engine_area area;
    uint64_t entry;
    uint64_t mirror;
    uint64_t withdrawn;
    uint64_t idle;
    uint64_t connected;
    uint64_t connected_export;
    uint64_t ended;
    /** What `ended` answered for the first ENDED handed back. */
    uint32_t ended_outcome;
    uint64_t answered_call;
    uint32_t answered_status;
    uint8_t answers[64];
    size_t answers_length;
    weivel_standard_thread *loop;
    int loop_stopping;
} pump_host;

static void wake(void *context) {
    pump_host *host = context;
    weivel_standard_lock_acquire(host->lock);
    host->woken = 1;
    weivel_standard_lock_wake_waiters(host->lock);
    weivel_standard_lock_release(host->lock);
}

static void make_run(void *argument) {
    submitted_run *run = argument;
    run->host->api->run(run->host->engine, run->run, NULL, NULL);
}

static int submit(void *context, uint64_t run, uint32_t flags) {
    pump_host *host = context;
    submitted_run *made = calloc(1, sizeof *made);
    (void)flags;
    if (made == NULL) {
        return 0;
    }
    made->host = host;
    made->run = run;
    weivel_standard_lock_acquire(host->lock);
    host->submitted++;
    made->next = host->runs;
    host->runs = made;
    made->thread = weivel_standard_thread_start(make_run, made, WEIVEL_STANDARD_WIRE_PUMP_STACK_BYTES);
    weivel_standard_lock_release(host->lock);
    return made->thread != NULL;
}

static uint32_t submitted_of(pump_host *host) {
    uint32_t submitted;
    weivel_standard_lock_acquire(host->lock);
    submitted = host->submitted;
    weivel_standard_lock_release(host->lock);
    return submitted;
}

static void join_runs(pump_host *host) {
    while (host->runs != NULL) {
        submitted_run *run = host->runs;
        host->runs = run->next;
        weivel_standard_thread_join(run->thread);
        free(run);
    }
}

static uint64_t field_of(pump_host *host, const uint64_t *field) {
    uint64_t value;
    weivel_standard_lock_acquire(host->lock);
    value = *field;
    weivel_standard_lock_release(host->lock);
    return value;
}

static void set_field(pump_host *host, uint64_t *field, uint64_t value) {
    weivel_standard_lock_acquire(host->lock);
    *field = value;
    weivel_standard_lock_release(host->lock);
}

/** The first capability's entry of a MIRROR record: past the connection, the mirror and two texts and the count. */
static uint64_t first_entry_of(const uint8_t *record, size_t length) {
    size_t at = 24;
    int text;
    for (text = 0; text < 2; text++) {
        if (at + 4 > length) {
            return 0;
        }
        at += 4 + (size_t)wire_get_u32(record + at);
    }
    return at + 12 <= length && wire_get_u32(record + at) > 0 ? wire_get_u64(record + at + 4) : 0;
}

static void act_on_mirror(pump_host *host, const uint8_t *record, size_t length) {
    uint64_t mirror = wire_get_u64(record + 16);
    host->api->mirrored(host->engine, mirror, WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_ACTIVE);
    weivel_standard_lock_acquire(host->lock);
    host->mirror = mirror;
    host->entry = first_entry_of(record, length);
    weivel_standard_lock_release(host->lock);
}

static void act_on_answered(pump_host *host, const uint8_t *record, size_t length) {
    size_t answers = length > 20 ? length - 20 : 0;
    weivel_standard_lock_acquire(host->lock);
    host->answered_status = wire_get_u32(record + 16);
    host->answers_length = answers < sizeof host->answers ? answers : sizeof host->answers;
    memcpy(host->answers, record + 20, host->answers_length);
    host->answered_call = wire_get_u64(record + 8);
    weivel_standard_lock_release(host->lock);
}

static void act_on_connected(pump_host *host, uint64_t connection) {
    uint64_t export_id = 0;
    CHECK(host->pumping->connected(host->pump, connection, &export_id) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    weivel_standard_lock_acquire(host->lock);
    host->connected = connection;
    host->connected_export = export_id;
    weivel_standard_lock_release(host->lock);
}

static void act_on_record(pump_host *host, const uint8_t *record, size_t length) {
    uint32_t kind = wire_get_u32(record);
    uint64_t subject = length >= 16 ? wire_get_u64(record + 8) : 0;
    if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_MIRROR) {
        act_on_mirror(host, record, length);
    } else if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ANSWERED) {
        act_on_answered(host, record, length);
    } else if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_WITHDRAWN) {
        host->api->forget(host->engine, subject);
        set_field(host, &host->withdrawn, subject);
    } else if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_PROVIDER_IDLE) {
        set_field(host, &host->idle, subject);
    } else if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_CONNECTED) {
        act_on_connected(host, subject);
    } else if (kind == WEIVEL_STANDARD_WIRE_ENGINE_RECORD_ENDED) {
        uint32_t outcome = (uint32_t)host->pumping->ended(host->pump, subject);
        weivel_standard_lock_acquire(host->lock);
        if (host->ended == 0) {
            host->ended_outcome = outcome;
            host->ended = subject;
        }
        weivel_standard_lock_release(host->lock);
    }
}

/** Clears the wake flag, then drains until nothing is pending, as spec 10.5 orders a drain thread. */
static int take_wake(pump_host *host) {
    int woken;
    weivel_standard_lock_acquire(host->lock);
    woken = host->woken;
    host->woken = 0;
    weivel_standard_lock_release(host->lock);
    return woken;
}

static void drain_records(pump_host *host) {
    for (;;) {
        uint32_t count = 0;
        size_t at = 0;
        weivel_standard_wire_engine_outcome outcome = host->api->records(host->engine, &host->area, &count, NULL);
        if (outcome != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
            CHECK(outcome == WEIVEL_STANDARD_WIRE_ENGINE_NONE);
            return;
        }
        while (at + 8 <= host->area.out_length) {
            size_t length = wire_get_u32(host->area.out + at + 4);
            act_on_record(host, host->area.out + at, length);
            at += length;
        }
    }
}

/** Drains on this thread, as the host's one drain thread, until `field` is set or the watch passed; 1 once it is. */
static int drain_until(pump_host *host, const uint64_t *field) {
    unsigned long long began = milliseconds_now();
    while (field_of(host, field) == 0 && milliseconds_now() - began < WATCH_MILLISECONDS) {
        if (take_wake(host)) {
            drain_records(host);
        } else {
            sleep_milliseconds(1);
        }
    }
    return field_of(host, field) != 0;
}

static int loop_is_stopping(pump_host *host) {
    int stopping;
    weivel_standard_lock_acquire(host->lock);
    stopping = host->loop_stopping;
    weivel_standard_lock_release(host->lock);
    return stopping;
}

/** The host's drain thread, when the test's own thread is not it. */
static void run_loop(void *argument) {
    pump_host *host = argument;
    while (!loop_is_stopping(host)) {
        if (take_wake(host)) {
            drain_records(host);
        } else {
            sleep_milliseconds(1);
        }
    }
}

/** Waits for a field the loop sets; 1 once it is. */
static int await_field(pump_host *host, const uint64_t *field) {
    unsigned long long began = milliseconds_now();
    while (field_of(host, field) == 0 && milliseconds_now() - began < WATCH_MILLISECONDS) {
        sleep_milliseconds(1);
    }
    return field_of(host, field) != 0;
}

static int make_pump_host(pump_host *made, int looping) {
    weivel_standard_wire_pump_options options;
    memset(made, 0, sizeof *made);
    made->pumping = weivel_standard_wire_pump_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    made->api = weivel_standard_wire_engine_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    made->lock = weivel_standard_lock_create();
    made->area.size = (uint32_t)sizeof made->area;
    made->area.out = malloc(RECORD_AREA);
    made->area.out_capacity = RECORD_AREA;
    memset(&options, 0, sizeof options);
    options.size = (uint32_t)sizeof options;
    options.wake = wake;
    options.wake_context = made;
    options.submit = submit;
    options.submit_context = made;
    if (made->pumping == NULL || made->lock == NULL || made->area.out == NULL ||
        made->pumping->create(&options, &made->pump) != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        return 0;
    }
    made->engine = made->pumping->engine(made->pump);
    if (looping) {
        made->loop = weivel_standard_thread_start(run_loop, made, 0);
    }
    return !looping || made->loop != NULL;
}

static void free_pump_host(pump_host *host) {
    host->pumping->stop(host->pump);
    join_runs(host);
    if (host->loop != NULL) {
        weivel_standard_lock_acquire(host->lock);
        host->loop_stopping = 1;
        weivel_standard_lock_release(host->lock);
        weivel_standard_thread_join(host->loop);
    }
    drain_records(host);
    join_runs(host);
    host->pumping->destroy(host->pump);
    weivel_standard_lock_destroy(host->lock);
    free(host->area.out);
}

static weivel_status scalars(void *context, uint32_t flags, uint64_t big, int64_t delta, double ratio, size_t amount,
                             uint32_t *inverted, uint64_t *doubled, int64_t *negated, double *half, size_t *grown) {
    (void)context;
    *inverted = ~flags;
    *doubled = big * 2;
    *negated = -delta;
    *half = ratio / 2;
    *grown = amount + 1;
    return WEIVEL_STATUS_OK;
}

static const char FOUND[] = "found";

static weivel_status find(void *context, const char *key, const char *const *keys, size_t key_count,
                          const uint8_t *bytes, size_t length, const char **found,
                          weivel_standard_service_refusal *refusal) {
    (void)context;
    (void)key;
    (void)keys;
    (void)key_count;
    (void)refusal;
    *found = bytes != NULL && length == LARGE_BYTES && bytes[length - 1] == 0x5A ? FOUND : NULL;
    return WEIVEL_STATUS_OK;
}

static void release_nothing(void *context, void *answer) {
    (void)context;
    (void)answer;
}

static probe a_provider(void) {
    probe provider;
    memset(&provider, 0, sizeof provider);
    provider.size = (uint32_t)sizeof provider;
    provider.scalars = scalars;
    provider.find = find;
    provider.release_reflection = (void (*)(void *, probe_reflection *))release_nothing;
    provider.release_tree = (void (*)(void *, weivel_standard_value_tree *))release_nothing;
    provider.release_outline = (void (*)(void *, probe_outline *))release_nothing;
    provider.release_cursor = (void (*)(void *, probe_cursor *))release_nothing;
    provider.release_refusal = (void (*)(void *, weivel_standard_service_refusal *))release_nothing;
    return provider;
}

/** Provides `provider`, served by the engine, on a fresh export the exporter's pump listens for at `endpoint`. */
static uint64_t provide_probe(pump_host *exporter, const probe *provider, const char *endpoint, uint64_t *export_id) {
    const char *capabilities[1] = {"probe"};
    weivel_standard_host_export planned;
    weivel_standard_wire_engine_provider described;
    uint64_t provider_id = 0;
    CHECK(exporter->api->contract(exporter->engine, "probe", wire_probe_description(), NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    memset(&planned, 0, sizeof planned);
    planned.capabilities = capabilities;
    planned.capability_count = 1;
    CHECK(exporter->api->export_capabilities(exporter->engine, &planned, export_id) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    memset(&described, 0, sizeof described);
    described.size = (uint32_t)sizeof described;
    described.capability = "probe";
    described.import_name = "fixture";
    described.identity = "fixture.identity";
    described.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE;
    described.definition = provider;
    CHECK(exporter->api->provide(exporter->engine, *export_id, &described, &provider_id) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(exporter->pumping->listen(exporter->pump, *export_id, endpoint, TEST_SECRET, 32, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    return provider_id;
}

static void connect_importer(pump_host *importer, const char *endpoint, uint64_t *connection) {
    CHECK(importer->api->contract(importer->engine, "probe", wire_probe_description(), NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(importer->pumping->connect(importer->pump, endpoint, TEST_SECRET, 32, connection, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
}

/** Withdraws the provider and waits until the importer forgot its mirror and the provider is idle. */
static void withdraw(pump_host *exporter, uint64_t provider_id, pump_host *importer, int importer_drains_here) {
    CHECK(exporter->api->withdraw(exporter->engine, provider_id) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(importer_drains_here ? drain_until(importer, &importer->withdrawn)
                               : await_field(importer, &importer->withdrawn));
    CHECK(await_field(exporter, &exporter->idle));
    CHECK(field_of(exporter, &exporter->idle) == provider_id);
}

static void stage_scalars(uint8_t *inputs, uint32_t flags) {
    wire_put_u32(inputs, flags);
    wire_put_u64(inputs + 4, 4);
    wire_put_u64(inputs + 12, (uint64_t)(int64_t)-7);
    wire_put_u64(inputs + 20, 0x4022000000000000u);
    wire_put_u64(inputs + 28, 2);
}

static int answered_scalars(const pump_host *host, uint32_t flags) {
    return host->answered_status == WEIVEL_STATUS_OK && host->answers_length == 36 &&
           wire_get_u32(host->answers) == ~flags && wire_get_u64(host->answers + 4) == 8 &&
           wire_get_u64(host->answers + 12) == 7 && wire_get_u64(host->answers + 20) == 0x4012000000000000u &&
           wire_get_u64(host->answers + 28) == 3;
}

/** Makes one staged call into the mirror, as a JavaScript consumer does, and drains until its ANSWERED record. */
static int call_scalars_staged(pump_host *importer, uint32_t flags) {
    uint8_t inputs[SCALARS_INPUTS];
    uint8_t out[RECORD_AREA];
    weivel_standard_wire_engine_area area;
    uint64_t call = 0;
    stage_scalars(inputs, flags);
    memset(&area, 0, sizeof area);
    area.size = (uint32_t)sizeof area;
    area.in = inputs;
    area.in_capacity = sizeof inputs;
    area.in_length = sizeof inputs;
    area.out = out;
    area.out_capacity = sizeof out;
    set_field(importer, &importer->answered_call, 0);
    if (importer->api->call(importer->engine, &area, field_of(importer, &importer->entry), SCALARS_OPERATION,
                            &call) != WEIVEL_STANDARD_WIRE_ENGINE_DONE ||
        !drain_until(importer, &importer->answered_call)) {
        return 0;
    }
    return field_of(importer, &importer->answered_call) == call && answered_scalars(importer, flags);
}

/**
 * A pump-only importer, its records drained by the test's thread as an event loop drains them, calls a pump-only
 * exporter's C provider with staged inputs and reads the answer from an ANSWERED record; the exporter's non-blocking
 * calls are made on its reading thread, so its `submit` is never handed one; and each side is told the connection
 * passed its handshake, the export's side with the export it serves.
 */
static void check_a_staged_call_crosses_two_pumps(void) {
    pump_host exporter;
    pump_host importer;
    probe provider = a_provider();
    char endpoint[512];
    uint64_t export_id = 0;
    uint64_t provider_id;
    uint64_t connection = 0;
    uint32_t flags;
    CHECK(make_pump_host(&exporter, 1));
    CHECK(make_pump_host(&importer, 0));
    fresh_endpoint(endpoint, sizeof endpoint);
    provider_id = provide_probe(&exporter, &provider, endpoint, &export_id);
    connect_importer(&importer, endpoint, &connection);
    CHECK(drain_until(&importer, &importer.entry));
    CHECK(field_of(&importer, &importer.connected) == connection);
    CHECK(field_of(&importer, &importer.connected_export) == 0);
    CHECK(await_field(&exporter, &exporter.connected));
    CHECK(field_of(&exporter, &exporter.connected_export) == export_id);
    for (flags = 0; flags < CALLS; flags++) {
        CHECK(call_scalars_staged(&importer, flags));
    }
    CHECK(submitted_of(&exporter) == 0);
    withdraw(&exporter, provider_id, &importer, 1);
    free_pump_host(&importer);
    free_pump_host(&exporter);
}

typedef struct ending_watch {
    pump_host *host;
    uint64_t connection;
    guarded_flag done;
} ending_watch;

/** Ends the connection once the watch passed, so a call that never answers fails the run rather than hanging it. */
static void watch_connection(void *argument) {
    ending_watch *watch = argument;
    unsigned long long began = milliseconds_now();
    while (!flag_read(&watch->done) && milliseconds_now() - began < WATCH_MILLISECONDS) {
        sleep_milliseconds(5);
    }
    if (!flag_read(&watch->done)) {
        watch->host->pumping->end(watch->host->pump, watch->connection);
    }
}

/**
 * The importer's drain thread calls the stand-in with inputs too large for the transport to take at once and waits,
 * draining no record meanwhile, as a TypeScript event loop calling a C operation may (spec 10.7): the writer still
 * writes the rest and the reading still reads the answer, since the pump hears of both from the engine without a
 * record.
 */
static void check_a_waiting_drain_thread_has_its_call_written_and_answered(void) {
    pump_host exporter;
    pump_host importer;
    probe provider = a_provider();
    char endpoint[512];
    uint64_t export_id = 0;
    uint64_t provider_id;
    uint64_t connection = 0;
    const probe *mirror = NULL;
    const char *found = NULL;
    uint8_t *bytes = malloc(LARGE_BYTES);
    ending_watch watch;
    weivel_standard_thread *watching;
    CHECK(bytes != NULL);
    CHECK(make_pump_host(&exporter, 1));
    CHECK(make_pump_host(&importer, 0));
    fresh_endpoint(endpoint, sizeof endpoint);
    provider_id = provide_probe(&exporter, &provider, endpoint, &export_id);
    connect_importer(&importer, endpoint, &connection);
    CHECK(drain_until(&importer, &importer.entry));
    CHECK(importer.api->stand_in(importer.engine, field_of(&importer, &importer.entry), (const void **)&mirror) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    memset(bytes, 0x5A, LARGE_BYTES);
    watch.host = &importer;
    watch.connection = connection;
    flag_initialise(&watch.done);
    watching = weivel_standard_thread_start(watch_connection, &watch, 0);
    CHECK(watching != NULL);
    CHECK(importer.api->mark_thread(importer.engine, 1) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    if (mirror != NULL) {
        CHECK(mirror->find(mirror->context, "key", NULL, 0, bytes, LARGE_BYTES, &found, NULL) == WEIVEL_STATUS_OK);
        CHECK(found != NULL && strcmp(found, FOUND) == 0);
    }
    CHECK(importer.api->mark_thread(importer.engine, 0) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    flag_set(&watch.done);
    weivel_standard_thread_join(watching);
    flag_destroy(&watch.done);
    withdraw(&exporter, provider_id, &importer, 1);
    free_pump_host(&importer);
    free_pump_host(&exporter);
    free(bytes);
}

/**
 * Ending a connection reaches the host as an ENDED record, which it hands back to `ended`; the export no longer lists
 * the connection as accepted once the exporter was handed its end.
 */
static void check_an_ended_connection_is_handed_back_and_unlisted(void) {
    pump_host exporter;
    pump_host importer;
    probe provider = a_provider();
    char endpoint[512];
    uint64_t export_id = 0;
    uint64_t provider_id;
    uint64_t connection = 0;
    uint64_t accepted[2] = {0, 0};
    size_t count = 0;
    CHECK(make_pump_host(&exporter, 1));
    CHECK(make_pump_host(&importer, 0));
    fresh_endpoint(endpoint, sizeof endpoint);
    provider_id = provide_probe(&exporter, &provider, endpoint, &export_id);
    connect_importer(&importer, endpoint, &connection);
    CHECK(drain_until(&importer, &importer.entry));
    CHECK(await_field(&exporter, &exporter.connected));
    CHECK(exporter.pumping->accepted(exporter.pump, export_id, accepted, 2, &count) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(count == 1 && accepted[0] == field_of(&exporter, &exporter.connected));
    CHECK(importer.pumping->end(importer.pump, connection) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(drain_until(&importer, &importer.ended));
    CHECK(field_of(&importer, &importer.ended) == connection);
    CHECK(importer.ended_outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(field_of(&importer, &importer.withdrawn) != 0);
    CHECK(await_field(&exporter, &exporter.ended));
    CHECK(exporter.pumping->accepted(exporter.pump, export_id, accepted, 2, &count) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(count == 0);
    CHECK(exporter.pumping->ended(exporter.pump, field_of(&exporter, &exporter.ended)) ==
          WEIVEL_STANDARD_WIRE_ENGINE_NONE);
    CHECK(exporter.api->withdraw(exporter.engine, provider_id) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_field(&exporter, &exporter.idle));
    free_pump_host(&importer);
    free_pump_host(&exporter);
}

static void check_the_table_refuses_what_it_cannot_serve(void) {
    weivel_standard_wire_pump_options options;
    weivel_standard_wire_pump *pump = NULL;
    const weivel_standard_wire_pump_functions *pumping =
        weivel_standard_wire_pump_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION);
    CHECK(weivel_standard_wire_pump_api(WEIVEL_STANDARD_WIRE_ENGINE_VERSION + 1) == NULL);
    CHECK(weivel_standard_wire_pump_api(9) == NULL);
    CHECK(pumping != NULL && pumping->size == sizeof *pumping);
    memset(&options, 0, sizeof options);
    options.size = (uint32_t)sizeof options;
    CHECK(pumping->create(&options, &pump) == WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED && pump == NULL);
    CHECK(pumping->create(NULL, &pump) == WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED);
    CHECK(pumping->engine(NULL) == NULL);
    pumping->stop(NULL);
    pumping->destroy(NULL);
}

int main(void) {
    CHECK(endpoints_begin());
    check_the_table_refuses_what_it_cannot_serve();
    check_a_staged_call_crosses_two_pumps();
    check_a_waiting_drain_thread_has_its_call_written_and_answered();
    check_an_ended_connection_is_handed_back_and_unlisted();
    endpoints_end();
    return check_summary("wire_pump_test");
}
