#include "test_threads.h"

#include "case_deadline.h"

#include "check.h"
#include "lock.h"
#include "thread.h"
#include "wire/endpoints.h"
#include "wire/filled_listener.h"
#include "wire/probe.h"
#include "wire_bytes.h"
#include "weivel/wire_pump.h"
#include "wire_endpoint_internal.h"
#include "wire_engine_internal.h"
#include "wire_pump_internal.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#if defined(__linux__)
#include <sys/socket.h>
#endif
#if !defined(_WIN32)
#include <fcntl.h>
#endif

/**
 * @file
 * The pump alone, as a host that drains records itself uses it: each side here is a pump whose records one thread of
 * the test drains, as a TypeScript event loop would, and whose other runs a small pool makes.
 */

#define RECORD_AREA ((size_t)64 * 1024)
#define SCALARS_OPERATION 3u
#define OPEN_OPERATION 4u
#define FIND_OPERATION 2u
#define SCALARS_INPUTS 36u
#define LARGE_BYTES ((size_t)1024 * 1024)
#define WATCH_MILLISECONDS 10000u
#define CALLS 200
#define CASE_DEADLINE 30000u
#define RUN_CASE(body) run_case(#body, body, CASE_DEADLINE)

typedef struct submitted_run {
    struct submitted_run *next;
    uint64_t run;
} submitted_run;

#define POOL_THREADS 8

/**
 * One side: its pump, what its drain saw, and the pool its `submit` hands runs to.
 *
 * @implNote The pool keeps its runs waiting for one of a few threads: a thread for each of thousands of runs passes
 * what macOS gives a process, and a run no thread could be started for is answered REFUSED.
 */
typedef struct pump_host {
    const weivel_standard_wire_pump_functions *pumping;
    const weivel_standard_wire_engine_functions *api;
    weivel_standard_wire_pump *pump;
    weivel_standard_wire_engine *engine;
    weivel_standard_lock *lock;
    int woken;
    uint32_t submitted;
    submitted_run *runs;
    submitted_run **runs_end;
    uint32_t runs_unfinished;
    weivel_standard_thread *pool[POOL_THREADS];
    int pool_stopping;
    /** How many of the next runs `submit` turns away, as a pool with no thread free does. */
    uint32_t turned_away;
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
    uint32_t ended_why;
    uint64_t answered_call;
    uint32_t answered_status;
    uint64_t answered_count;
    uint64_t answered_ok;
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

/** Waits for a run and takes it; NULL once the pool stops and none is left. */
static submitted_run *take_submitted(pump_host *host) {
    submitted_run *run;
    weivel_standard_lock_acquire(host->lock);
    while (host->runs == NULL && !host->pool_stopping) {
        weivel_standard_lock_wait(host->lock);
    }
    run = host->runs;
    if (run != NULL) {
        host->runs = run->next;
        if (host->runs == NULL) {
            host->runs_end = &host->runs;
        }
    }
    weivel_standard_lock_release(host->lock);
    return run;
}

static void make_runs(void *argument) {
    pump_host *host = argument;
    submitted_run *run;
    while ((run = take_submitted(host)) != NULL) {
        host->api->run(host->engine, run->run, NULL, NULL);
        free(run);
        weivel_standard_lock_acquire(host->lock);
        host->runs_unfinished--;
        weivel_standard_lock_wake_waiters(host->lock);
        weivel_standard_lock_release(host->lock);
    }
}

static int submit(void *context, uint64_t run, uint32_t flags) {
    pump_host *host = context;
    submitted_run *made = calloc(1, sizeof *made);
    int taken;
    (void)flags;
    if (made == NULL) {
        return 0;
    }
    made->run = run;
    weivel_standard_lock_acquire(host->lock);
    host->submitted++;
    taken = host->turned_away == 0;
    if (taken) {
        *host->runs_end = made;
        host->runs_end = &made->next;
        host->runs_unfinished++;
        weivel_standard_lock_wake_waiters(host->lock);
    } else {
        host->turned_away--;
    }
    weivel_standard_lock_release(host->lock);
    if (!taken) {
        free(made);
    }
    return taken;
}

static uint32_t submitted_of(pump_host *host) {
    uint32_t submitted;
    weivel_standard_lock_acquire(host->lock);
    submitted = host->submitted;
    weivel_standard_lock_release(host->lock);
    return submitted;
}

static void await_runs(pump_host *host) {
    weivel_standard_lock_acquire(host->lock);
    while (host->runs_unfinished > 0) {
        weivel_standard_lock_wait(host->lock);
    }
    weivel_standard_lock_release(host->lock);
}

static int start_pool(pump_host *host) {
    size_t at;
    host->runs_end = &host->runs;
    for (at = 0; at < POOL_THREADS; at++) {
        host->pool[at] = weivel_standard_thread_start(make_runs, host, WEIVEL_STANDARD_WIRE_PUMP_STACK_BYTES);
        if (host->pool[at] == NULL) {
            return 0;
        }
    }
    return 1;
}

static void stop_pool(pump_host *host) {
    size_t at;
    weivel_standard_lock_acquire(host->lock);
    host->pool_stopping = 1;
    weivel_standard_lock_wake_waiters(host->lock);
    weivel_standard_lock_release(host->lock);
    for (at = 0; at < POOL_THREADS; at++) {
        weivel_standard_thread_join(host->pool[at]);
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
    host->answered_count++;
    host->answered_ok += host->answered_status == WEIVEL_STATUS_OK;
    weivel_standard_lock_release(host->lock);
}

/** A CONNECTED drained once the connection was stopped or ended is one the pump no longer holds. */
static void act_on_connected(pump_host *host, uint64_t connection) {
    uint64_t export_id = 0;
    weivel_standard_wire_engine_outcome outcome = host->pumping->connected(host->pump, connection, &export_id);
    CHECK(outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE || outcome == WEIVEL_STANDARD_WIRE_ENGINE_NONE);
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
            host->ended_why = wire_get_u32(record + 16);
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

static int make_pump_host(pump_host *made, int looping, const weivel_standard_wire_engine_bounds *bounds) {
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
    options.bounds = bounds;
    options.wake = wake;
    options.wake_context = made;
    options.submit = submit;
    options.submit_context = made;
    if (made->pumping == NULL || made->lock == NULL || made->area.out == NULL ||
        made->pumping->create(&options, &made->pump) != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
        return 0;
    }
    made->engine = made->pumping->engine(made->pump);
    if (!start_pool(made)) {
        return 0;
    }
    if (looping) {
        made->loop = weivel_standard_thread_start(run_loop, made, 0);
    }
    return !looping || made->loop != NULL;
}

static void free_pump_host(pump_host *host) {
    host->pumping->stop(host->pump);
    await_runs(host);
    if (host->loop != NULL) {
        weivel_standard_lock_acquire(host->lock);
        host->loop_stopping = 1;
        weivel_standard_lock_release(host->lock);
        weivel_standard_thread_join(host->loop);
    }
    drain_records(host);
    stop_pool(host);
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

/** Makes one staged call into the mirror, as a JavaScript consumer does, its answer left for a later drain. */
static weivel_standard_wire_engine_outcome start_scalars_call(pump_host *importer, uint32_t flags, uint64_t *call) {
    uint8_t inputs[SCALARS_INPUTS];
    uint8_t out[RECORD_AREA];
    weivel_standard_wire_engine_area area;
    stage_scalars(inputs, flags);
    memset(&area, 0, sizeof area);
    area.size = (uint32_t)sizeof area;
    area.in = inputs;
    area.in_capacity = sizeof inputs;
    area.in_length = sizeof inputs;
    area.out = out;
    area.out_capacity = sizeof out;
    return importer->api->call(importer->engine, &area, field_of(importer, &importer->entry), SCALARS_OPERATION, 0,
                               call);
}

/** Makes one staged call and drains until its ANSWERED record. */
static int call_scalars_staged(pump_host *importer, uint32_t flags) {
    uint64_t call = 0;
    set_field(importer, &importer->answered_call, 0);
    if (start_scalars_call(importer, flags, &call) != WEIVEL_STANDARD_WIRE_ENGINE_DONE ||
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
    CHECK(make_pump_host(&exporter, 1, NULL));
    CHECK(make_pump_host(&importer, 0, NULL));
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
    CHECK(make_pump_host(&exporter, 1, NULL));
    CHECK(make_pump_host(&importer, 0, NULL));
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
    CHECK(make_pump_host(&exporter, 1, NULL));
    CHECK(make_pump_host(&importer, 0, NULL));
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
    CHECK(weivel_standard_wire_pump_api(10) == NULL);
    CHECK(pumping != NULL && pumping->size == sizeof *pumping);
    memset(&options, 0, sizeof options);
    options.size = (uint32_t)sizeof options;
    CHECK(pumping->create(&options, &pump) == WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED && pump == NULL);
    CHECK(pumping->create(NULL, &pump) == WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED);
    CHECK(pumping->engine(NULL) == NULL);
    pumping->stop(NULL);
    pumping->stop_connecting(NULL);
    pumping->destroy(NULL);
}

static void accept_and_close(void *argument) {
    weivel_standard_wire_listener *listener = argument;
    weivel_standard_wire_connection *transport = NULL;
    if (weivel_standard_wire_accept(listener, &transport, NULL) == WEIVEL_STANDARD_WIRE_DONE) {
        weivel_standard_wire_connection_close(transport);
    }
}

#define DROPPED_CONNECTS 20

static pump_host *host_in_the_window;

/** Holds connect past the pump's lock until the drain was handed the connection's end and freed its record. */
static void await_the_end_in_the_window(weivel_standard_wire_pump *pump, int point) {
    (void)pump;
    if (point == PUMP_PAUSE_OPENED) {
        CHECK(await_field(host_in_the_window, &host_in_the_window->ended));
    }
}

/**
 * A connect whose other side closes at once, held once the pump's lock is let go until the reading ended the
 * connection and the drain's `ended` freed its record: connect still answers the connection's id, read under the lock.
 * A pipe the other side closed before the connect finished is refused instead, and tried again.
 */
static void check_a_connect_reads_nothing_of_a_connection_ended_while_it_returns(void) {
    pump_host importer;
    int round;
    int opened = 0;
    CHECK(make_pump_host(&importer, 1, NULL));
    host_in_the_window = &importer;
    pump_pause_at = await_the_end_in_the_window;
    for (round = 0; round < DROPPED_CONNECTS && !opened; round++) {
        char endpoint[512];
        uint64_t connection = 0;
        weivel_standard_wire_listener *listener;
        weivel_standard_thread *acceptor;
        weivel_standard_wire_engine_outcome outcome;
        fresh_endpoint(endpoint, sizeof endpoint);
        listener = listen_at(endpoint);
        CHECK(listener != NULL);
        acceptor = weivel_standard_thread_start(accept_and_close, listener, 0);
        CHECK(acceptor != NULL);
        set_field(&importer, &importer.ended, 0);
        outcome = importer.pumping->connect(importer.pump, endpoint, TEST_SECRET, 32, &connection, NULL);
        weivel_standard_thread_join(acceptor);
        CHECK(outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE || outcome == WEIVEL_STANDARD_WIRE_ENGINE_NO_ENDPOINT);
        opened = outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE;
        if (opened) {
            CHECK(field_of(&importer, &importer.ended) == connection);
        }
        weivel_standard_wire_listener_close(listener);
    }
    pump_pause_at = NULL;
    host_in_the_window = NULL;
    CHECK(opened);
    free_pump_host(&importer);
}

static int reading_paused(pump_host *host, uint64_t connection) {
    return engine_reading_paused(host->engine, connection);
}

#define FRAMES_BEHIND_THE_WRITER 4096u
#define FULL_TRANSPORT_MILLISECONDS 50u
#define CALLS_BETWEEN_LOOKS 1024u

/**
 * 1 once the connection's writer has its frames and more wait behind what it writes than the other side reads in the
 * one read it makes before its next call holds it again.
 */
static int frames_wait_for_the_writer(pump_host *host, uint64_t id) {
    engine_connection *connection = engine_find_connection(ENGINE_OF(host->engine), id);
    int waiting;
    if (connection == NULL) {
        return 0;
    }
    weivel_standard_lock_acquire(connection->lock);
    waiting = connection->handed_to_writer != 0 && connection->queued_frames > FRAMES_BEHIND_THE_WRITER;
    weivel_standard_lock_release(connection->lock);
    engine_connection_release(connection);
    return waiting;
}

static uint32_t records_queued(pump_host *host) {
    engine *queued = ENGINE_OF(host->engine);
    uint32_t count;
    weivel_standard_lock_acquire(queued->queue);
    count = (uint32_t)queued->record_count;
    weivel_standard_lock_release(queued->queue);
    return count;
}

/** Holds every call of the provider past the first `allowed` until more are allowed. */
typedef struct gate {
    weivel_standard_lock *lock;
    uint32_t entered;
    uint32_t allowed;
} gate;

static uint32_t gate_read(gate *held, const uint32_t *field) {
    uint32_t value;
    weivel_standard_lock_acquire(held->lock);
    value = *field;
    weivel_standard_lock_release(held->lock);
    return value;
}

static void gate_allow(gate *held, uint32_t allowed) {
    weivel_standard_lock_acquire(held->lock);
    held->allowed = allowed;
    weivel_standard_lock_release(held->lock);
}

static int await_entered(gate *held, uint32_t entered) {
    unsigned long long began = milliseconds_now();
    while (gate_read(held, &held->entered) < entered && milliseconds_now() - began < WATCH_MILLISECONDS) {
        sleep_milliseconds(1);
    }
    return gate_read(held, &held->entered) >= entered;
}

static weivel_status gated_scalars(void *context, uint32_t flags, uint64_t big, int64_t delta, double ratio,
                                   size_t amount, uint32_t *inverted, uint64_t *doubled, int64_t *negated,
                                   double *half, size_t *grown) {
    gate *held = context;
    uint32_t number;
    weivel_standard_lock_acquire(held->lock);
    number = ++held->entered;
    while (number > held->allowed) {
        weivel_standard_lock_release(held->lock);
        sleep_milliseconds(1);
        weivel_standard_lock_acquire(held->lock);
    }
    weivel_standard_lock_release(held->lock);
    return scalars(NULL, flags, big, delta, ratio, amount, inverted, doubled, negated, half, grown);
}

static probe a_gated_provider(gate *held) {
    probe provider = a_provider();
    memset(held, 0, sizeof *held);
    held->lock = weivel_standard_lock_create();
    CHECK(held->lock != NULL);
    provider.context = held;
    provider.scalars = gated_scalars;
    return provider;
}

#define NO_BOUND (1u << 24)
#define EVERY_CALL_ALLOWED UINT32_MAX
#define MOST_HELD_CALLS 200000u

/** An exporter that queues every answer an importer does not read, and serves every call it reads. */
static weivel_standard_wire_engine_bounds unbounded_exporter(void) {
    weivel_standard_wire_engine_bounds bounds;
    memset(&bounds, 0, sizeof bounds);
    bounds.size = (uint32_t)sizeof bounds;
    bounds.frames_high = NO_BOUND;
    bounds.frames_bound = NO_BOUND;
    bounds.nonblocking_per_connection = NO_BOUND;
    bounds.nonblocking_per_export = NO_BOUND;
    return bounds;
}

/**
 * An importer whose reading pauses whenever more than one of its frames waits to be written, and that makes every call
 * it is asked to however many wait.
 */
static weivel_standard_wire_engine_bounds pausing_importer(void) {
    weivel_standard_wire_engine_bounds bounds;
    memset(&bounds, 0, sizeof bounds);
    bounds.size = (uint32_t)sizeof bounds;
    bounds.frames_high = 1;
    bounds.frames_bound = NO_BOUND;
    bounds.nonblocking_per_connection = NO_BOUND;
    return bounds;
}

static int await_condition_of(pump_host *host, uint64_t connection, int (*condition)(pump_host *, uint64_t)) {
    unsigned long long began = milliseconds_now();
    while (!condition(host, connection) && milliseconds_now() - began < WATCH_MILLISECONDS) {
        sleep_milliseconds(1);
    }
    return condition(host, connection);
}

/**
 * 1, looked at every CALLS_BETWEEN_LOOKS calls, once frames still wait for the writer a while after the last call, so
 * the transport is full rather than just behind.
 */
static int transport_is_full(pump_host *importer, uint64_t importing, uint32_t calls) {
    if (calls % CALLS_BETWEEN_LOOKS != 0 || !frames_wait_for_the_writer(importer, importing)) {
        return 0;
    }
    sleep_milliseconds(FULL_TRANSPORT_MILLISECONDS);
    return frames_wait_for_the_writer(importer, importing);
}

/**
 * Pauses the importer's reading: one call holds the exporter's reading in the gated provider, more calls fill the
 * transport, however much it buffers, until the importer's writer has them and more wait behind, and one answer let
 * through is then read while they wait.
 */
static uint32_t pause_the_importer(pump_host *importer, uint64_t importing, gate *held) {
    uint32_t calls = 1;
    uint64_t call = 0;
    unsigned long long began;
    int full = 0;
    CHECK(start_scalars_call(importer, 0, &call) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_entered(held, 1));
    began = milliseconds_now();
    while (!full && calls < MOST_HELD_CALLS && milliseconds_now() - began < WATCH_MILLISECONDS) {
        CHECK(start_scalars_call(importer, calls++, &call) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        full = transport_is_full(importer, importing, calls);
    }
    CHECK(calls < MOST_HELD_CALLS);
    CHECK(milliseconds_now() - began < WATCH_MILLISECONDS);
    CHECK(full);
    gate_allow(held, 1);
    CHECK(await_condition_of(importer, importing, reading_paused));
    return calls;
}

#define HELD_RECORDS 5000u

/** Queues records the exporter's host never drains, ahead of everything the connection does. */
static void hold_records(pump_host *host) {
    uint8_t record[16];
    uint32_t at;
    memset(record, 0, sizeof record);
    wire_put_u32(record, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LOG);
    wire_put_u32(record + 4, (uint32_t)sizeof record);
    for (at = 0; at < HELD_RECORDS; at++) {
        engine_queue_record(ENGINE_OF(host->engine), NULL, record, sizeof record);
    }
}

static int await_records_queued(pump_host *host, uint32_t least) {
    unsigned long long began = milliseconds_now();
    while (records_queued(host) < least && milliseconds_now() - began < WATCH_MILLISECONDS) {
        sleep_milliseconds(1);
    }
    return records_queued(host) >= least;
}

/**
 * Neither host drains a record while calls cross: the exporter's host never does, behind thousands of records it holds,
 * and the importer's only once every answer arrived. The importer's reading pauses while its writer has its calls, and
 * every answer still reaches the importer's queue: the engine tells each pump's writer to write and the importer's
 * reading to resume on the connection itself, never through a record waiting behind the held ones or for a drain.
 */
static void check_writes_and_resumes_pass_held_records_and_hosts_that_do_not_drain(void) {
    pump_host exporter;
    pump_host importer;
    gate held;
    probe provider = a_gated_provider(&held);
    weivel_standard_wire_engine_bounds exporter_bounds = unbounded_exporter();
    weivel_standard_wire_engine_bounds importer_bounds = pausing_importer();
    char endpoint[512];
    uint64_t export_id = 0;
    uint64_t importing = 0;
    uint32_t calls;
    CHECK(make_pump_host(&exporter, 0, &exporter_bounds));
    CHECK(make_pump_host(&importer, 0, &importer_bounds));
    hold_records(&exporter);
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_probe(&exporter, &provider, endpoint, &export_id);
    connect_importer(&importer, endpoint, &importing);
    CHECK(drain_until(&importer, &importer.entry));
    calls = pause_the_importer(&importer, importing, &held);
    gate_allow(&held, EVERY_CALL_ALLOWED);
    CHECK(await_records_queued(&importer, calls));
    CHECK(records_queued(&exporter) > HELD_RECORDS);
    drain_records(&importer);
    CHECK(field_of(&importer, &importer.answered_count) == calls);
    CHECK(field_of(&importer, &importer.answered_ok) == calls);
    drain_records(&exporter);
    free_pump_host(&importer);
    free_pump_host(&exporter);
    weivel_standard_lock_destroy(held.lock);
}

#define CALLS_WITH_NO_THREAD 1000u

/**
 * The exporter's pool has no thread for most calls of a read while its writer waits for the importer to read: those
 * calls alone are answered REFUSED, every other is made and answered, and the connection lives on.
 */
static void check_a_pool_without_threads_refuses_its_calls_and_ends_nothing(void) {
    pump_host exporter;
    pump_host importer;
    gate held;
    probe provider = a_gated_provider(&held);
    weivel_standard_wire_engine_bounds exporter_bounds = unbounded_exporter();
    weivel_standard_wire_engine_bounds importer_bounds = pausing_importer();
    char endpoint[512];
    uint64_t export_id = 0;
    uint64_t importing = 0;
    uint32_t calls;
    CHECK(make_pump_host(&exporter, 0, &exporter_bounds));
    CHECK(make_pump_host(&importer, 0, &importer_bounds));
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_probe(&exporter, &provider, endpoint, &export_id);
    connect_importer(&importer, endpoint, &importing);
    CHECK(drain_until(&importer, &importer.entry));
    calls = pause_the_importer(&importer, importing, &held);
    weivel_standard_lock_acquire(exporter.lock);
    exporter.turned_away = CALLS_WITH_NO_THREAD;
    weivel_standard_lock_release(exporter.lock);
    gate_allow(&held, EVERY_CALL_ALLOWED);
    CHECK(await_records_queued(&importer, calls));
    drain_records(&importer);
    CHECK(field_of(&importer, &importer.answered_count) == calls);
    CHECK(field_of(&importer, &importer.answered_ok) == calls - CALLS_WITH_NO_THREAD);
    CHECK(gate_read(&held, &held.entered) == calls - CALLS_WITH_NO_THREAD);
    CHECK(field_of(&importer, &importer.ended) == 0);
    free_pump_host(&importer);
    free_pump_host(&exporter);
    weivel_standard_lock_destroy(held.lock);
}

#if !defined(_WIN32)
#define UNREAD_ANSWERS 20u
/** More frames than wait when a reading is first paused, which are at most those of one look past what a look wants. */
#define FRAMES_PAST_A_PAUSE (2u * (FRAMES_BEHIND_THE_WRITER + CALLS_BETWEEN_LOOKS))

static uint32_t calls_served(pump_host *host, uint64_t id) {
    engine *serving = ENGINE_OF(host->engine);
    engine_connection *connection = engine_find_connection(serving, id);
    uint32_t served;
    if (connection == NULL) {
        return 0;
    }
    weivel_standard_lock_acquire(serving->counts);
    served = connection->served_nonblocking;
    weivel_standard_lock_release(serving->counts);
    engine_connection_release(connection);
    return served;
}

static int await_served(pump_host *host, uint64_t id, uint32_t served) {
    unsigned long long began = milliseconds_now();
    while (calls_served(host, id) != served && milliseconds_now() - began < WATCH_MILLISECONDS) {
        sleep_milliseconds(1);
    }
    return calls_served(host, id) == served;
}

/**
 * The exporter answers calls and ends the connection while the importer's reading is paused and its writer waits: the
 * write fails, and the answers that arrived before it are still read and told as they were given, though more frames
 * waited than the importer's bound allows a connection that is read.
 *
 * @implNote Not on Windows, where a listener's pipe drops what a paused side has not read five seconds after the end,
 * and only then does the write fail.
 */
static void check_answers_that_arrived_before_the_end_are_read(void) {
    pump_host exporter;
    pump_host importer;
    gate held;
    probe provider = a_gated_provider(&held);
    weivel_standard_wire_engine_bounds exporter_bounds = unbounded_exporter();
    weivel_standard_wire_engine_bounds importer_bounds = pausing_importer();
    char endpoint[512];
    uint64_t export_id = 0;
    uint64_t importing = 0;
    uint64_t exporting;
    uint64_t call = 0;
    uint32_t behind;
    uint32_t calls;
    uint32_t served;
    importer_bounds.frames_bound = FRAMES_PAST_A_PAUSE;
    CHECK(make_pump_host(&exporter, 1, &exporter_bounds));
    CHECK(make_pump_host(&importer, 0, &importer_bounds));
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_probe(&exporter, &provider, endpoint, &export_id);
    connect_importer(&importer, endpoint, &importing);
    CHECK(drain_until(&importer, &importer.entry));
    CHECK(await_field(&exporter, &exporter.connected));
    exporting = field_of(&exporter, &exporter.connected);
    calls = pause_the_importer(&importer, importing, &held);
    for (behind = 0; behind < FRAMES_PAST_A_PAUSE; behind++) {
        CHECK(start_scalars_call(&importer, calls++, &call) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    }
    CHECK(await_entered(&held, 1 + POOL_THREADS + 1));
    served = calls_served(&exporter, exporting);
    gate_allow(&held, 1 + UNREAD_ANSWERS);
    CHECK(await_served(&exporter, exporting, served - UNREAD_ANSWERS));
    CHECK(reading_paused(&importer, importing));
    CHECK(exporter.pumping->end(exporter.pump, exporting) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(drain_until(&importer, &importer.ended));
    CHECK(field_of(&importer, &importer.answered_count) == calls);
    CHECK(field_of(&importer, &importer.answered_ok) == 1 + UNREAD_ANSWERS);
    gate_allow(&held, EVERY_CALL_ALLOWED);
    free_pump_host(&importer);
    free_pump_host(&exporter);
    weivel_standard_lock_destroy(held.lock);
}
#endif

#if defined(__linux__)
#define RELAY_BYTES 4096
#define RELAY_LOOK_MILLISECONDS 20u

/** Carries bytes between an importer it accepted and an exporter it connected to: a test holds the exporter's peer. */
typedef struct relay {
    weivel_standard_wire_connection *importer;
    raw_connection exporter;
    guarded_flag stops_answers;
} relay;

static void relay_calls(void *argument) {
    relay *between = argument;
    uint8_t bytes[RELAY_BYTES];
    size_t length = 0;
    while (weivel_standard_wire_receive_some(between->importer, bytes, sizeof bytes, &length) ==
               WEIVEL_STANDARD_WIRE_DONE &&
           raw_write(&between->exporter, bytes, length)) {
    }
}

static void relay_answers(void *argument) {
    relay *between = argument;
    uint8_t bytes[RELAY_BYTES];
    while (!flag_read(&between->stops_answers)) {
        size_t length = raw_read(&between->exporter, bytes, sizeof bytes, RELAY_LOOK_MILLISECONDS);
        if (length > 0) {
            weivel_standard_wire_send(between->importer, bytes, length);
        }
    }
}

/**
 * The importer's side stops receiving and stays connected: the exporter's write of an answer fails, and with nothing
 * more to read it ends the connection rather than wait for a peer it cannot answer.
 *
 * @implNote Only where a peer's shutdown of its reading alone fails the other side's send, as Linux has it.
 */
static void check_a_peer_that_stops_receiving_and_stays_is_ended(void) {
    pump_host exporter;
    pump_host importer;
    relay between;
    probe provider = a_provider();
    weivel_standard_wire_listener *listener;
    weivel_standard_thread *calls;
    weivel_standard_thread *answers;
    char exported[512];
    char relayed[512];
    uint64_t export_id = 0;
    uint64_t importing = 0;
    uint64_t call = 0;
    memset(&between, 0, sizeof between);
    flag_initialise(&between.stops_answers);
    CHECK(make_pump_host(&exporter, 1, NULL));
    CHECK(make_pump_host(&importer, 0, NULL));
    fresh_endpoint(exported, sizeof exported);
    fresh_endpoint(relayed, sizeof relayed);
    provide_probe(&exporter, &provider, exported, &export_id);
    listener = listen_at(relayed);
    connect_importer(&importer, relayed, &importing);
    CHECK(weivel_standard_wire_accept(listener, &between.importer, NULL) == WEIVEL_STANDARD_WIRE_DONE);
    CHECK(raw_connect(exported, &between.exporter));
    calls = weivel_standard_thread_start(relay_calls, &between, 0);
    answers = weivel_standard_thread_start(relay_answers, &between, 0);
    CHECK(calls != NULL && answers != NULL);
    CHECK(drain_until(&importer, &importer.entry));
    CHECK(await_field(&exporter, &exporter.connected));
    flag_set(&between.stops_answers);
    weivel_standard_thread_join(answers);
    CHECK(shutdown(between.exporter.socket, SHUT_RD) == 0);
    CHECK(start_scalars_call(&importer, 0, &call) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_field(&exporter, &exporter.ended));
    weivel_standard_wire_interrupt(between.importer);
    weivel_standard_thread_join(calls);
    raw_close(&between.exporter);
    weivel_standard_wire_connection_close(between.importer);
    weivel_standard_wire_listener_close(listener);
    free_pump_host(&importer);
    free_pump_host(&exporter);
    flag_destroy(&between.stops_answers);
}
#endif

/**
 * Ending a connection whose reading the engine holds paused, its host draining nothing: the paused reading ends it at
 * once and closes the transport, so the other side hears the end before this side's ENDED is drained, which follows.
 */
static void check_an_end_while_paused_is_heard_at_once(void) {
    pump_host exporter;
    pump_host importer;
    gate held;
    probe provider = a_gated_provider(&held);
    weivel_standard_wire_engine_bounds exporter_bounds = unbounded_exporter();
    weivel_standard_wire_engine_bounds importer_bounds = pausing_importer();
    char endpoint[512];
    uint64_t export_id = 0;
    uint64_t importing = 0;
    CHECK(make_pump_host(&exporter, 1, &exporter_bounds));
    CHECK(make_pump_host(&importer, 0, &importer_bounds));
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_probe(&exporter, &provider, endpoint, &export_id);
    connect_importer(&importer, endpoint, &importing);
    CHECK(drain_until(&importer, &importer.entry));
    CHECK(await_field(&exporter, &exporter.connected));
    pause_the_importer(&importer, importing, &held);
    CHECK(importer.pumping->end(importer.pump, importing) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    gate_allow(&held, EVERY_CALL_ALLOWED);
    CHECK(await_field(&exporter, &exporter.ended));
    CHECK(field_of(&importer, &importer.ended) == 0);
    CHECK(drain_until(&importer, &importer.ended));
    CHECK(field_of(&importer, &importer.ended) == importing);
    free_pump_host(&importer);
    free_pump_host(&exporter);
    weivel_standard_lock_destroy(held.lock);
}

/** More releases than one read of the pump holds, since a pause asked for within a read still serves the rest of it. */
#define CURSORS (64u * 1024u / WEIVEL_STANDARD_WIRE_HEADER_SIZE + 1u)
/** More than any system's transport buffers. */
#define FILLING_LABEL (4u * 1024u * 1024u)
#define LISTED_PROVIDERS 400u
#define LONG_NAME 4096u

typedef struct cursor_counts {
    gate held;
    uint64_t opened;
    uint64_t released;
} cursor_counts;

static weivel_status open_counted(void *context, const char *label, probe_cursor **cursor,
                                  weivel_standard_service_refusal *refusal) {
    cursor_counts *counts = context;
    (void)label;
    (void)refusal;
    weivel_standard_lock_acquire(counts->held.lock);
    *cursor = (probe_cursor *)(uintptr_t)++counts->opened;
    weivel_standard_lock_release(counts->held.lock);
    return WEIVEL_STATUS_OK;
}

static void release_counted(void *context, probe_cursor *cursor) {
    cursor_counts *counts = context;
    (void)cursor;
    weivel_standard_lock_acquire(counts->held.lock);
    counts->released++;
    weivel_standard_lock_release(counts->held.lock);
}

static uint64_t cursors_released(cursor_counts *counts) {
    uint64_t released;
    weivel_standard_lock_acquire(counts->held.lock);
    released = counts->released;
    weivel_standard_lock_release(counts->held.lock);
    return released;
}

/** Makes a call whose frame alone fills the importer's transport while the exporter reads nothing. */
static void fill_the_transport(pump_host *importer) {
    static uint8_t inputs[4 + FILLING_LABEL];
    uint8_t out[RECORD_AREA];
    weivel_standard_wire_engine_area area;
    uint64_t call = 0;
    memset(inputs, 'l', sizeof inputs);
    wire_put_u32(inputs, FILLING_LABEL);
    memset(&area, 0, sizeof area);
    area.size = (uint32_t)sizeof area;
    area.in = inputs;
    area.in_capacity = sizeof inputs;
    area.in_length = sizeof inputs;
    area.out = out;
    area.out_capacity = sizeof out;
    CHECK(importer->api->call(importer->engine, &area, field_of(importer, &importer->entry), OPEN_OPERATION, 0,
                              &call) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
}

/** Lists one provider more, under a name that fills a transport quickly. */
static void list_another(pump_host *exporter, uint64_t export_id, const probe *provider, uint32_t number) {
    weivel_standard_wire_engine_provider described;
    char name[LONG_NAME];
    uint64_t provider_id = 0;
    memset(name, 'n', sizeof name);
    snprintf(name + sizeof name - 8, 8, "%u", (unsigned)number);
    memset(&described, 0, sizeof described);
    described.size = (uint32_t)sizeof described;
    described.capability = "probe";
    described.import_name = name;
    described.identity = name;
    described.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE;
    described.definition = provider;
    CHECK(exporter->api->provide(exporter->engine, export_id, &described, &provider_id) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
}

static int more_than_a_bound_waits(pump_host *host, uint64_t id) {
    engine_connection *connection = engine_find_connection(ENGINE_OF(host->engine), id);
    int waits;
    if (connection == NULL) {
        return 0;
    }
    weivel_standard_lock_acquire(connection->lock);
    waits = connection->handed_to_writer != 0 &&
            connection->queued_frames > ENGINE_OF(host->engine)->bounds.frames_high;
    weivel_standard_lock_release(connection->lock);
    engine_connection_release(connection);
    return waits;
}

/**
 * Both transports are full and both readings paused: the importer owes a release for each cursor and its host has
 * drained nothing, and the exporter waits to list its providers. Once the importer's host drains, its reading goes on
 * whatever it owes, so everything both sides wait to write arrives.
 */
static void check_two_full_transports_drain_once_one_host_does(void) {
    pump_host exporter;
    pump_host importer;
    cursor_counts counts;
    probe provider = a_gated_provider(&counts.held);
    weivel_standard_wire_engine_bounds importer_bounds;
    weivel_standard_wire_engine_bounds exporter_bounds;
    static probe_cursor *cursors[CURSORS];
    const void *definition = NULL;
    const probe *mirror;
    char endpoint[512];
    uint64_t export_id = 0;
    uint64_t importing = 0;
    uint64_t exporting;
    uint64_t call = 0;
    uint32_t at;
    unsigned long long began;
    memset(&importer_bounds, 0, sizeof importer_bounds);
    importer_bounds.size = (uint32_t)sizeof importer_bounds;
    importer_bounds.records_high = 2;
    importer_bounds.entries = NO_BOUND;
    exporter_bounds = importer_bounds;
    exporter_bounds.records_high = 0;
    exporter_bounds.frames_bound = NO_BOUND;
    counts.opened = 0;
    counts.released = 0;
    provider.context = &counts;
    provider.open = open_counted;
    provider.release_cursor = release_counted;
    CHECK(make_pump_host(&exporter, 1, &exporter_bounds));
    CHECK(make_pump_host(&importer, 0, &importer_bounds));
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_probe(&exporter, &provider, endpoint, &export_id);
    connect_importer(&importer, endpoint, &importing);
    CHECK(drain_until(&importer, &importer.entry));
    CHECK(await_field(&exporter, &exporter.connected));
    exporting = field_of(&exporter, &exporter.connected);
    importer.api->stand_in(importer.engine, field_of(&importer, &importer.entry), &definition);
    mirror = definition;
    for (at = 0; at < CURSORS; at++) {
        CHECK(mirror->open(mirror->context, "a walk", &cursors[at], NULL) == WEIVEL_STATUS_OK);
    }
    CHECK(start_scalars_call(&importer, 0, &call) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_entered(&counts.held, 1));
    fill_the_transport(&importer);
    for (at = 0; at < CURSORS; at++) {
        mirror->release_cursor(mirror->context, cursors[at]);
    }
    CHECK(await_condition_of(&importer, importing, more_than_a_bound_waits));
    for (at = 0; at < LISTED_PROVIDERS; at++) {
        list_another(&exporter, export_id, &provider, at);
    }
    CHECK(await_condition_of(&importer, importing, reading_paused));
    CHECK(await_condition_of(&exporter, exporting, more_than_a_bound_waits));
    gate_allow(&counts.held, EVERY_CALL_ALLOWED);
    CHECK(await_condition_of(&exporter, exporting, reading_paused));
    CHECK(cursors_released(&counts) < CURSORS);
    began = milliseconds_now();
    while (cursors_released(&counts) < CURSORS && milliseconds_now() - began < WATCH_MILLISECONDS) {
        drain_records(&importer);
        sleep_milliseconds(1);
    }
    CHECK(cursors_released(&counts) == CURSORS);
    CHECK(drain_until(&importer, &importer.answered_call));
    CHECK(field_of(&importer, &importer.ended) == 0);
    free_pump_host(&importer);
    free_pump_host(&exporter);
    weivel_standard_lock_destroy(counts.held.lock);
}

static void open_gate_later(void *argument) {
    sleep_milliseconds(100);
    gate_allow(argument, EVERY_CALL_ALLOWED);
}

#define GATED_CALLS 8u

/**
 * Stopping both pumps while calls are in flight: the importer's calls waiting on the stopped connection are answered,
 * none of them OK, and the exporter's stop waits for the call its reading thread is making, whose answer finds the
 * connection ended.
 */
static void check_a_stop_with_calls_in_flight(void) {
    pump_host exporter;
    pump_host importer;
    gate held;
    probe provider = a_gated_provider(&held);
    weivel_standard_thread *opener;
    char endpoint[512];
    uint64_t export_id = 0;
    uint64_t importing = 0;
    uint32_t calls;
    CHECK(make_pump_host(&exporter, 1, NULL));
    CHECK(make_pump_host(&importer, 0, NULL));
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_probe(&exporter, &provider, endpoint, &export_id);
    connect_importer(&importer, endpoint, &importing);
    CHECK(drain_until(&importer, &importer.entry));
    for (calls = 0; calls < GATED_CALLS; calls++) {
        uint64_t call = 0;
        CHECK(start_scalars_call(&importer, calls, &call) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    }
    CHECK(await_entered(&held, 1));
    importer.pumping->stop(importer.pump);
    drain_records(&importer);
    CHECK(field_of(&importer, &importer.answered_count) == GATED_CALLS);
    CHECK(field_of(&importer, &importer.answered_ok) == 0);
    opener = weivel_standard_thread_start(open_gate_later, &held, 0);
    CHECK(opener != NULL);
    exporter.pumping->stop(exporter.pump);
    CHECK(gate_read(&held, &held.allowed) == EVERY_CALL_ALLOWED);
    weivel_standard_thread_join(opener);
    free_pump_host(&importer);
    free_pump_host(&exporter);
    weivel_standard_lock_destroy(held.lock);
}

/** A listen once the pump is stopping is refused, as a connect is, so no listener outlives the stop. */
static void check_a_stopped_pump_refuses_a_listen(void) {
    pump_host host;
    char endpoint[512];
    CHECK(make_pump_host(&host, 0, NULL));
    fresh_endpoint(endpoint, sizeof endpoint);
    host.pumping->stop(host.pump);
    CHECK(host.pumping->listen(host.pump, 1, endpoint, TEST_SECRET, 32, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_ENDED);
    free_pump_host(&host);
}

#define STOP_ROUNDS 10
#define LET_THE_CONNECT_WAIT 20u
#define MOST_AFTER_A_STOP 100u

typedef struct waiting_connect {
    pump_host *host;
    const char *endpoint;
    weivel_standard_wire_engine_outcome outcome;
    weivel_standard_refusal refusal;
} waiting_connect;

static void connect_to_busy(void *argument) {
    waiting_connect *waiting = argument;
    uint64_t connection = 0;
    waiting->outcome = waiting->host->pumping->connect(waiting->host->pump, waiting->endpoint, TEST_SECRET, 32,
                                                       &connection, &waiting->refusal);
}

/** How long a connect that waits at `endpoint` goes on once its pump stops connecting, in milliseconds. */
static unsigned long long wait_after_a_stop(const char *endpoint) {
    pump_host host;
    waiting_connect waiting;
    weivel_standard_thread *connecting;
    unsigned long long stopped;
    CHECK(make_pump_host(&host, 0, NULL));
    memset(&waiting, 0, sizeof waiting);
    waiting.host = &host;
    waiting.endpoint = endpoint;
    waiting.refusal.size = (uint32_t)sizeof waiting.refusal;
    connecting = weivel_standard_thread_start(connect_to_busy, &waiting, 0);
    CHECK(connecting != NULL);
    sleep_milliseconds(LET_THE_CONNECT_WAIT);
    stopped = milliseconds_now();
    host.pumping->stop_connecting(host.pump);
    weivel_standard_thread_join(connecting);
    stopped = milliseconds_now() - stopped;
    CHECK(waiting.outcome == WEIVEL_STANDARD_WIRE_ENGINE_ENDED && waiting.refusal.storage == NULL);
    free_pump_host(&host);
    return stopped;
}

/** The fastest round is judged, as a computer under load may hold any of them back. */
static void check_a_connect_that_waits_ends_soon_after_a_stop(void) {
    char endpoint[512];
    filled_listener filled;
    unsigned long long fastest = WATCH_MILLISECONDS;
    int round;
    fresh_endpoint(endpoint, sizeof endpoint);
    fill_listener_at(endpoint, &filled);
    for (round = 0; round < STOP_ROUNDS; round++) {
        unsigned long long took = wait_after_a_stop(endpoint);
        fastest = took < fastest ? took : fastest;
    }
    CHECK(fastest <= MOST_AFTER_A_STOP);
    empty_listener(&filled);
}

static void check_a_pump_that_stopped_connecting_keeps_what_it_has(void) {
    pump_host exporter;
    pump_host importer;
    probe provider = a_provider();
    char endpoint[512];
    uint64_t export_id = 0;
    uint64_t provider_id;
    uint64_t connection = 0;
    uint64_t late = 0;
    CHECK(make_pump_host(&exporter, 1, NULL));
    CHECK(make_pump_host(&importer, 0, NULL));
    fresh_endpoint(endpoint, sizeof endpoint);
    provider_id = provide_probe(&exporter, &provider, endpoint, &export_id);
    connect_importer(&importer, endpoint, &connection);
    CHECK(drain_until(&importer, &importer.entry));
    importer.pumping->stop_connecting(importer.pump);
    CHECK(importer.pumping->connect(importer.pump, endpoint, TEST_SECRET, 32, &late, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_ENDED);
    CHECK(late == 0 && call_scalars_staged(&importer, 1));
    withdraw(&exporter, provider_id, &importer, 1);
    free_pump_host(&importer);
    free_pump_host(&exporter);
}

static pump_host *host_that_stops;

/** Holds a stop between its two steps until the connection's end was drained, so a reading that ends first is seen. */
static void await_the_end_in_the_stop(weivel_standard_wire_pump *pump, int point) {
    if (point == PUMP_PAUSE_STOPPED && pump == host_that_stops->pump) {
        CHECK(await_field(host_that_stops, &host_that_stops->ended));
    }
}

/** The side that stops ends as its host's doing, however soon its reading runs; the other hears that it was closed. */
static void check_a_stop_is_told_apart_from_the_other_sides_end(void) {
    pump_host exporter;
    pump_host importer;
    probe provider = a_provider();
    char endpoint[512];
    uint64_t export_id = 0;
    uint64_t connection = 0;
    pump_pause_at = await_the_end_in_the_stop;
    CHECK(make_pump_host(&exporter, 1, NULL));
    CHECK(make_pump_host(&importer, 1, NULL));
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_probe(&exporter, &provider, endpoint, &export_id);
    connect_importer(&importer, endpoint, &connection);
    CHECK(await_field(&importer, &importer.entry));
    host_that_stops = &exporter;
    exporter.pumping->stop(exporter.pump);
    CHECK(await_field(&importer, &importer.ended));
    CHECK(exporter.ended_why == WEIVEL_STANDARD_WIRE_ENGINE_WHY_HOST);
    CHECK(importer.ended_why == WEIVEL_STANDARD_WIRE_ENGINE_WHY_CLOSED);
    free_pump_host(&importer);
    free_pump_host(&exporter);
    pump_pause_at = NULL;
    host_that_stops = NULL;
}

static void check_an_endpoint_answers_why_it_cannot_be_used(void) {
    pump_host host;
    char endpoint[512];
    untrusted_endpoint untrusted;
    uint64_t connection = 0;
    weivel_standard_wire_listener *taking;
    CHECK(make_pump_host(&host, 0, NULL));
    fresh_endpoint(endpoint, sizeof endpoint);
    CHECK(host.pumping->connect(host.pump, endpoint, TEST_SECRET, 32, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_NO_ENDPOINT);
    taking = listen_at(endpoint);
    CHECK(host.pumping->listen(host.pump, 1, endpoint, TEST_SECRET, 32, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_NO_ENDPOINT);
    weivel_standard_wire_listener_close(taking);
    CHECK(make_untrusted_endpoint(&untrusted));
    CHECK(host.pumping->connect(host.pump, untrusted.endpoint, TEST_SECRET, 32, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_NOT_TRUSTED);
    remove_untrusted_endpoint(&untrusted);
    free_pump_host(&host);
}

#define RACING_CONNECTS 8
#define RACE_ROUNDS 12

/** The handles or descriptors this process holds. */
static unsigned long open_handles(void) {
#if defined(_WIN32)
    DWORD count = 0;
    CHECK(GetProcessHandleCount(GetCurrentProcess(), &count));
    return count;
#else
    unsigned long count = 0;
    int descriptor;
    for (descriptor = 0; descriptor < 1024; descriptor++) {
        count += fcntl(descriptor, F_GETFD) != -1;
    }
    return count;
#endif
}

typedef struct racing_connect {
    pump_host *host;
    const char *endpoint;
    weivel_standard_thread *thread;
    uint32_t done;
    uint32_t ended;
    uint32_t other;
} racing_connect;

/**
 * A listener that holds all it takes hangs up again, which macOS answers NO_ENDPOINT when its user was not read yet; no
 * other system may, since it is alive.
 */
static int is_unread_listener(weivel_standard_wire_engine_outcome outcome) {
#if defined(__APPLE__)
    return outcome == WEIVEL_STANDARD_WIRE_ENGINE_NO_ENDPOINT;
#else
    (void)outcome;
    return 0;
#endif
}

/** Connects until it is answered ENDED, ending every connection it was handed. */
static void connect_until_ended(void *argument) {
    racing_connect *racing = argument;
    while (racing->ended == 0 && racing->other == 0) {
        uint64_t connection = 0;
        weivel_standard_wire_engine_outcome outcome = racing->host->pumping->connect(
            racing->host->pump, racing->endpoint, TEST_SECRET, 32, &connection, NULL);
        if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
            racing->done++;
            CHECK(connection != 0);
            racing->host->pumping->end(racing->host->pump, connection);
        } else if (outcome == WEIVEL_STANDARD_WIRE_ENGINE_ENDED) {
            racing->ended++;
            CHECK(connection == 0);
        } else if (!is_unread_listener(outcome)) {
            racing->other = (uint32_t)outcome;
        }
    }
}

/** One stop, `after` milliseconds into eight threads' connects to a live listener; how many of them answered DONE. */
static uint32_t race_a_stop(const char *endpoint, unsigned after) {
    pump_host importer;
    racing_connect racing[RACING_CONNECTS];
    uint32_t done = 0;
    size_t at;
    CHECK(make_pump_host(&importer, 1, NULL));
    memset(racing, 0, sizeof racing);
    for (at = 0; at < RACING_CONNECTS; at++) {
        racing[at].host = &importer;
        racing[at].endpoint = endpoint;
        racing[at].thread = weivel_standard_thread_start(connect_until_ended, &racing[at], 0);
        CHECK(racing[at].thread != NULL);
    }
    sleep_milliseconds(after);
    importer.pumping->stop_connecting(importer.pump);
    for (at = 0; at < RACING_CONNECTS; at++) {
        weivel_standard_thread_join(racing[at].thread);
        CHECK(racing[at].ended == 1 && racing[at].other == 0);
        done += racing[at].done;
    }
    free_pump_host(&importer);
    return done;
}

/** Every connect a stop races is answered DONE or ENDED, and what both leave behind is given back. */
static void check_a_stop_races_connects_to_a_live_listener(void) {
    pump_host exporter;
    probe provider = a_provider();
    char endpoint[512];
    uint64_t export_id = 0;
    uint32_t done = 0;
    unsigned long before;
    unsigned long long began;
    unsigned round;
    CHECK(make_pump_host(&exporter, 1, NULL));
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_probe(&exporter, &provider, endpoint, &export_id);
    race_a_stop(endpoint, 5);
    sleep_milliseconds(200);
    before = open_handles();
    for (round = 0; round < RACE_ROUNDS; round++) {
        done += race_a_stop(endpoint, round);
    }
    CHECK(done > 0);
    began = milliseconds_now();
    while (open_handles() > before && milliseconds_now() - began < WATCH_MILLISECONDS) {
        sleep_milliseconds(10);
    }
    CHECK(open_handles() <= before);
    free_pump_host(&exporter);
}

int main(void) {
    CHECK(endpoints_begin());
    RUN_CASE(check_the_table_refuses_what_it_cannot_serve);
    RUN_CASE(check_a_staged_call_crosses_two_pumps);
    RUN_CASE(check_a_waiting_drain_thread_has_its_call_written_and_answered);
    RUN_CASE(check_an_ended_connection_is_handed_back_and_unlisted);
    RUN_CASE(check_a_connect_reads_nothing_of_a_connection_ended_while_it_returns);
    RUN_CASE(check_writes_and_resumes_pass_held_records_and_hosts_that_do_not_drain);
    RUN_CASE(check_a_pool_without_threads_refuses_its_calls_and_ends_nothing);
#if !defined(_WIN32)
    RUN_CASE(check_answers_that_arrived_before_the_end_are_read);
#endif
#if defined(__linux__)
    RUN_CASE(check_a_peer_that_stops_receiving_and_stays_is_ended);
#endif
    RUN_CASE(check_an_end_while_paused_is_heard_at_once);
    RUN_CASE(check_two_full_transports_drain_once_one_host_does);
    RUN_CASE(check_a_stop_with_calls_in_flight);
    RUN_CASE(check_a_stopped_pump_refuses_a_listen);
    RUN_CASE(check_a_connect_that_waits_ends_soon_after_a_stop);
    RUN_CASE(check_a_pump_that_stopped_connecting_keeps_what_it_has);
    RUN_CASE(check_a_stop_is_told_apart_from_the_other_sides_end);
    RUN_CASE(check_an_endpoint_answers_why_it_cannot_be_used);
    RUN_CASE(check_a_stop_races_connects_to_a_live_listener);
    endpoints_end();
    return check_summary("wire_pump_test");
}
