/**
 * @file
 * The driver's release lane, fed records directly: which record waits for which release, that a provider's releases
 * run alongside each other, and what draining thousands of held records costs.
 */
#include "../src/wire_driver.c"

#include "check.h"

#define GATES 4u

/** What the callbacks saw, guarded by `lock`: the releases running per gated token, and what overtook them. */
typedef struct lane_host {
    weivel_standard_lock *lock;
    uint64_t gated[GATES];
    int open[GATES];
    int running[GATES];
    int releases_done;
    int let_goes;
    int let_go_while_running;
    int idle_while_running;
    int idle_calls;
    /** How many LET_GOs had returned when the last PROVIDER_IDLE and the last ENDED were called. */
    int let_goes_before_idle;
    int let_goes_before_ended;
    int ended_while_running;
    uint64_t ended[8];
    int ended_count;
    /** A value released whose release waits for the gate of its place, whatever its token. */
    uint64_t gated_released[GATES];
} lane_host;

static lane_host seen;

static int gate_of(uint64_t token, uint64_t released) {
    uint32_t at;
    int gate = -1;
    weivel_standard_lock_acquire(seen.lock);
    for (at = 0; at < GATES && gate < 0; at++) {
        if ((seen.gated[at] == token && token != 0) || (seen.gated_released[at] == released && released != 0)) {
            gate = (int)at;
        }
    }
    weivel_standard_lock_release(seen.lock);
    return gate;
}

static int any_running(void) {
    uint32_t at;
    int running = 0;
    for (at = 0; at < GATES; at++) {
        running += seen.running[at];
    }
    return running > 0;
}

static void on_release(void *context, uint64_t token, uint64_t connection, uint32_t capability, uint32_t operation,
                       uint64_t released) {
    int gate = gate_of(token, released);
    (void)context;
    (void)connection;
    (void)capability;
    (void)operation;
    if (token >= 1000000u) {
        weivel_standard_thread_sleep(1);
    }
    if (gate >= 0) {
        int open;
        weivel_standard_lock_acquire(seen.lock);
        seen.running[gate]++;
        weivel_standard_lock_release(seen.lock);
        do {
            weivel_standard_thread_sleep(1);
            weivel_standard_lock_acquire(seen.lock);
            open = seen.open[gate];
            weivel_standard_lock_release(seen.lock);
        } while (!open);
        weivel_standard_lock_acquire(seen.lock);
        seen.running[gate]--;
        weivel_standard_lock_release(seen.lock);
    }
    weivel_standard_lock_acquire(seen.lock);
    seen.releases_done++;
    weivel_standard_lock_release(seen.lock);
}

static void on_let_go(void *context, uint64_t token, uint64_t reference, uint64_t generation) {
    (void)context;
    (void)token;
    (void)reference;
    (void)generation;
    weivel_standard_lock_acquire(seen.lock);
    seen.let_go_while_running |= any_running();
    seen.let_goes++;
    weivel_standard_lock_release(seen.lock);
}

static void on_idle(void *context, uint64_t provider) {
    (void)context;
    (void)provider;
    weivel_standard_lock_acquire(seen.lock);
    seen.idle_while_running |= any_running();
    seen.idle_calls++;
    seen.let_goes_before_idle = seen.let_goes;
    weivel_standard_lock_release(seen.lock);
}

static void on_ended(void *context, uint64_t connection, uint32_t why, const char *detail) {
    (void)context;
    (void)why;
    (void)detail;
    weivel_standard_lock_acquire(seen.lock);
    seen.ended_while_running |= any_running();
    seen.let_goes_before_ended = seen.let_goes;
    if (seen.ended_count < 8) {
        seen.ended[seen.ended_count] = connection;
    }
    seen.ended_count++;
    weivel_standard_lock_release(seen.lock);
}

static void put64(uint8_t *at, uint64_t value) {
    wire_put_u64(at, value);
}

static void push_release(weivel_standard_wire_driver *driver, uint64_t token, uint64_t connection, uint64_t released) {
    uint8_t record[RELEASE_BYTES];
    memset(record, 0, sizeof record);
    wire_put_u32(record, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RELEASE);
    wire_put_u32(record + 4, RELEASE_BYTES);
    put64(record + 8, token);
    put64(record + 16, connection);
    wire_put_u32(record + 28, 1);
    put64(record + 32, released);
    act_on_lane_record(driver, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RELEASE, record, sizeof record);
}

static void push_let_go(weivel_standard_wire_driver *driver, uint64_t token) {
    uint8_t record[32];
    memset(record, 0, sizeof record);
    wire_put_u32(record, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LET_GO);
    wire_put_u32(record + 4, 32);
    put64(record + 8, token);
    put64(record + 16, 7);
    put64(record + 24, 7);
    act_on_lane_record(driver, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LET_GO, record, sizeof record);
}

static void push_ended(weivel_standard_wire_driver *driver, uint64_t connection) {
    lane_item item;
    memset(&item, 0, sizeof item);
    item.kind = LANE_ENDED;
    item.first = connection;
    item.connection = connection;
    lane_push(driver, &item);
}

static void push_idle(weivel_standard_wire_driver *driver, uint64_t token) {
    lane_item item;
    memset(&item, 0, sizeof item);
    item.kind = LANE_PROVIDER_IDLE;
    item.first = token;
    item.has_provider = 1;
    item.provider = token;
    lane_push(driver, &item);
}

static weivel_standard_wire_driver *make_driver(uint32_t ceiling) {
    weivel_standard_wire_driver_callbacks callbacks;
    weivel_standard_wire_driver_options options;
    weivel_standard_wire_driver *driver = NULL;
    memset(&callbacks, 0, sizeof callbacks);
    callbacks.size = (uint32_t)sizeof callbacks;
    callbacks.release = on_release;
    callbacks.let_go = on_let_go;
    callbacks.provider_idle = on_idle;
    callbacks.ended = on_ended;
    memset(&options, 0, sizeof options);
    options.size = (uint32_t)sizeof options;
    options.callbacks = &callbacks;
    options.thread_ceiling = ceiling;
    CHECK(weivel_standard_wire_driver_create(&options, &driver) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    return driver;
}

/** Whether `milliseconds` passed since `began`, by the clock, since a sleep of 1 lasts a scheduler tick on Windows. */
static int passed(unsigned long long began, unsigned milliseconds) {
    return (unsigned long long)weivel_standard_wire_stream_now() - began >= milliseconds;
}

/** Waits for the lane to empty, checks it found nothing out of step with its lists, and destroys the driver. */
static void finish(weivel_standard_wire_driver *driver) {
    unsigned long long began = (unsigned long long)weivel_standard_wire_stream_now();
    uint32_t live = 1;
    uint32_t faults = 0;
    while (!passed(began, 10000u) && live != 0) {
        weivel_standard_lock_acquire(driver->lane_lock);
        live = driver->lane_live;
        faults = driver->lane_faults;
        weivel_standard_lock_release(driver->lane_lock);
        if (live != 0) {
            weivel_standard_thread_sleep(1);
        }
    }
    CHECK(live == 0);
    CHECK(faults == 0);
    weivel_standard_wire_driver_destroy(driver);
}

static void reset(void) {
    weivel_standard_lock *lock = seen.lock;
    memset(&seen, 0, sizeof seen);
    seen.lock = lock;
}

static void gate(uint32_t at, uint64_t token) {
    weivel_standard_lock_acquire(seen.lock);
    seen.gated[at] = token;
    weivel_standard_lock_release(seen.lock);
}

static void open_gate(uint32_t at) {
    weivel_standard_lock_acquire(seen.lock);
    seen.open[at] = 1;
    weivel_standard_lock_release(seen.lock);
}

static int read_locked(const int *field) {
    int value;
    weivel_standard_lock_acquire(seen.lock);
    value = *field;
    weivel_standard_lock_release(seen.lock);
    return value;
}

static int await_at_least(const int *field, int least, unsigned milliseconds) {
    unsigned long long began = (unsigned long long)weivel_standard_wire_stream_now();
    while (!passed(began, milliseconds) && read_locked(field) < least) {
        weivel_standard_thread_sleep(1);
    }
    return read_locked(field) >= least;
}

static int await_running(uint32_t at) {
    return await_at_least(&seen.running[at], 1, 10000u);
}

static void open_every_gate(void) {
    uint32_t at;
    for (at = 0; at < GATES; at++) {
        open_gate(at);
    }
}

/**
 * An adopted definition is served as a provider whose token is its adoption token: its LET_GO waits for a release
 * that provider runs, although that release names another value released.
 */
static void check_a_let_go_waits_for_its_definition_served_as_a_provider(void) {
    weivel_standard_wire_driver *driver = make_driver(0);
    reset();
    gate(0, 500);
    push_release(driver, 500, 3, 9);
    CHECK(await_running(0));
    push_let_go(driver, 500);
    weivel_standard_thread_sleep(100);
    CHECK(read_locked(&seen.let_goes) == 0);
    open_every_gate();
    CHECK(await_at_least(&seen.let_goes, 1, 10000u));
    finish(driver);
    CHECK(seen.let_go_while_running == 0);
}

/**
 * Two providers release one value, both blocking: the LET_GO of it waits for both, whichever returns first, rather
 * than for the first or the latest alone.
 */
static void check_a_let_go_waits_for_every_release_of_its_value(int open_latest_first) {
    weivel_standard_wire_driver *driver = make_driver(0);
    reset();
    gate(0, 100);
    gate(1, 200);
    push_release(driver, 100, 3, 42);
    push_release(driver, 200, 4, 42);
    CHECK(await_running(0) && await_running(1));
    push_let_go(driver, 42);
    open_gate(open_latest_first ? 1 : 0);
    CHECK(await_at_least(&seen.releases_done, 1, 10000u));
    weivel_standard_thread_sleep(100);
    CHECK(read_locked(&seen.let_goes) == 0);
    open_every_gate();
    CHECK(await_at_least(&seen.let_goes, 1, 10000u));
    finish(driver);
    CHECK(seen.let_go_while_running == 0);
}

/** One provider's releases run alongside each other: a second returns while the first blocks. */
static void check_a_providers_releases_run_alongside_each_other(void) {
    weivel_standard_wire_driver *driver = make_driver(0);
    reset();
    weivel_standard_lock_acquire(seen.lock);
    seen.gated_released[0] = 1;
    weivel_standard_lock_release(seen.lock);
    push_release(driver, 100, 3, 1);
    CHECK(await_running(0));
    push_release(driver, 100, 3, 2);
    CHECK(await_at_least(&seen.releases_done, 1, 2000u));
    open_every_gate();
    finish(driver);
}

/**
 * An ENDED waits for its own connection's releases and for the LET_GO waiting for one of them, and not for another
 * connection's.
 */
static void check_an_ended_waits_for_its_own_connection_only(void) {
    weivel_standard_wire_driver *driver = make_driver(0);
    reset();
    gate(0, 100);
    push_release(driver, 100, 3, 42);
    CHECK(await_running(0));
    push_release(driver, 300, 4, 43);
    push_let_go(driver, 42);
    push_ended(driver, 4);
    push_ended(driver, 3);
    CHECK(await_at_least(&seen.ended_count, 1, 2000u));
    weivel_standard_thread_sleep(100);
    CHECK(read_locked(&seen.ended_count) == 1 && seen.ended[0] == 4);
    open_every_gate();
    CHECK(await_at_least(&seen.ended_count, 2, 10000u));
    finish(driver);
    CHECK(seen.ended[1] == 3);
}

/**
 * An ENDED waits for a LET_GO tied to its connection's release even once that release returned, while the LET_GO
 * still waits for another provider's release of the same value.
 */
static void check_an_ended_waits_for_a_let_go_tied_to_its_connection(void) {
    weivel_standard_wire_driver *driver = make_driver(0);
    reset();
    gate(0, 100);
    gate(1, 200);
    push_release(driver, 100, 3, 42);
    push_release(driver, 200, 4, 42);
    CHECK(await_running(0) && await_running(1));
    push_let_go(driver, 42);
    open_gate(1);
    push_ended(driver, 4);
    CHECK(await_at_least(&seen.releases_done, 1, 10000u));
    weivel_standard_thread_sleep(100);
    CHECK(read_locked(&seen.ended_count) == 0);
    open_every_gate();
    CHECK(await_at_least(&seen.ended_count, 1, 10000u));
    finish(driver);
}

/**
 * A LET_GO waits only for the releases of its value pushed before it: a release of the same value pushed after it, as
 * a reused token or a native pointer equal to it gives, never holds it.
 */
static void check_a_let_go_waits_for_no_later_release(void) {
    weivel_standard_wire_driver *driver = make_driver(0);
    reset();
    gate(0, 100);
    gate(1, 200);
    push_release(driver, 100, 3, 42);
    CHECK(await_running(0));
    push_let_go(driver, 42);
    push_release(driver, 200, 4, 42);
    CHECK(await_running(1));
    open_gate(0);
    CHECK(await_at_least(&seen.let_goes, 1, 10000u));
    CHECK(read_locked(&seen.running[1]) == 1);
    open_every_gate();
    finish(driver);
}

#define LATER_RELEASES 20u

/**
 * Later releases of the value, one provider's, all still running, never starve the LET_GO of it or the ENDED of the
 * connection its earlier release ended a holding of.
 */
static void check_later_releases_starve_neither_a_let_go_nor_an_ended(void) {
    weivel_standard_wire_driver *driver = make_driver(0);
    uint32_t at;
    reset();
    gate(0, 100);
    gate(1, 201);
    push_release(driver, 100, 3, 42);
    CHECK(await_running(0));
    push_let_go(driver, 42);
    push_ended(driver, 3);
    for (at = 0; at < LATER_RELEASES; at++) {
        push_release(driver, 201, 9, 42);
    }
    CHECK(await_at_least(&seen.running[1], (int)LATER_RELEASES, 10000u));
    open_gate(0);
    CHECK(await_at_least(&seen.let_goes, 1, 10000u));
    CHECK(await_at_least(&seen.ended_count, 1, 10000u));
    CHECK(read_locked(&seen.running[1]) == (int)LATER_RELEASES);
    CHECK(seen.let_goes_before_ended == 1);
    open_every_gate();
    finish(driver);
}

/** A PROVIDER_IDLE waits only for its provider's releases pushed before it, not one of a provider provided again. */
static void check_a_provider_idle_waits_for_no_later_release(void) {
    weivel_standard_wire_driver *driver = make_driver(0);
    reset();
    weivel_standard_lock_acquire(seen.lock);
    seen.gated_released[0] = 8;
    seen.gated_released[1] = 9;
    weivel_standard_lock_release(seen.lock);
    push_release(driver, 100, 5, 8);
    CHECK(await_running(0));
    push_idle(driver, 100);
    push_release(driver, 100, 6, 9);
    CHECK(await_running(1));
    weivel_standard_thread_sleep(100);
    CHECK(read_locked(&seen.idle_calls) == 0);
    open_gate(0);
    CHECK(await_at_least(&seen.idle_calls, 1, 10000u));
    CHECK(read_locked(&seen.running[1]) == 1);
    open_every_gate();
    finish(driver);
}

/**
 * A PROVIDER_IDLE waits for a LET_GO tied to its provider even once that provider's release returned, while the
 * LET_GO still waits for another provider's release of the same value.
 */
static void check_a_provider_idle_waits_for_a_let_go_tied_to_its_provider(void) {
    weivel_standard_wire_driver *driver = make_driver(0);
    reset();
    gate(0, 100);
    gate(1, 200);
    push_release(driver, 100, 3, 42);
    push_release(driver, 200, 4, 42);
    CHECK(await_running(0) && await_running(1));
    push_let_go(driver, 42);
    push_idle(driver, 100);
    open_gate(0);
    CHECK(await_at_least(&seen.releases_done, 1, 10000u));
    weivel_standard_thread_sleep(100);
    CHECK(read_locked(&seen.idle_calls) == 0);
    open_every_gate();
    CHECK(await_at_least(&seen.idle_calls, 1, 10000u));
    finish(driver);
    CHECK(seen.let_goes_before_idle == 1);
}

#define MANY_TIES 6u

/**
 * A LET_GO waiting for releases of many providers on many connections is tied to every one of them, however many: the
 * ENDED and PROVIDER_IDLE of the last wait for it, and an ENDED of a connection none of them used does not.
 */
static void check_a_let_go_is_tied_to_every_provider_and_connection(void) {
    weivel_standard_wire_driver *driver = make_driver(0);
    uint32_t at;
    reset();
    weivel_standard_lock_acquire(seen.lock);
    seen.gated_released[0] = 42;
    weivel_standard_lock_release(seen.lock);
    for (at = 0; at < MANY_TIES; at++) {
        push_release(driver, 101 + at, 11 + at, 42);
    }
    CHECK(await_at_least(&seen.running[0], (int)MANY_TIES, 10000u));
    push_let_go(driver, 42);
    push_ended(driver, 77);
    CHECK(await_at_least(&seen.ended_count, 1, 10000u));
    CHECK(read_locked(&seen.let_goes) == 0);
    push_ended(driver, 11 + MANY_TIES - 1);
    push_idle(driver, 101 + MANY_TIES - 1);
    weivel_standard_thread_sleep(100);
    CHECK(read_locked(&seen.ended_count) == 1 && read_locked(&seen.idle_calls) == 0);
    open_every_gate();
    CHECK(await_at_least(&seen.ended_count, 2, 10000u));
    CHECK(await_at_least(&seen.idle_calls, 1, 10000u));
    finish(driver);
    CHECK(seen.ended[0] == 77 && seen.ended[1] == 11 + MANY_TIES - 1);
    CHECK(seen.let_goes_before_ended == 1 && seen.let_goes_before_idle == 1);
}

/** A connection the drain signals, made without a transport: only its flags are read. */
static driver_connection *add_connection(weivel_standard_wire_driver *driver, uint64_t id) {
    driver_connection *connection = weivel_standard_memory_allocate_zeroed(1, sizeof *connection);
    CHECK(connection != NULL);
    connection->driver = driver;
    connection->id = id;
    connection->lock = weivel_standard_lock_create();
    CHECK(connection->lock != NULL);
    weivel_standard_lock_acquire(driver->lock);
    connection->next = driver->connections;
    driver->connections = connection;
    weivel_standard_lock_release(driver->lock);
    return connection;
}

static void remove_connection(weivel_standard_wire_driver *driver, driver_connection *connection) {
    weivel_standard_lock_acquire(driver->lock);
    CHECK(driver->connections == connection);
    driver->connections = connection->next;
    weivel_standard_lock_release(driver->lock);
    weivel_standard_lock_destroy(connection->lock);
    weivel_standard_memory_release(connection);
}

static int connection_flag(driver_connection *connection, const int *flag) {
    int value;
    weivel_standard_lock_acquire(connection->lock);
    value = *flag;
    weivel_standard_lock_release(connection->lock);
    return value;
}

static int await_flag(driver_connection *connection, const int *flag, int wanted) {
    unsigned long long began = (unsigned long long)weivel_standard_wire_stream_now();
    while (!passed(began, 10000u) && connection_flag(connection, flag) != wanted) {
        weivel_standard_thread_sleep(1);
    }
    return connection_flag(connection, flag) == wanted;
}

static uint64_t resumes_of(driver_connection *connection) {
    uint64_t resumes;
    weivel_standard_lock_acquire(connection->lock);
    resumes = connection->resumes;
    weivel_standard_lock_release(connection->lock);
    return resumes;
}

/** Waits until the drain handed the connection `wanted` RESUME records. */
static int await_resumes(driver_connection *connection, uint64_t wanted) {
    unsigned long long began = (unsigned long long)weivel_standard_wire_stream_now();
    while (!passed(began, 10000u) && resumes_of(connection) != wanted) {
        weivel_standard_thread_sleep(1);
    }
    return resumes_of(connection) == wanted;
}

/** Queues a record in the engine as the engine queues its own, which wakes the drain. */
static void queue_record(weivel_standard_wire_driver *driver, const uint8_t *record, size_t length) {
    engine_queue_record(ENGINE_OF(driver->engine), NULL, record, length);
}

static void queue_signal(weivel_standard_wire_driver *driver, uint32_t kind, uint64_t connection) {
    uint8_t record[16];
    wire_put_u32(record, kind);
    wire_put_u32(record + 4, 16);
    put64(record + 8, connection);
    queue_record(driver, record, sizeof record);
}

static void queue_release(weivel_standard_wire_driver *driver, uint64_t token, uint64_t connection, uint64_t released) {
    uint8_t record[RELEASE_BYTES];
    memset(record, 0, sizeof record);
    wire_put_u32(record, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RELEASE);
    wire_put_u32(record + 4, RELEASE_BYTES);
    put64(record + 8, token);
    put64(record + 16, connection);
    put64(record + 32, released);
    queue_record(driver, record, sizeof record);
}

static void queue_let_go(weivel_standard_wire_driver *driver, uint64_t token) {
    uint8_t record[32];
    memset(record, 0, sizeof record);
    wire_put_u32(record, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_LET_GO);
    wire_put_u32(record + 4, 32);
    put64(record + 8, token);
    queue_record(driver, record, sizeof record);
}

#define HELD_PAST_ENTRIES 5000u

/**
 * The drain hands on an OUTGOING and a RESUME queued behind more held records than the engine's `entries` bound,
 * since the lane holds every record pushed and never makes the drain wait.
 */
static void check_the_drain_signals_past_thousands_of_held_records(void) {
    weivel_standard_wire_driver *driver = make_driver(0);
    driver_connection *connection = add_connection(driver, 9);
    uint32_t at;
    reset();
    gate(0, 100);
    queue_release(driver, 100, 3, 42);
    CHECK(await_running(0));
    for (at = 0; at < HELD_PAST_ENTRIES; at++) {
        queue_let_go(driver, 42);
    }
    queue_signal(driver, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_OUTGOING, 9);
    queue_signal(driver, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RESUME, 9);
    CHECK(await_flag(connection, &connection->write_wanted, 1));
    CHECK(await_resumes(connection, 1));
    CHECK(read_locked(&seen.let_goes) == 0);
    open_every_gate();
    CHECK(await_at_least(&seen.let_goes, (int)HELD_PAST_ENTRIES, 10000u));
    remove_connection(driver, connection);
    finish(driver);
}

static void refuse_lane_memory(weivel_standard_wire_driver *driver, int refused) {
    weivel_standard_lock_acquire(driver->lane_lock);
    lane_memory_refused = refused;
    weivel_standard_lock_release(driver->lane_lock);
}

/**
 * While the lane has no memory for a release, the drain still hands on every OUTGOING and RESUME behind it, those it
 * drained with it and those queued later, and the release lane records behind it wait in their order.
 */
static void check_the_drain_signals_while_the_lane_has_no_memory(void) {
    weivel_standard_wire_driver *driver = make_driver(0);
    driver_connection *connection = add_connection(driver, 9);
    reset();
    refuse_lane_memory(driver, 1);
    gate(0, 100);
    queue_release(driver, 100, 3, 42);
    queue_let_go(driver, 42);
    queue_signal(driver, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_OUTGOING, 9);
    queue_signal(driver, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_RESUME, 9);
    CHECK(await_flag(connection, &connection->write_wanted, 1));
    CHECK(await_resumes(connection, 1));
    signal_connection(connection, &connection->write_wanted, 0);
    queue_signal(driver, WEIVEL_STANDARD_WIRE_ENGINE_RECORD_OUTGOING, 9);
    CHECK(await_flag(connection, &connection->write_wanted, 1));
    CHECK(read_locked(&seen.running[0]) == 0 && read_locked(&seen.let_goes) == 0);
    refuse_lane_memory(driver, 0);
    CHECK(await_running(0));
    weivel_standard_thread_sleep(100);
    CHECK(read_locked(&seen.let_goes) == 0);
    open_every_gate();
    CHECK(await_at_least(&seen.let_goes, 1, 10000u));
    remove_connection(driver, connection);
    finish(driver);
}

#define HELD 1500u
#define DRAIN_BOUND_MILLISECONDS 10000u

/** Thousands of held records drain in a bounded time once what they wait for returned. */
static void check_held_records_drain_promptly(void) {
    weivel_standard_wire_driver *driver = make_driver(4);
    unsigned long long began;
    uint32_t at;
    reset();
    for (at = 0; at < HELD; at++) {
        push_release(driver, 1000000u + at, 3, 7000000u + at);
    }
    for (at = 0; at < HELD; at++) {
        push_let_go(driver, 7000000u + HELD - 1);
    }
    began = (unsigned long long)weivel_standard_wire_stream_now();
    CHECK(await_at_least(&seen.let_goes, (int)HELD, DRAIN_BOUND_MILLISECONDS));
    CHECK((unsigned long long)weivel_standard_wire_stream_now() - began < DRAIN_BOUND_MILLISECONDS);
    finish(driver);
}

int main(void) {
    seen.lock = weivel_standard_lock_create();
    check_a_providers_releases_run_alongside_each_other();
    check_a_let_go_waits_for_its_definition_served_as_a_provider();
    check_a_let_go_waits_for_every_release_of_its_value(1);
    check_a_let_go_waits_for_every_release_of_its_value(0);
    check_an_ended_waits_for_its_own_connection_only();
    check_an_ended_waits_for_a_let_go_tied_to_its_connection();
    check_a_let_go_waits_for_no_later_release();
    check_later_releases_starve_neither_a_let_go_nor_an_ended();
    check_a_provider_idle_waits_for_no_later_release();
    check_a_provider_idle_waits_for_a_let_go_tied_to_its_provider();
    check_a_let_go_is_tied_to_every_provider_and_connection();
    check_the_drain_signals_past_thousands_of_held_records();
    check_the_drain_signals_while_the_lane_has_no_memory();
    check_held_records_drain_promptly();
    weivel_standard_lock_destroy(seen.lock);
    return check_summary("wire_lane_test");
}
