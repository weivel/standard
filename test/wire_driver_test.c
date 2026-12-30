#include "check.h"
#include "test_threads.h"

#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "lock.h"
#include "weivel/wire_driver.h"
#include "wire/endpoints.h"
#include "wire/probe.h"
#include "wire/samples.h"
#include "wire_bytes.h"
#include "wire_engine_internal.h"
#include "wire/kinds.h"

/** What a host's callbacks saw, guarded by `lock`, as the drain thread reports it. */
typedef struct host {
    weivel_standard_lock *lock;
    weivel_standard_wire_driver *driver;
    uint64_t mirror;
    uint64_t withdrawn;
    uint64_t idle;
    /** The connection an export accepted, the export it serves, and an import's providers listed plus 1. */
    uint64_t accepted;
    uint64_t accepted_export;
    uint64_t listed;
    int ended;
    /** The longest import name, identity or capability any `mirror` call handed over. */
    size_t longest_name;
    /** A served host's gated call: set when its `serve` began, and what lets it answer. */
    guarded_flag entered;
    guarded_flag gate;
    /** The gated call's flags as its `serve` read them once let go, and its `answer`'s outcome, each plus 1. */
    uint64_t late_flags;
    uint64_t late_answer;
    /** The last `release`: the provider's token, the capability and the operation each plus 1, and what it released. */
    uint64_t released_token;
    uint64_t released_connection;
    uint64_t released_capability;
    uint64_t released_operation;
    uint64_t released;
    /** What each natively served `open` answers as its cursor, one byte apart, and how many it answered. */
    char cursor[64];
    size_t opened;
    /** Set when every natively served `open` answers the handle 1, as a provider counting its handles from 1 does. */
    int answers_one;
    /** A reference the next `release` releases through the engine, which queues its LET_GO from the release thread. */
    uint64_t release_on_release;
    /** How many releases reached `release`, and how long `ended` takes. */
    uint64_t releases;
    unsigned ended_milliseconds;
    /** How long `connected` holds the drain thread, and set once it began doing so. */
    unsigned connected_milliseconds;
    uint64_t connecting;
    /**
     * A subscription `ended` releases through its stand-in when `drop_on_end` ends, and set once that release
     * returned; the subscription was answered by a call that lent a listener.
     */
    const subscriptions *subscriptions_mirror;
    subscription *held_subscription;
    uint64_t drop_on_end;
    guarded_flag dropped;
    /** The capability `mirror` accepts; NULL for the probe. */
    const char *capability;
    /** The entry of `twin` when a mirror stands the probe and `twin` together. */
    uint64_t twin;
    /** The provider a served host provides. */
    uint64_t provider;
    /** How long `release` takes, and what the lane's order let the host see. */
    unsigned release_milliseconds;
    int release_done;
    uint64_t let_go_reference;
    int let_go_before_release_done;
    int idle_before_release_done;
    /**
     * A provider token whose `release` waits for `release_gate`, set once that release began and once it returned;
     * whether a LET_GO of `gated_let_go`, a PROVIDER_IDLE of `gated_provider` or the ENDED of `gated_connection` came
     * before it returned.
     */
    uint64_t gated_release_token;
    uint64_t gated_connection;
    guarded_flag release_entered;
    guarded_flag release_gate;
    int gated_release_returned;
    uint64_t gated_let_go;
    uint64_t gated_provider;
    int overtook_gated_release;
    /** Every provider `provider_idle` and every token `let_go` was handed, in order. */
    uint64_t idled[8];
    uint64_t idled_count;
    uint64_t let_go_tokens[8];
    uint64_t let_go_count;
    /** Set when the host serves `receipt_cancellable` natively rather than the probe. */
    int serves_receipts;
    /** Set when the host serves `takes` natively, calling each visitor back through its stand-in from `serve`. */
    int calls_back;
    /** How many calls of the host's adopted listener reached `serve`. */
    uint64_t listener_served;
    /**
     * How many `cancels_ran` calls came, for which connection, how many ENDs had come before the first, and what
     * `count_cancels` of `watched` read as it came.
     */
    int cancels_ran;
    uint64_t cancels_ran_connection;
    int ended_before_cancels_ran;
    int (*count_cancels)(void *watched);
    void *watched;
    int cancels_when_ran;
    /** The export the last ENDED named. */
    uint64_t ended_export;
} host;

/** 1 while the gated release has not returned, the gate set: what comes then overtook it. Under the host's lock. */
static int gated_release_pending(const host *seen) {
    return seen->gated_release_token != 0 && !seen->gated_release_returned;
}

static void remember(uint64_t *list, uint64_t *count, uint64_t value) {
    if (*count < 8) {
        list[*count] = value;
    }
    (*count)++;
}

/** Records an accepted connection; while `connected_milliseconds` is set, holds the drain thread that long first. */
static void on_connected(void *context, uint64_t connection, uint64_t export_id) {
    host *seen = context;
    unsigned milliseconds;
    if (export_id == 0) {
        return;
    }
    weivel_standard_lock_acquire(seen->lock);
    milliseconds = seen->connected_milliseconds;
    seen->connecting = (uint64_t)(milliseconds > 0);
    weivel_standard_lock_release(seen->lock);
    if (milliseconds > 0) {
        sleep_milliseconds(milliseconds);
    }
    weivel_standard_lock_acquire(seen->lock);
    seen->accepted = connection;
    seen->accepted_export = export_id;
    weivel_standard_lock_release(seen->lock);
}

static void on_listed(void *context, uint64_t connection, uint32_t providers) {
    host *seen = context;
    (void)connection;
    weivel_standard_lock_acquire(seen->lock);
    seen->listed = (uint64_t)providers + 1;
    weivel_standard_lock_release(seen->lock);
}

/** 1 for a mirror of exactly the probe and `twin`, in either order. */
static int stands_probe_and_twin(size_t count, const weivel_standard_wire_driver_capability *capabilities) {
    return count == 2 &&
           ((strcmp(capabilities[0].capability, "probe") == 0 && strcmp(capabilities[1].capability, "twin") == 0) ||
            (strcmp(capabilities[0].capability, "twin") == 0 && strcmp(capabilities[1].capability, "probe") == 0));
}

/** A host standing the fixture's probe: `mirror` keeps the entry its stand-in is asked for. */
static void on_mirror(void *context, uint64_t connection, uint64_t mirror, const char *import_name,
                      const char *identity, size_t count, const weivel_standard_wire_driver_capability *capabilities) {
    host *seen = context;
    size_t longest = strlen(import_name) > strlen(identity) ? strlen(import_name) : strlen(identity);
    (void)connection;
    if (count == 1 && strlen(capabilities[0].capability) > longest) {
        longest = strlen(capabilities[0].capability);
    }
    weivel_standard_lock_acquire(seen->lock);
    seen->longest_name = longest;
    weivel_standard_lock_release(seen->lock);
    if (stands_probe_and_twin(count, capabilities)) {
        weivel_standard_wire_driver_api()->mirrored(weivel_standard_wire_driver_engine(seen->driver), mirror,
                                                    WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_ACTIVE);
        weivel_standard_lock_acquire(seen->lock);
        seen->twin = capabilities[strcmp(capabilities[0].capability, "twin") == 0 ? 0 : 1].entry;
        seen->mirror = capabilities[strcmp(capabilities[0].capability, "twin") == 0 ? 1 : 0].entry;
        weivel_standard_lock_release(seen->lock);
        return;
    }
    if (count != 1 || strcmp(capabilities[0].capability, seen->capability == NULL ? "probe" : seen->capability) != 0 ||
        strcmp(import_name, "fixture") != 0 ||
        strcmp(identity, "fixture.identity") != 0) {
        return;
    }
    weivel_standard_wire_driver_api()->mirrored(weivel_standard_wire_driver_engine(seen->driver), mirror,
                                                WEIVEL_STANDARD_WIRE_ENGINE_MIRROR_ACTIVE);
    weivel_standard_lock_acquire(seen->lock);
    seen->mirror = capabilities[0].entry;
    weivel_standard_lock_release(seen->lock);
}

static void on_withdrawn(void *context, uint64_t mirror) {
    host *seen = context;
    weivel_standard_wire_driver_api()->forget(weivel_standard_wire_driver_engine(seen->driver), mirror);
    weivel_standard_lock_acquire(seen->lock);
    seen->withdrawn = mirror;
    weivel_standard_lock_release(seen->lock);
}

static void on_idle(void *context, uint64_t provider) {
    host *seen = context;
    weivel_standard_lock_acquire(seen->lock);
    seen->idle_before_release_done |= seen->release_milliseconds > 0 && !seen->release_done;
    seen->overtook_gated_release |= provider == seen->gated_provider && gated_release_pending(seen);
    remember(seen->idled, &seen->idled_count, provider);
    seen->idle = provider;
    weivel_standard_lock_release(seen->lock);
}

static void on_ended(void *context, uint64_t connection, uint64_t export_id, uint32_t why, const char *detail) {
    host *seen = context;
    unsigned milliseconds;
    const subscriptions *mirror = NULL;
    subscription *held = NULL;
    (void)why;
    (void)detail;
    weivel_standard_lock_acquire(seen->lock);
    seen->ended_export = export_id;
    milliseconds = seen->ended_milliseconds;
    seen->overtook_gated_release |= connection == seen->gated_connection && gated_release_pending(seen);
    if (seen->held_subscription != NULL && connection == seen->drop_on_end) {
        mirror = seen->subscriptions_mirror;
        held = seen->held_subscription;
        seen->held_subscription = NULL;
    }
    weivel_standard_lock_release(seen->lock);
    if (held != NULL) {
        mirror->release_subscription(mirror->context, held);
        flag_set(&seen->dropped);
    }
    if (milliseconds > 0) {
        sleep_milliseconds(milliseconds);
    }
    weivel_standard_lock_acquire(seen->lock);
    seen->ended++;
    weivel_standard_lock_release(seen->lock);
}

static void on_cancels_ran(void *context, uint64_t connection) {
    host *seen = context;
    int cancels;
    weivel_standard_lock_acquire(seen->lock);
    cancels = seen->count_cancels == NULL ? 0 : seen->count_cancels(seen->watched);
    if (seen->cancels_ran == 0) {
        seen->cancels_ran_connection = connection;
        seen->ended_before_cancels_ran = seen->ended;
        seen->cancels_when_ran = cancels;
    }
    seen->cancels_ran++;
    weivel_standard_lock_release(seen->lock);
}

static uint64_t read_seen(host *seen, const uint64_t *field) {
    uint64_t value;
    weivel_standard_lock_acquire(seen->lock);
    value = *field;
    weivel_standard_lock_release(seen->lock);
    return value;
}

static int await_seen(host *seen, const uint64_t *field) {
    time_t deadline = time(NULL) + 10;
    while (read_seen(seen, field) == 0) {
        if (time(NULL) > deadline) {
            return 0;
        }
        sleep_milliseconds(1);
    }
    return 1;
}

static void on_serve(void *context, uint64_t call, uint64_t token, uint32_t capability, uint32_t operation,
                     uint32_t blocking, void *native, const uint8_t *inputs, size_t inputs_length);
static void on_release(void *context, uint64_t token, uint64_t connection, uint32_t capability, uint32_t operation,
                       uint64_t released);
static void on_let_go(void *context, uint64_t token, uint64_t reference, uint64_t generation);

/** The pool's ceiling, 0 for the default, and whether the host serves its HOST and HOST_NATIVE providers. */
static int make_host_serving(host *made, uint32_t thread_ceiling, int serves) {
    weivel_standard_wire_driver_callbacks callbacks;
    weivel_standard_wire_driver_options options;
    memset(made, 0, sizeof *made);
    flag_initialise(&made->entered);
    flag_initialise(&made->gate);
    flag_initialise(&made->dropped);
    flag_initialise(&made->release_entered);
    flag_initialise(&made->release_gate);
    made->lock = weivel_standard_lock_create();
    memset(&callbacks, 0, sizeof callbacks);
    callbacks.size = (uint32_t)sizeof callbacks;
    callbacks.context = made;
    callbacks.mirror = on_mirror;
    callbacks.withdrawn = on_withdrawn;
    callbacks.provider_idle = on_idle;
    callbacks.ended = on_ended;
    callbacks.listed = on_listed;
    callbacks.connected = on_connected;
    callbacks.serve = serves ? on_serve : NULL;
    callbacks.release = on_release;
    callbacks.let_go = on_let_go;
    callbacks.cancels_ran = on_cancels_ran;
    memset(&options, 0, sizeof options);
    options.size = (uint32_t)sizeof options;
    options.callbacks = &callbacks;
    options.thread_ceiling = thread_ceiling;
    return made->lock != NULL &&
           weivel_standard_wire_driver_create(&options, &made->driver) == WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

static int make_host(host *made) {
    return make_host_serving(made, 0, 0);
}

static void free_host(host *made) {
    weivel_standard_wire_driver_destroy(made->driver);
    weivel_standard_lock_destroy(made->lock);
    flag_destroy(&made->entered);
    flag_destroy(&made->gate);
    flag_destroy(&made->dropped);
    flag_destroy(&made->release_entered);
    flag_destroy(&made->release_gate);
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

static void release_nothing(void *context, void *answer) {
    (void)context;
    (void)answer;
}

/**
 * Provides `definition`, served by the engine, as `capability` described by `description`, named `import_name` and
 * `identity`, on a fresh export the exporter listens for at `endpoint`.
 */
static uint64_t provide_described(host *exporter, const void *definition,
                                  const weivel_standard_description *description, const char *endpoint,
                                  const char *capability, const char *import_name, const char *identity) {
    const weivel_standard_wire_engine_functions *api = weivel_standard_wire_driver_api();
    weivel_standard_wire_engine *engine = weivel_standard_wire_driver_engine(exporter->driver);
    const char *capabilities[1];
    weivel_standard_host_export planned;
    weivel_standard_wire_engine_provider described;
    uint64_t export_id = 0;
    uint64_t provider_id = 0;
    capabilities[0] = capability;
    CHECK(api->contract(engine, capability, description, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    memset(&planned, 0, sizeof planned);
    planned.capabilities = capabilities;
    planned.capability_count = 1;
    CHECK(api->export_capabilities(engine, &planned, &export_id) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    memset(&described, 0, sizeof described);
    described.size = (uint32_t)sizeof described;
    described.capability = capability;
    described.import_name = import_name;
    described.identity = identity;
    described.serving = WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_ENGINE;
    described.definition = definition;
    CHECK(api->provide(engine, export_id, &described, &provider_id) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(weivel_standard_wire_driver_listen(exporter->driver, export_id, endpoint, TEST_SECRET, 32, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    return provider_id;
}

static uint64_t provide_named(host *exporter, const probe *provider, const char *endpoint, const char *capability,
                              const char *import_name, const char *identity) {
    return provide_described(exporter, provider, wire_probe_description(), endpoint, capability, import_name,
                             identity);
}

static uint64_t provide_probe(host *exporter, const probe *provider, const char *endpoint) {
    return provide_named(exporter, provider, endpoint, "probe", "fixture", "fixture.identity");
}

static void check_a_call_crosses_two_drivers_over_the_transport(void) {
    host exporter;
    host importer;
    probe provider;
    char endpoint[512];
    uint64_t provider_id;
    uint64_t connection = 0;
    const probe *mirror = NULL;
    uint32_t inverted = 0;
    uint64_t doubled = 0;
    int64_t negated = 0;
    double half = 0;
    size_t grown = 0;
    memset(&provider, 0, sizeof provider);
    provider.size = (uint32_t)sizeof provider;
    provider.scalars = scalars;
    provider.release_reflection = (void (*)(void *, probe_reflection *))release_nothing;
    provider.release_tree = (void (*)(void *, weivel_standard_value_tree *))release_nothing;
    provider.release_outline = (void (*)(void *, probe_outline *))release_nothing;
    provider.release_cursor = (void (*)(void *, probe_cursor *))release_nothing;
    provider.release_refusal = (void (*)(void *, weivel_standard_service_refusal *))release_nothing;
    memset(&importer, 0, sizeof importer);
    CHECK(make_host(&exporter));
    CHECK(make_host(&importer));
    fresh_endpoint(endpoint, sizeof endpoint);
    provider_id = provide_probe(&exporter, &provider, endpoint);
    CHECK(weivel_standard_wire_driver_api()->contract(weivel_standard_wire_driver_engine(importer.driver), "probe",
                                                      wire_probe_description(),
                                                      NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(weivel_standard_wire_driver_connect(importer.driver, endpoint, TEST_SECRET, 32, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_seen(&importer, &importer.mirror));
    CHECK(weivel_standard_wire_driver_api()->stand_in(weivel_standard_wire_driver_engine(importer.driver),
                                                      read_seen(&importer, &importer.mirror),
                                                      (const void **)&mirror) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    if (mirror != NULL) {
        CHECK(mirror->scalars(mirror->context, 1, 4, 7, 9.0, 2, &inverted, &doubled, &negated, &half, &grown) ==
              WEIVEL_STATUS_OK);
        CHECK(inverted == ~1u && doubled == 8 && negated == -7 && half == 4.5 && grown == 3);
    }
    CHECK(weivel_standard_wire_driver_api()->withdraw(weivel_standard_wire_driver_engine(exporter.driver),
                                                      provider_id) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_seen(&importer, &importer.withdrawn));
    CHECK(await_seen(&exporter, &exporter.idle));
    CHECK(read_seen(&exporter, &exporter.idle) == provider_id);
    free_host(&importer);
    free_host(&exporter);
}

/** Well under the transport's drain deadline and a served call's bound alike, and far above a loaded runner's jitter. */
#define PROMPTLY_MILLISECONDS 2000u

/**
 * An export is told each connection it accepted, with the export it serves, and ends it at once: the importer's
 * connection ends, its mirror withdrawn well within the transport's drain deadline, and the withdrawn provider is
 * idle without waiting for its importer.
 */
static void check_an_export_ends_a_connection_it_accepted(void) {
    host exporter;
    host importer;
    probe provider;
    char endpoint[512];
    uint64_t provider_id;
    uint64_t connection = 0;
    unsigned long long began;
    weivel_standard_wire_engine_outcome ending;
    memset(&provider, 0, sizeof provider);
    provider.size = (uint32_t)sizeof provider;
    provider.scalars = scalars;
    provider.release_reflection = (void (*)(void *, probe_reflection *))release_nothing;
    provider.release_tree = (void (*)(void *, weivel_standard_value_tree *))release_nothing;
    provider.release_outline = (void (*)(void *, probe_outline *))release_nothing;
    provider.release_cursor = (void (*)(void *, probe_cursor *))release_nothing;
    provider.release_refusal = (void (*)(void *, weivel_standard_service_refusal *))release_nothing;
    CHECK(make_host(&exporter));
    CHECK(make_host(&importer));
    fresh_endpoint(endpoint, sizeof endpoint);
    provider_id = provide_probe(&exporter, &provider, endpoint);
    CHECK(weivel_standard_wire_driver_api()->contract(weivel_standard_wire_driver_engine(importer.driver), "probe",
                                                      wire_probe_description(),
                                                      NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(weivel_standard_wire_driver_connect(importer.driver, endpoint, TEST_SECRET, 32, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_seen(&importer, &importer.listed));
    CHECK(read_seen(&importer, &importer.listed) == 2);
    CHECK(await_seen(&exporter, &exporter.accepted));
    CHECK(read_seen(&exporter, &exporter.accepted_export) != 0);
    began = milliseconds_now();
    ending = weivel_standard_wire_driver_end(exporter.driver, read_seen(&exporter, &exporter.accepted));
    CHECK(ending == WEIVEL_STANDARD_WIRE_ENGINE_DONE || ending == WEIVEL_STANDARD_WIRE_ENGINE_ENDED);
    CHECK(await_seen(&importer, &importer.withdrawn));
    CHECK(milliseconds_now() - began < PROMPTLY_MILLISECONDS);
    CHECK(weivel_standard_wire_driver_api()->withdraw(weivel_standard_wire_driver_engine(exporter.driver),
                                                      provider_id) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_seen(&exporter, &exporter.idle));
    free_host(&importer);
    free_host(&exporter);
}

static void check_a_wrong_secret_never_lists(void) {
    host exporter;
    host importer;
    probe provider;
    char endpoint[512];
    uint64_t connection = 0;
    memset(&provider, 0, sizeof provider);
    provider.size = (uint32_t)sizeof provider;
    provider.scalars = scalars;
    provider.release_reflection = (void (*)(void *, probe_reflection *))release_nothing;
    provider.release_tree = (void (*)(void *, weivel_standard_value_tree *))release_nothing;
    provider.release_outline = (void (*)(void *, probe_outline *))release_nothing;
    provider.release_cursor = (void (*)(void *, probe_cursor *))release_nothing;
    provider.release_refusal = (void (*)(void *, weivel_standard_service_refusal *))release_nothing;
    memset(&importer, 0, sizeof importer);
    CHECK(make_host(&exporter));
    CHECK(make_host(&importer));
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_probe(&exporter, &provider, endpoint);
    weivel_standard_wire_driver_api()->contract(weivel_standard_wire_driver_engine(importer.driver), "probe",
                                                wire_probe_description(), NULL);
    CHECK(weivel_standard_wire_driver_connect(importer.driver, endpoint, TEST_WRONG_SECRET, 32, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    {
        time_t deadline = time(NULL) + 10;
        int ended = 0;
        while (!ended && time(NULL) <= deadline) {
            weivel_standard_lock_acquire(importer.lock);
            ended = importer.ended;
            weivel_standard_lock_release(importer.lock);
            sleep_milliseconds(1);
        }
        CHECK(ended == 1);
    }
    CHECK(read_seen(&importer, &importer.mirror) == 0);
    free_host(&importer);
    free_host(&exporter);
}

static int await_ended(host *seen, int count) {
    time_t deadline = time(NULL) + 10;
    int ended = 0;
    while (time(NULL) <= deadline) {
        weivel_standard_lock_acquire(seen->lock);
        ended = seen->ended;
        weivel_standard_lock_release(seen->lock);
        if (ended >= count) {
            return 1;
        }
        sleep_milliseconds(1);
    }
    return 0;
}

static probe a_provider(void) {
    probe provider;
    memset(&provider, 0, sizeof provider);
    provider.size = (uint32_t)sizeof provider;
    provider.scalars = scalars;
    provider.release_reflection = (void (*)(void *, probe_reflection *))release_nothing;
    provider.release_tree = (void (*)(void *, weivel_standard_value_tree *))release_nothing;
    provider.release_outline = (void (*)(void *, probe_outline *))release_nothing;
    provider.release_cursor = (void (*)(void *, probe_cursor *))release_nothing;
    provider.release_refusal = (void (*)(void *, weivel_standard_service_refusal *))release_nothing;
    return provider;
}

/**
 * Connects `rounds` times in turn, the first `wrong` of them with another secret, each ended before the next; answers
 * how many of the right-secret rounds were mirrored.
 */
static int mirrored_rounds(int wrong, int rounds) {
    host exporter;
    host importer;
    probe provider = a_provider();
    char endpoint[512];
    int round;
    int mirrored = 0;
    memset(&importer, 0, sizeof importer);
    CHECK(make_host(&exporter));
    CHECK(make_host(&importer));
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_probe(&exporter, &provider, endpoint);
    weivel_standard_wire_driver_api()->contract(weivel_standard_wire_driver_engine(importer.driver), "probe",
                                                wire_probe_description(), NULL);
    for (round = 0; round < rounds; round++) {
        uint64_t connection = 0;
        weivel_standard_lock_acquire(importer.lock);
        importer.mirror = 0;
        weivel_standard_lock_release(importer.lock);
        if (weivel_standard_wire_driver_connect(importer.driver, endpoint, round < wrong ? TEST_WRONG_SECRET : TEST_SECRET,
                                                32, &connection, NULL) != WEIVEL_STANDARD_WIRE_ENGINE_DONE) {
            continue;
        }
        if (round >= wrong && await_seen(&importer, &importer.mirror)) {
            mirrored++;
        }
        if (round >= wrong) {
            weivel_standard_wire_driver_end(importer.driver, connection);
        }
        await_ended(&importer, round + 1);
    }
    free_host(&importer);
    free_host(&exporter);
    return mirrored;
}

static void check_connections_past_the_listeners_census_are_served(void) {
    CHECK(mirrored_rounds(0, 36) == 36);
}

static void check_failed_handshakes_give_their_place_back(void) {
    CHECK(mirrored_rounds(10, 12) == 2);
}

/** A mirror whose names are longer than any fixed room is handed over whole, never cut short. */
static void check_long_names_reach_the_host_whole(void) {
    host exporter;
    host importer;
    probe provider = a_provider();
    char endpoint[512];
    char capability[320];
    char import_name[320];
    char identity[320];
    uint64_t connection = 0;
    memset(capability, 'c', 300);
    memcpy(capability, "probe.", 6);
    capability[300] = 0;
    memset(import_name, 'i', 300);
    import_name[300] = 0;
    memset(identity, 'd', 300);
    identity[300] = 0;
    memset(&importer, 0, sizeof importer);
    CHECK(make_host(&exporter));
    CHECK(make_host(&importer));
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_named(&exporter, &provider, endpoint, capability, import_name, identity);
    CHECK(weivel_standard_wire_driver_api()->contract(weivel_standard_wire_driver_engine(importer.driver), capability,
                                                      wire_probe_description(),
                                                      NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(weivel_standard_wire_driver_connect(importer.driver, endpoint, TEST_SECRET, 32, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_seen(&importer, &importer.listed));
    weivel_standard_lock_acquire(importer.lock);
    CHECK(importer.longest_name == 300);
    weivel_standard_lock_release(importer.lock);
    free_host(&importer);
    free_host(&exporter);
}

/* A host serving its own providers, HOST and HOST_NATIVE, through the driver's `serve`. */

#define HOST_TOKEN 77u
#define OTHER_TOKEN 78u
#define GATED_FLAGS 0x5AFEu
#define PLAIN_FLAGS 0x0Fu
#define SCALARS_ANSWERS 36u

static void set_seen(host *seen, uint64_t *field, uint64_t value) {
    weivel_standard_lock_acquire(seen->lock);
    *field = value;
    weivel_standard_lock_release(seen->lock);
}

static weivel_standard_wire_engine_outcome answer_staged(host *seen, uint64_t call, uint32_t status,
                                                         const uint8_t *staged, size_t length) {
    weivel_standard_wire_engine_area area;
    memset(&area, 0, sizeof area);
    area.size = (uint32_t)sizeof area;
    area.in = staged;
    area.in_capacity = length;
    return weivel_standard_wire_driver_api()->answer(weivel_standard_wire_driver_engine(seen->driver), &area, call,
                                                     status);
}

static uint32_t served_flags(void *native, const uint8_t *inputs, size_t inputs_length) {
    if (native != NULL) {
        return *(const uint32_t *)((void **)native)[0];
    }
    return inputs_length >= 4 ? wire_get_u32(inputs) : 0;
}

/** Writes each of a native call's answers into the empty place its argument points at. */
static void write_native(void **arguments, size_t at, const void *value, size_t size) {
    void *place;
    memcpy(&place, arguments[at], sizeof place);
    memcpy(place, value, size);
}

/** Answers `scalars`, its `grown` 10 higher per capability index, so a caller sees which capability answered. */
static weivel_standard_wire_engine_outcome answer_scalars(host *seen, uint64_t call, uint32_t capability, void *native,
                                                          const uint8_t *inputs) {
    uint8_t staged[SCALARS_ANSWERS];
    uint32_t inverted;
    uint64_t doubled;
    int64_t negated;
    double half;
    uint64_t grown;
    if (native != NULL) {
        void **arguments = native;
        size_t grown_size;
        inverted = ~*(const uint32_t *)arguments[0];
        doubled = *(const uint64_t *)arguments[1] * 2;
        negated = -*(const int64_t *)arguments[2];
        half = *(const double *)arguments[3] / 2;
        grown_size = *(const size_t *)arguments[4] + 1 + 10u * capability;
        write_native(arguments, 5, &inverted, sizeof inverted);
        write_native(arguments, 6, &doubled, sizeof doubled);
        write_native(arguments, 7, &negated, sizeof negated);
        write_native(arguments, 8, &half, sizeof half);
        write_native(arguments, 9, &grown_size, sizeof grown_size);
        return weivel_standard_wire_driver_api()->answer(weivel_standard_wire_driver_engine(seen->driver), NULL, call,
                                                         WEIVEL_STATUS_OK);
    }
    grown = wire_get_u64(inputs + 20);
    memcpy(&half, &grown, sizeof half);
    half /= 2;
    wire_put_u32(staged, ~wire_get_u32(inputs));
    wire_put_u64(staged + 4, wire_get_u64(inputs + 4) * 2);
    wire_put_u64(staged + 12, (uint64_t)(-(int64_t)wire_get_u64(inputs + 12)));
    memcpy(&grown, &half, sizeof grown);
    wire_put_u64(staged + 20, grown);
    wire_put_u64(staged + 28, wire_get_u64(inputs + 28) + 1 + 10u * capability);
    return answer_staged(seen, call, WEIVEL_STATUS_OK, staged, sizeof staged);
}

/** A native `open`: answers the host's cursor, which a RELEASE record hands back to `release`. */
static void open_natively(host *seen, uint64_t call, void *native) {
    probe_cursor *cursor;
    weivel_standard_lock_acquire(seen->lock);
    cursor = seen->answers_one ? (probe_cursor *)(uintptr_t)1u
                               : (probe_cursor *)(void *)(seen->cursor + seen->opened++ % sizeof seen->cursor);
    weivel_standard_lock_release(seen->lock);
    write_native(native, 1, &cursor, sizeof cursor);
    CHECK(weivel_standard_wire_driver_api()->answer(weivel_standard_wire_driver_engine(seen->driver), NULL, call,
                                                    WEIVEL_STATUS_OK) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
}

#define CURSOR_TOKEN 4242u

/** The token a provider's staged `open` adopts its cursor as, one per provider. */
static uint64_t cursor_token_of(uint64_t token) {
    return token == HOST_TOKEN ? CURSOR_TOKEN : CURSOR_TOKEN + token;
}

/** A staged `open`: adopts a handle and answers its reference, which RELEASE and then LET_GO hand back. */
static void open_staged(host *seen, uint64_t call, uint64_t token) {
    weivel_standard_wire_engine_adoption adoption;
    uint64_t reference = 0;
    uint64_t generation = 0;
    uint8_t answers[8];
    memset(&adoption, 0, sizeof adoption);
    adoption.size = (uint32_t)sizeof adoption;
    adoption.kind = WEIVEL_STANDARD_WIRE_ENGINE_ADOPT_HANDLE;
    adoption.token = cursor_token_of(token);
    adoption.handle_type = "probe_cursor";
    CHECK(weivel_standard_wire_driver_api()->adopt(weivel_standard_wire_driver_engine(seen->driver), &adoption,
                                                   &reference, &generation) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    wire_put_u64(answers, reference);
    CHECK(answer_staged(seen, call, WEIVEL_STATUS_OK, answers, sizeof answers) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
}

enum { RECEIPTS_WAIT, RECEIPTS_CANCEL };

/** A native `receipt_cancellable`: `wait` holds until the gate opens, `cancel` opens it and answers the cursor. */
static void serve_receipts(host *seen, uint64_t call, uint32_t operation, void *native) {
    cancel_receipt *receipt = (cancel_receipt *)(void *)seen->cursor;
    if (operation == RECEIPTS_WAIT) {
        flag_set(&seen->entered);
        while (!flag_read(&seen->gate)) {
            sleep_milliseconds(1);
        }
    } else {
        write_native(native, 1, &receipt, sizeof receipt);
        flag_set(&seen->gate);
    }
    CHECK(weivel_standard_wire_driver_api()->answer(weivel_standard_wire_driver_engine(seen->driver), NULL, call,
                                                    WEIVEL_STATUS_OK) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
}

static int is_serving_receipts(host *seen) {
    int serves;
    weivel_standard_lock_acquire(seen->lock);
    serves = seen->serves_receipts;
    weivel_standard_lock_release(seen->lock);
    return serves;
}

/**
 * Serves `scalars` and `open`. A call of GATED_FLAGS waits for the gate, which every test opens however its
 * checks went, then reads its inputs again, so a copy the driver freed or shared with a later record reads wrong.
 */
#define LISTENER_TOKEN 4242u

/**
 * Answers a call of the host's adopted listener OK with no answers, counting it; or serves `visit` natively by calling
 * its visitor back through the stand-in from `serve` itself, as a provider calling C synchronously does, answering the
 * call back's status.
 */
static void serve_by_calling_back(host *seen, uint64_t call, uint64_t token, void *native) {
    weivel_standard_wire_engine *engine = weivel_standard_wire_driver_engine(seen->driver);
    weivel_standard_wire_engine_area nothing;
    weivel_status status = WEIVEL_STATUS_OK;
    memset(&nothing, 0, sizeof nothing);
    nothing.size = (uint32_t)sizeof nothing;
    if (token == LISTENER_TOKEN) {
        weivel_standard_lock_acquire(seen->lock);
        seen->listener_served++;
        weivel_standard_lock_release(seen->lock);
        CHECK(weivel_standard_wire_driver_api()->answer(engine, &nothing, call, (uint32_t)status) ==
              WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        return;
    } else {
        void **arguments = native;
        const listener *visitor = NULL;
        memcpy(&visitor, arguments[1], sizeof visitor);
        status = visitor == NULL ? WEIVEL_STATUS_MALFORMED : visitor->hear(visitor->context, 3);
    }
    CHECK(weivel_standard_wire_driver_api()->answer(engine, NULL, call, (uint32_t)status) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
}

static void on_serve(void *context, uint64_t call, uint64_t token, uint32_t capability, uint32_t operation,
                     uint32_t blocking, void *native, const uint8_t *inputs, size_t inputs_length) {
    host *seen = context;
    weivel_standard_wire_engine_outcome outcome;
    uint32_t flags;
    (void)blocking;
    if (token == LISTENER_TOKEN || seen->calls_back) {
        serve_by_calling_back(seen, call, token, native);
        return;
    }
    CHECK(token == HOST_TOKEN || token == OTHER_TOKEN);
    if (is_serving_receipts(seen)) {
        serve_receipts(seen, call, operation, native);
        return;
    }
    if (operation == PROBE_OPEN && native != NULL) {
        open_natively(seen, call, native);
        return;
    }
    if (operation == PROBE_OPEN) {
        open_staged(seen, call, token);
        return;
    }
    if (operation != PROBE_SCALARS) {
        weivel_standard_wire_driver_api()->answer(weivel_standard_wire_driver_engine(seen->driver), NULL, call,
                                                  WEIVEL_STATUS_MALFORMED);
        return;
    }
    flags = served_flags(native, inputs, inputs_length);
    if (flags == GATED_FLAGS) {
        flag_set(&seen->entered);
        while (!flag_read(&seen->gate)) {
            sleep_milliseconds(1);
        }
        set_seen(seen, &seen->late_flags, (uint64_t)served_flags(native, inputs, inputs_length) + 1);
    }
    outcome = answer_scalars(seen, call, capability, native, inputs);
    if (flags == GATED_FLAGS) {
        set_seen(seen, &seen->late_answer, (uint64_t)outcome + 1);
    }
}

/**
 * Records a release, taking `release_milliseconds` first, so a drop or a deactivation that overtakes it shows; a
 * release of the gated token waits for the gate.
 */
static void on_release(void *context, uint64_t token, uint64_t connection, uint32_t capability, uint32_t operation,
                       uint64_t released) {
    host *seen = context;
    unsigned milliseconds;
    uint64_t releasing;
    int gated;
    weivel_standard_lock_acquire(seen->lock);
    milliseconds = seen->release_milliseconds;
    releasing = seen->release_on_release;
    seen->release_on_release = 0;
    gated = token == seen->gated_release_token;
    weivel_standard_lock_release(seen->lock);
    if (gated) {
        flag_set(&seen->release_entered);
        while (!flag_read(&seen->release_gate)) {
            sleep_milliseconds(1);
        }
    }
    if (milliseconds > 0) {
        sleep_milliseconds(milliseconds);
    }
    if (releasing != 0) {
        weivel_standard_wire_driver_api()->release(weivel_standard_wire_driver_engine(seen->driver), releasing, NULL);
    }
    weivel_standard_lock_acquire(seen->lock);
    seen->release_done = 1;
    seen->releases++;
    seen->released_token = token;
    seen->released = released;
    seen->released_connection = connection;
    seen->released_capability = (uint64_t)capability + 1;
    seen->released_operation = (uint64_t)operation + 1;
    seen->gated_release_returned |= gated;
    weivel_standard_lock_release(seen->lock);
}

static void on_let_go(void *context, uint64_t token, uint64_t reference, uint64_t generation) {
    host *seen = context;
    (void)generation;
    weivel_standard_lock_acquire(seen->lock);
    seen->let_go_before_release_done |= !seen->release_done;
    seen->overtook_gated_release |= token == seen->gated_let_go && gated_release_pending(seen);
    remember(seen->let_go_tokens, &seen->let_go_count, token);
    seen->let_go_reference = reference;
    weivel_standard_lock_release(seen->lock);
}

/**
 * Provides `count` capabilities, each described by `description`, as one provider of `token` served `serving` on a
 * fresh export listened for at `endpoint`; answers the provider.
 */
static uint64_t provide_served_as(host *exporter, const char *const *capabilities, size_t count,
                                  const weivel_standard_description *description, uint32_t serving,
                                  const char *endpoint, uint64_t token) {
    const weivel_standard_wire_engine_functions *api = weivel_standard_wire_driver_api();
    weivel_standard_wire_engine *engine = weivel_standard_wire_driver_engine(exporter->driver);
    const void *definitions[2] = {NULL, NULL};
    weivel_standard_host_export planned;
    weivel_standard_wire_engine_provider described;
    uint64_t export_id = 0;
    uint64_t provider_id = 0;
    size_t at;
    for (at = 0; at < count; at++) {
        CHECK(api->contract(engine, capabilities[at], description, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    }
    memset(&planned, 0, sizeof planned);
    planned.capabilities = capabilities;
    planned.capability_count = count;
    CHECK(api->export_capabilities(engine, &planned, &export_id) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    memset(&described, 0, sizeof described);
    described.size = (uint32_t)sizeof described;
    described.import_name = "fixture";
    described.identity = "fixture.identity";
    described.serving = serving;
    described.token = token;
    described.capabilities = capabilities;
    described.definitions = definitions;
    described.capability_count = count;
    CHECK(api->provide(engine, export_id, &described, &provider_id) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(weivel_standard_wire_driver_listen(exporter->driver, export_id, endpoint, TEST_SECRET, 32, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    return provider_id;
}

/** Provides `count` capabilities as one provider of HOST_TOKEN, as `provide_served_as`. */
static void provide_served_list(host *exporter, const char *const *capabilities, size_t count,
                                const weivel_standard_description *description, uint32_t serving,
                                const char *endpoint) {
    exporter->provider =
        provide_served_as(exporter, capabilities, count, description, serving, endpoint, HOST_TOKEN);
}

/** Provides `capability` served `serving` on a fresh export listened for at `endpoint`. */
static void provide_served(host *exporter, const char *capability, const weivel_standard_description *description,
                           uint32_t serving, const char *endpoint) {
    const char *capabilities[1];
    capabilities[0] = capability;
    provide_served_list(exporter, capabilities, 1, description, serving, endpoint);
}

/** An exporter serving the probe `serving` and an importer holding its mirror, over one connection. */
typedef struct served_pair {
    host exporter;
    host importer;
    uint64_t connection;
    const probe *mirror;
    /** The stand-in for whatever capability the pair serves. */
    const void *definition;
    char endpoint[512];
} served_pair;

static int make_served_pair_of(served_pair *made, const char *capability,
                               const weivel_standard_description *description, uint32_t serving,
                               uint32_t thread_ceiling, int serves) {
    memset(made, 0, sizeof *made);
    CHECK(make_host_serving(&made->exporter, thread_ceiling, serves));
    CHECK(make_host(&made->importer));
    made->importer.capability = capability;
    fresh_endpoint(made->endpoint, sizeof made->endpoint);
    provide_served(&made->exporter, capability, description, serving, made->endpoint);
    CHECK(weivel_standard_wire_driver_api()->contract(weivel_standard_wire_driver_engine(made->importer.driver),
                                                      capability, description,
                                                      NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(weivel_standard_wire_driver_connect(made->importer.driver, made->endpoint, TEST_SECRET, 32, &made->connection,
                                              NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_seen(&made->importer, &made->importer.mirror));
    CHECK(weivel_standard_wire_driver_api()->stand_in(weivel_standard_wire_driver_engine(made->importer.driver),
                                                      read_seen(&made->importer, &made->importer.mirror),
                                                      &made->definition) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    made->mirror = made->definition;
    return made->definition != NULL;
}

static int make_served_pair(served_pair *made, uint32_t serving, uint32_t thread_ceiling, int serves) {
    return make_served_pair_of(made, "probe", wire_probe_description(), serving, thread_ceiling, serves);
}

static void free_served_pair(served_pair *made) {
    free_host(&made->importer);
    free_host(&made->exporter);
}

/** One `scalars` call made on a thread of its own, so a call that never answers fails its test, not hangs it. */
typedef struct scalars_call {
    const probe *mirror;
    uint32_t flags;
    weivel_status status;
    uint32_t inverted;
    size_t grown;
    guarded_flag done;
    started_thread thread;
} scalars_call;

static void make_scalars_call(void *argument) {
    scalars_call *call = argument;
    uint64_t doubled = 0;
    int64_t negated = 0;
    double half = 0;
    call->status = call->mirror->scalars(call->mirror->context, call->flags, 4, 7, 9.0, 2, &call->inverted, &doubled,
                                         &negated, &half, &call->grown);
    flag_set(&call->done);
}

static int start_scalars_call(scalars_call *call, const probe *mirror, uint32_t flags) {
    memset(call, 0, sizeof *call);
    call->mirror = mirror;
    call->flags = flags;
    flag_initialise(&call->done);
    return thread_start(&call->thread, make_scalars_call, call);
}

static void join_scalars_call(scalars_call *call) {
    thread_join(&call->thread);
    flag_destroy(&call->done);
}

static int answered_whole(const scalars_call *call) {
    return call->status == WEIVEL_STATUS_OK && call->inverted == ~call->flags && call->grown == 3;
}

/**
 * Spec 10.7 through the driver: the importer's marked thread calls the exporter's HOST_NATIVE `visit`, lending an
 * adopted listener of its own, and the exporter's `serve` calls that listener back synchronously through its stand-in.
 * The driver runs `serve` entered into its SERVE, so the call back carries the cause of the marked thread's call and
 * the importer refuses it at once, rather than handing it to its pool as an unrelated call.
 */
static void check_a_native_serve_calling_back_through_c_is_refused_while_the_loop_waits(void) {
    host exporter;
    host importer;
    const weivel_standard_wire_engine_functions *api = weivel_standard_wire_driver_api();
    const weivel_standard_description *takes_description = wire_takes_definition_description();
    weivel_standard_wire_engine_adoption adoption;
    weivel_standard_wire_engine *engine;
    const takes_definition *mirror = NULL;
    const void *lent = NULL;
    char endpoint[512];
    uint64_t connection = 0;
    uint64_t reference = 0;
    uint64_t generation = 0;
    CHECK(make_host_serving(&exporter, 0, 1));
    CHECK(make_host_serving(&importer, 0, 1));
    exporter.calls_back = 1;
    importer.capability = "takes";
    engine = weivel_standard_wire_driver_engine(importer.driver);
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_served(&exporter, "takes", takes_description, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST_NATIVE, endpoint);
    CHECK(api->contract(engine, "takes", takes_description, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(weivel_standard_wire_driver_connect(importer.driver, endpoint, TEST_SECRET, 32, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_seen(&importer, &importer.mirror));
    CHECK(api->stand_in(engine, read_seen(&importer, &importer.mirror), (const void **)&mirror) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    memset(&adoption, 0, sizeof adoption);
    adoption.size = (uint32_t)sizeof adoption;
    adoption.kind = WEIVEL_STANDARD_WIRE_ENGINE_ADOPT_DEFINITION;
    adoption.token = LISTENER_TOKEN;
    adoption.description = takes_description->definitions[0];
    CHECK(api->adopt(engine, &adoption, &reference, &generation) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(api->stand_in(engine, reference, &lent) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    if (mirror != NULL && lent != NULL) {
        CHECK(api->mark_thread(engine, 1) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        CHECK(mirror->visit(mirror->context, 1, lent) == WEIVEL_STATUS_REFUSED);
        CHECK(api->mark_thread(engine, 0) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        CHECK(read_seen(&importer, &importer.listener_served) == 0);
    }
    CHECK(api->release(engine, reference, NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    free_host(&importer);
    free_host(&exporter);
}

static void check_a_native_provider_is_served_from_serve(void) {
    served_pair made;
    uint32_t inverted = 0;
    uint64_t doubled = 0;
    int64_t negated = 0;
    double half = 0;
    size_t grown = 0;
    if (make_served_pair(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST_NATIVE, 0, 1)) {
        CHECK(made.mirror->scalars(made.mirror->context, 1, 4, 7, 9.0, 2, &inverted, &doubled, &negated, &half,
                                   &grown) == WEIVEL_STATUS_OK);
        CHECK(inverted == ~1u && doubled == 8 && negated == -7 && half == 4.5 && grown == 3);
    }
    free_served_pair(&made);
}

/** Calls `scalars` through the stand-in for `entry`, answering the `grown` it was answered. */
static size_t scalars_grown_through(host *importer, uint64_t entry) {
    const probe *mirror = NULL;
    uint32_t inverted = 0;
    uint64_t doubled = 0;
    int64_t negated = 0;
    double half = 0;
    size_t grown = 0;
    CHECK(weivel_standard_wire_driver_api()->stand_in(weivel_standard_wire_driver_engine(importer->driver), entry,
                                                      (const void **)&mirror) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    if (mirror == NULL) {
        return 0;
    }
    CHECK(mirror->scalars(mirror->context, 1, 4, 7, 9.0, 2, &inverted, &doubled, &negated, &half, &grown) ==
          WEIVEL_STATUS_OK);
    CHECK(inverted == ~1u && doubled == 8 && negated == -7 && half == 4.5);
    return grown;
}

/**
 * A HOST_NATIVE provider of two capabilities in one export, under one token: `serve` is handed the index of the
 * capability each call is for, so each caller is answered as the capability it called.
 */
static void check_a_native_provider_of_two_capabilities_is_served_each(void) {
    static const char *const capabilities[2] = {"probe", "twin"};
    host exporter;
    host importer;
    char endpoint[512];
    uint64_t connection = 0;
    size_t at;
    CHECK(make_host_serving(&exporter, 0, 1));
    CHECK(make_host(&importer));
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_served_list(&exporter, capabilities, 2, wire_probe_description(),
                        WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST_NATIVE, endpoint);
    for (at = 0; at < 2; at++) {
        CHECK(weivel_standard_wire_driver_api()->contract(weivel_standard_wire_driver_engine(importer.driver),
                                                          capabilities[at], wire_probe_description(),
                                                          NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    }
    CHECK(weivel_standard_wire_driver_connect(importer.driver, endpoint, TEST_SECRET, 32, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_seen(&importer, &importer.twin));
    CHECK(scalars_grown_through(&importer, read_seen(&importer, &importer.twin)) == 13);
    CHECK(scalars_grown_through(&importer, read_seen(&importer, &importer.mirror)) == 3);
    free_host(&importer);
    free_host(&exporter);
}

/**
 * A `serve` that blocks holds no call behind it: a second call into the same provider is answered while the first
 * waits, which only a pool thread per call allows. Once let go, the first reads its own inputs still.
 */
static void check_a_blocking_serve_holds_no_call_behind_it(uint32_t serving) {
    served_pair made;
    scalars_call gated;
    scalars_call plain;
    if (!make_served_pair(&made, serving, 0, 1)) {
        free_served_pair(&made);
        return;
    }
    CHECK(start_scalars_call(&gated, made.mirror, GATED_FLAGS));
    CHECK(wait_for(&made.exporter.entered));
    CHECK(start_scalars_call(&plain, made.mirror, PLAIN_FLAGS));
    CHECK(wait_for(&plain.done));
    CHECK(flag_read(&gated.done) == 0);
    flag_set(&made.exporter.gate);
    join_scalars_call(&plain);
    join_scalars_call(&gated);
    CHECK(answered_whole(&plain));
    CHECK(answered_whole(&gated));
    CHECK(read_seen(&made.exporter, &made.exporter.late_flags) == (uint64_t)GATED_FLAGS + 1);
    free_served_pair(&made);
}

static void check_a_release_reaches_release(void) {
    served_pair made;
    probe_cursor *cursor = NULL;
    if (make_served_pair(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST_NATIVE, 0, 1)) {
        CHECK(made.mirror->open(made.mirror->context, "walk", &cursor, NULL) == WEIVEL_STATUS_OK && cursor != NULL);
        if (cursor != NULL) {
            made.mirror->release_cursor(made.mirror->context, cursor);
        }
        CHECK(await_seen(&made.exporter, &made.exporter.released_operation));
        CHECK(read_seen(&made.exporter, &made.exporter.released_operation) == (uint64_t)PROBE_RELEASE_CURSOR + 1);
        CHECK(read_seen(&made.exporter, &made.exporter.released_token) == HOST_TOKEN);
        CHECK(read_seen(&made.exporter, &made.exporter.released) == (uint64_t)(uintptr_t)made.exporter.cursor);
    }
    free_served_pair(&made);
}

/** Opens a walk the exporter refuses, answering whether its refusal's detail holds `named`. */
static int open_is_refused_naming(const probe *mirror, const char *named) {
    weivel_standard_service_refusal refusal;
    probe_cursor *cursor = NULL;
    int refused;
    memset(&refusal, 0, sizeof refusal);
    refusal.size = (uint32_t)sizeof refusal;
    refused = mirror->open(mirror->context, "walk", &cursor, &refusal) == WEIVEL_STATUS_REFUSED && cursor == NULL &&
              refusal.detail != NULL && strstr(refusal.detail, named) != NULL;
    mirror->release_refusal(mirror->context, &refusal);
    return refused;
}

typedef struct refused_open {
    const probe *mirror;
    const char *named;
    int refused;
    guarded_flag done;
} refused_open;

static void make_refused_open(void *argument) {
    refused_open *call = argument;
    call->refused = open_is_refused_naming(call->mirror, call->named);
    flag_set(&call->done);
}

/**
 * Opens a walk on a thread of its own, answering whether it was refused naming `named`; a call never answered ends
 * the connection, so the test fails rather than hangs.
 */
static int open_on_a_thread_is_refused_naming(served_pair *made, const char *named) {
    refused_open call;
    started_thread thread;
    int answered;
    memset(&call, 0, sizeof call);
    call.mirror = made->mirror;
    call.named = named;
    flag_initialise(&call.done);
    CHECK(thread_start(&thread, make_refused_open, &call));
    answered = wait_for(&call.done);
    if (!answered) {
        weivel_standard_wire_driver_end(made->importer.driver, made->connection);
    }
    thread_join(&thread);
    flag_destroy(&call.done);
    return answered && call.refused;
}

/** With no `serve` the driver answers every SERVE REFUSED itself, the refusal naming why, so no caller waits. */
static void check_no_serve_answers_refused(void) {
    served_pair made;
    scalars_call call;
    if (make_served_pair(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST_NATIVE, 0, 0)) {
        CHECK(start_scalars_call(&call, made.mirror, PLAIN_FLAGS));
        CHECK(wait_for(&call.done));
        if (!flag_read(&call.done)) {
            weivel_standard_wire_driver_end(made.importer.driver, made.connection);
        }
        join_scalars_call(&call);
        CHECK(call.status == WEIVEL_STATUS_REFUSED);
        CHECK(open_on_a_thread_is_refused_naming(&made, "no serve"));
    }
    free_served_pair(&made);
}

/** Past the pool's ceiling a SERVE is answered REFUSED, naming the threads, never dropped. */
static void check_a_serve_past_the_ceiling_is_refused(void) {
    served_pair made;
    scalars_call gated;
    if (make_served_pair(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST_NATIVE, 1, 1)) {
        CHECK(start_scalars_call(&gated, made.mirror, GATED_FLAGS));
        CHECK(wait_for(&made.exporter.entered));
        CHECK(open_on_a_thread_is_refused_naming(&made, "threads are all in use"));
        flag_set(&made.exporter.gate);
        join_scalars_call(&gated);
        CHECK(answered_whole(&gated));
    }
    free_served_pair(&made);
}

/**
 * A connection ending while its `serve` runs: the caller is let go at once, the engine holds the call's native
 * arguments and the connection's ENDED until the late `answer`, which it takes as DONE.
 */
static void check_a_connection_ending_under_a_serve(void) {
    served_pair made;
    scalars_call gated;
    if (!make_served_pair(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST_NATIVE, 0, 1)) {
        free_served_pair(&made);
        return;
    }
    CHECK(start_scalars_call(&gated, made.mirror, GATED_FLAGS));
    CHECK(wait_for(&made.exporter.entered));
    weivel_standard_wire_driver_end(made.importer.driver, made.connection);
    CHECK(wait_for(&gated.done));
    CHECK(gated.status != WEIVEL_STATUS_OK);
    sleep_milliseconds(200);
    weivel_standard_lock_acquire(made.exporter.lock);
    CHECK(made.exporter.ended == 0);
    weivel_standard_lock_release(made.exporter.lock);
    flag_set(&made.exporter.gate);
    CHECK(await_seen(&made.exporter, &made.exporter.late_answer));
    CHECK(read_seen(&made.exporter, &made.exporter.late_answer) == (uint64_t)WEIVEL_STANDARD_WIRE_ENGINE_DONE + 1);
    CHECK(read_seen(&made.exporter, &made.exporter.late_flags) == (uint64_t)GATED_FLAGS + 1);
    CHECK(await_ended(&made.exporter, 1));
    join_scalars_call(&gated);
    free_served_pair(&made);
}

/* The release lane, the record area and refused SERVEs' references. */

static int read_int(host *seen, const int *field) {
    int value;
    weivel_standard_lock_acquire(seen->lock);
    value = *field;
    weivel_standard_lock_release(seen->lock);
    return value;
}

static void set_release_milliseconds(host *seen, unsigned milliseconds) {
    weivel_standard_lock_acquire(seen->lock);
    seen->release_milliseconds = milliseconds;
    weivel_standard_lock_release(seen->lock);
}

/**
 * The engine queues a HOST handle's RELEASE and then its LET_GO: the host's drop must wait for the release that still
 * uses the object, however long the release takes.
 */
static void check_let_go_waits_for_its_release(void) {
    served_pair made;
    probe_cursor *cursor = NULL;
    if (make_served_pair(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST, 0, 1)) {
        set_release_milliseconds(&made.exporter, 300);
        CHECK(made.mirror->open(made.mirror->context, "walk", &cursor, NULL) == WEIVEL_STATUS_OK && cursor != NULL);
        if (cursor != NULL) {
            made.mirror->release_cursor(made.mirror->context, cursor);
        }
        CHECK(await_seen(&made.exporter, &made.exporter.let_go_reference));
        CHECK(read_seen(&made.exporter, &made.exporter.released_token) == HOST_TOKEN);
        CHECK(read_seen(&made.exporter, &made.exporter.released) == CURSOR_TOKEN);
        CHECK(read_seen(&made.exporter, &made.exporter.released_operation) == (uint64_t)PROBE_RELEASE_CURSOR + 1);
        CHECK(read_int(&made.exporter, &made.exporter.let_go_before_release_done) == 0);
    }
    free_served_pair(&made);
}

/** A withdrawn provider's PROVIDER_IDLE reaches the host only after the release queued before it has returned. */
static void check_provider_idle_waits_for_its_release(void) {
    served_pair made;
    probe_cursor *cursor = NULL;
    if (make_served_pair(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST_NATIVE, 0, 1)) {
        set_release_milliseconds(&made.exporter, 300);
        CHECK(made.mirror->open(made.mirror->context, "walk", &cursor, NULL) == WEIVEL_STATUS_OK && cursor != NULL);
        CHECK(weivel_standard_wire_driver_api()->withdraw(weivel_standard_wire_driver_engine(made.exporter.driver),
                                                          made.exporter.provider) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        CHECK(await_seen(&made.importer, &made.importer.withdrawn));
        if (cursor != NULL) {
            made.mirror->release_cursor(made.mirror->context, cursor);
        }
        CHECK(await_seen(&made.exporter, &made.exporter.idle));
        CHECK(read_seen(&made.exporter, &made.exporter.released_operation) == (uint64_t)PROBE_RELEASE_CURSOR + 1);
        CHECK(read_int(&made.exporter, &made.exporter.idle_before_release_done) == 0);
    }
    free_served_pair(&made);
}

/**
 * A host's release made while every pool thread is taken by a call blocked until that release ran still runs: the
 * pool's release worker takes it, so a release never waits behind calls.
 */
static void check_a_host_release_runs_while_every_call_thread_blocks(void) {
    served_pair made;
    scalars_call gated;
    probe_cursor *cursor = NULL;
    if (make_served_pair(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST_NATIVE, 1, 1)) {
        CHECK(made.mirror->open(made.mirror->context, "walk", &cursor, NULL) == WEIVEL_STATUS_OK && cursor != NULL);
        CHECK(start_scalars_call(&gated, made.mirror, GATED_FLAGS));
        CHECK(wait_for(&made.exporter.entered));
        if (cursor != NULL) {
            made.mirror->release_cursor(made.mirror->context, cursor);
        }
        CHECK(await_seen(&made.exporter, &made.exporter.released_operation));
        CHECK(flag_read(&gated.done) == 0);
        flag_set(&made.exporter.gate);
        join_scalars_call(&gated);
        CHECK(answered_whole(&gated));
    }
    free_served_pair(&made);
}

static int await_at_least(host *seen, const uint64_t *field, uint64_t least) {
    unsigned long long deadline = milliseconds_now() + 10000u;
    while (read_seen(seen, field) < least) {
        if (milliseconds_now() > deadline) {
            return 0;
        }
        sleep_milliseconds(1);
    }
    return 1;
}

/**
 * Two capabilities of one HOST_NATIVE provider each answer the handle 1, as a provider counting its handles from 1
 * does: each release reaches `release` with the index of the capability whose handle it releases.
 */
static void check_each_capability_releases_its_own_handle(void) {
    static const char *const capabilities[2] = {"probe", "twin"};
    const weivel_standard_wire_engine_functions *api = weivel_standard_wire_driver_api();
    host exporter;
    host importer;
    char endpoint[512];
    uint64_t connection = 0;
    const probe *mirrors[2] = {NULL, NULL};
    probe_cursor *cursors[2] = {NULL, NULL};
    size_t at;
    CHECK(make_host_serving(&exporter, 0, 1));
    exporter.answers_one = 1;
    CHECK(make_host(&importer));
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_served_list(&exporter, capabilities, 2, wire_probe_description(),
                        WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST_NATIVE, endpoint);
    for (at = 0; at < 2; at++) {
        CHECK(api->contract(weivel_standard_wire_driver_engine(importer.driver), capabilities[at],
                            wire_probe_description(), NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    }
    CHECK(weivel_standard_wire_driver_connect(importer.driver, endpoint, TEST_SECRET, 32, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_seen(&importer, &importer.twin));
    CHECK(api->stand_in(weivel_standard_wire_driver_engine(importer.driver), read_seen(&importer, &importer.mirror),
                        (const void **)&mirrors[0]) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(api->stand_in(weivel_standard_wire_driver_engine(importer.driver), read_seen(&importer, &importer.twin),
                        (const void **)&mirrors[1]) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    for (at = 0; at < 2 && mirrors[0] != NULL && mirrors[1] != NULL; at++) {
        CHECK(mirrors[at]->open(mirrors[at]->context, "walk", &cursors[at], NULL) == WEIVEL_STATUS_OK &&
              cursors[at] != NULL);
    }
    for (at = 0; at < 2 && cursors[0] != NULL && cursors[1] != NULL; at++) {
        mirrors[at]->release_cursor(mirrors[at]->context, cursors[at]);
        CHECK(await_at_least(&exporter, &exporter.releases, at + 1));
        CHECK(read_seen(&exporter, &exporter.released_capability) == at + 1);
        CHECK(read_seen(&exporter, &exporter.released) == 1);
        CHECK(read_seen(&exporter, &exporter.released_connection) == read_seen(&exporter, &exporter.accepted));
        CHECK(read_seen(&exporter, &exporter.released_operation) == (uint64_t)PROBE_RELEASE_CURSOR + 1);
    }
    free_host(&importer);
    free_host(&exporter);
}

/** An importer of its own connected to `endpoint` over `*connection`, standing for `capability`; answers its mirror. */
static const probe *import_from(host *importer, const char *capability, const char *endpoint, uint64_t *connection) {
    const weivel_standard_wire_engine_functions *api = weivel_standard_wire_driver_api();
    const void *definition = NULL;
    CHECK(make_host(importer));
    importer->capability = capability;
    CHECK(api->contract(weivel_standard_wire_driver_engine(importer->driver), capability, wire_probe_description(),
                        NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(weivel_standard_wire_driver_connect(importer->driver, endpoint, TEST_SECRET, 32, connection, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_seen(importer, &importer->mirror));
    CHECK(api->stand_in(weivel_standard_wire_driver_engine(importer->driver), read_seen(importer, &importer->mirror),
                        &definition) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    return definition;
}

/** Withdraws `provider` and waits until `importer` heard it, so the provider goes idle once its releases returned. */
static void withdraw_heard(host *exporter, uint64_t provider, host *importer) {
    CHECK(weivel_standard_wire_driver_api()->withdraw(weivel_standard_wire_driver_engine(exporter->driver), provider) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_seen(importer, &importer->withdrawn));
}

static int was_seen(host *seen, const uint64_t *list, const uint64_t *count, uint64_t value) {
    uint64_t at;
    int found = 0;
    weivel_standard_lock_acquire(seen->lock);
    for (at = 0; at < *count && at < 8; at++) {
        found |= list[at] == value;
    }
    weivel_standard_lock_release(seen->lock);
    return found;
}

static int seen_within(host *seen, const uint64_t *list, const uint64_t *count, uint64_t value,
                       unsigned milliseconds) {
    unsigned long long deadline = milliseconds_now() + milliseconds;
    while (!was_seen(seen, list, count, value)) {
        if (milliseconds_now() > deadline) {
            return 0;
        }
        sleep_milliseconds(1);
    }
    return 1;
}

/**
 * Gates the releases of HOST_TOKEN, whose drop of its staged cursor, whose deactivation and the ENDED of whose
 * `connection` must then wait for them.
 */
static void gate_releases(host *exporter, uint64_t provider, uint64_t connection) {
    weivel_standard_lock_acquire(exporter->lock);
    exporter->gated_release_token = HOST_TOKEN;
    exporter->gated_let_go = cursor_token_of(HOST_TOKEN);
    exporter->gated_provider = provider;
    exporter->gated_connection = connection;
    weivel_standard_lock_release(exporter->lock);
}

static int int_within(host *seen, const int *field, int least, unsigned milliseconds) {
    unsigned long long deadline = milliseconds_now() + milliseconds;
    while (read_int(seen, field) < least) {
        if (milliseconds_now() > deadline) {
            return 0;
        }
        sleep_milliseconds(1);
    }
    return 1;
}

/**
 * A provider's `release` that blocks holds back no record of another provider or connection: the other's drop and
 * deactivation, and the ENDED of the other's connection, reach the host while it waits, and its own drop and
 * deactivation only once it returned.
 */
static void check_a_blocking_release_holds_back_only_its_own_provider(void) {
    static const char *const gated_capability[1] = {"probe"};
    static const char *const other_capability[1] = {"twin"};
    host exporter;
    host gated_importer;
    host other_importer;
    char gated_endpoint[512];
    char other_endpoint[512];
    uint64_t gated_provider;
    uint64_t other_provider;
    const probe *gated_mirror;
    const probe *other_mirror;
    probe_cursor *gated_cursor = NULL;
    probe_cursor *other_cursor = NULL;
    uint64_t gated_connection = 0;
    uint64_t other_connection = 0;
    uint64_t gated_accepted;
    CHECK(make_host_serving(&exporter, 0, 1));
    fresh_endpoint(gated_endpoint, sizeof gated_endpoint);
    fresh_endpoint(other_endpoint, sizeof other_endpoint);
    gated_provider = provide_served_as(&exporter, gated_capability, 1, wire_probe_description(),
                                       WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST, gated_endpoint, HOST_TOKEN);
    other_provider = provide_served_as(&exporter, other_capability, 1, wire_probe_description(),
                                       WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST, other_endpoint, OTHER_TOKEN);
    gated_mirror = import_from(&gated_importer, "probe", gated_endpoint, &gated_connection);
    CHECK(await_seen(&exporter, &exporter.accepted));
    gated_accepted = read_seen(&exporter, &exporter.accepted);
    other_mirror = import_from(&other_importer, "twin", other_endpoint, &other_connection);
    if (gated_mirror != NULL && other_mirror != NULL) {
        CHECK(gated_mirror->open(gated_mirror->context, "walk", &gated_cursor, NULL) == WEIVEL_STATUS_OK);
        CHECK(other_mirror->open(other_mirror->context, "walk", &other_cursor, NULL) == WEIVEL_STATUS_OK);
        gate_releases(&exporter, gated_provider, gated_accepted);
        withdraw_heard(&exporter, gated_provider, &gated_importer);
        withdraw_heard(&exporter, other_provider, &other_importer);
    }
    if (gated_cursor != NULL && other_cursor != NULL) {
        gated_mirror->release_cursor(gated_mirror->context, gated_cursor);
        CHECK(wait_for(&exporter.release_entered));
        other_mirror->release_cursor(other_mirror->context, other_cursor);
        CHECK(seen_within(&exporter, exporter.let_go_tokens, &exporter.let_go_count, cursor_token_of(OTHER_TOKEN),
                          2000u));
        CHECK(seen_within(&exporter, exporter.idled, &exporter.idled_count, other_provider, 2000u));
        weivel_standard_wire_driver_end(other_importer.driver, other_connection);
        CHECK(int_within(&exporter, &exporter.ended, 1, 2000u));
        CHECK(!was_seen(&exporter, exporter.let_go_tokens, &exporter.let_go_count, cursor_token_of(HOST_TOKEN)));
        CHECK(!was_seen(&exporter, exporter.idled, &exporter.idled_count, gated_provider));
    }
    flag_set(&exporter.release_gate);
    if (gated_cursor != NULL && other_cursor != NULL) {
        CHECK(seen_within(&exporter, exporter.let_go_tokens, &exporter.let_go_count, cursor_token_of(HOST_TOKEN),
                          10000u));
        CHECK(seen_within(&exporter, exporter.idled, &exporter.idled_count, gated_provider, 10000u));
    }
    CHECK(read_int(&exporter, &exporter.overtook_gated_release) == 0);
    free_host(&gated_importer);
    free_host(&other_importer);
    free_host(&exporter);
}

typedef struct delayed_gate {
    guarded_flag *gate;
    unsigned milliseconds;
} delayed_gate;

static void open_gate_later(void *argument) {
    delayed_gate *delayed = argument;
    sleep_milliseconds(delayed->milliseconds);
    flag_set(delayed->gate);
}

/**
 * Destroy, reached while a provider's `release` blocks, delivers that release, and the drop, the deactivation and the
 * connection's ENDED held back behind it, each after it returned, before it returns itself.
 */
static void check_destroy_delivers_a_blocked_release_and_what_waits_for_it(void) {
    served_pair made;
    probe_cursor *cursor = NULL;
    delayed_gate delayed;
    started_thread opener;
    int opening = 0;
    if (make_served_pair(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST, 0, 1)) {
        CHECK(made.mirror->open(made.mirror->context, "walk", &cursor, NULL) == WEIVEL_STATUS_OK && cursor != NULL);
        CHECK(await_seen(&made.exporter, &made.exporter.accepted));
        gate_releases(&made.exporter, made.exporter.provider, read_seen(&made.exporter, &made.exporter.accepted));
        withdraw_heard(&made.exporter, made.exporter.provider, &made.importer);
        if (cursor != NULL) {
            made.mirror->release_cursor(made.mirror->context, cursor);
            CHECK(wait_for(&made.exporter.release_entered));
        }
    }
    delayed.gate = &made.exporter.release_gate;
    delayed.milliseconds = 300;
    opening = thread_start(&opener, open_gate_later, &delayed);
    CHECK(opening);
    if (!opening) {
        flag_set(&made.exporter.release_gate);
    }
    weivel_standard_wire_driver_destroy(made.exporter.driver);
    made.exporter.driver = NULL;
    if (opening) {
        thread_join(&opener);
    }
    CHECK(made.exporter.gated_release_returned);
    CHECK(was_seen(&made.exporter, made.exporter.let_go_tokens, &made.exporter.let_go_count, CURSOR_TOKEN));
    CHECK(was_seen(&made.exporter, made.exporter.idled, &made.exporter.idled_count, made.exporter.provider));
    CHECK(made.exporter.ended >= 1);
    CHECK(made.exporter.overtook_gated_release == 0);
    free_served_pair(&made);
}

#define HELD_CURSORS 48u

/**
 * Destroying an exporter whose importer still holds its cursors runs every release the ending causes before destroy
 * returns, each one of them, rather than dropping those drained after the pool or the release thread stopped. A second
 * connection's slow `connected` holds the drain thread, so the releases are drained only once destroy has moved on.
 */
static void check_destroy_delivers_the_releases_its_ending_causes(void) {
    served_pair made;
    size_t at;
    size_t opened = 0;
    uint64_t second = 0;
    if (make_served_pair(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST_NATIVE, 0, 1)) {
        for (at = 0; at < HELD_CURSORS; at++) {
            probe_cursor *cursor = NULL;
            opened += made.mirror->open(made.mirror->context, "walk", &cursor, NULL) == WEIVEL_STATUS_OK &&
                      cursor != NULL;
        }
    }
    CHECK(opened == HELD_CURSORS);
    weivel_standard_lock_acquire(made.exporter.lock);
    made.exporter.connected_milliseconds = 500;
    weivel_standard_lock_release(made.exporter.lock);
    CHECK(weivel_standard_wire_driver_connect(made.importer.driver, made.endpoint, TEST_SECRET, 32, &second, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_seen(&made.exporter, &made.exporter.connecting));
    weivel_standard_wire_driver_destroy(made.exporter.driver);
    made.exporter.driver = NULL;
    CHECK(made.exporter.releases == HELD_CURSORS);
    free_served_pair(&made);
}

typedef struct big_open {
    const probe *mirror;
    const char *label;
    weivel_status status;
    probe_cursor *cursor;
    guarded_flag done;
} big_open;

static void make_big_open(void *argument) {
    big_open *call = argument;
    call->status = call->mirror->open(call->mirror->context, call->label, &call->cursor, NULL);
    flag_set(&call->done);
}

/**
 * A SERVE whose staged inputs pass the drain's 64 KiB record area reaches `serve`, and so does what is queued after
 * it, rather than waiting behind it for ever.
 */
static void check_a_serve_past_the_record_area_is_served(void) {
    served_pair made;
    big_open call;
    started_thread thread;
    size_t length = 100u * 1024u;
    char *label = malloc(length + 1);
    int answered;
    CHECK(label != NULL);
    if (label != NULL && make_served_pair(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST, 0, 1)) {
        memset(label, 'x', length);
        label[length] = 0;
        memset(&call, 0, sizeof call);
        call.mirror = made.mirror;
        call.label = label;
        flag_initialise(&call.done);
        CHECK(thread_start(&thread, make_big_open, &call));
        answered = wait_for(&call.done);
        CHECK(answered);
        if (!answered) {
            weivel_standard_wire_driver_end(made.importer.driver, made.connection);
        }
        thread_join(&thread);
        CHECK(call.status == WEIVEL_STATUS_OK && call.cursor != NULL);
        if (call.cursor != NULL) {
            made.mirror->release_cursor(made.mirror->context, call.cursor);
            CHECK(await_seen(&made.exporter, &made.exporter.let_go_reference));
        }
        flag_destroy(&call.done);
    }
    free_served_pair(&made);
    free(label);
}

static weivel_status hear_nothing(void *context, uint64_t value) {
    (void)context;
    (void)value;
    return WEIVEL_STATUS_OK;
}

/**
 * A SERVE the driver refuses hands its staged inputs to nobody, so the references they carry (here the description of
 * a described definition lent with the call) are undone, not left counting against the engine's bounds for its life.
 */
static void check_a_refused_serve_releases_its_references(void) {
    served_pair made;
    listener heard;
    offered offer;
    size_t before;
    int round;
    memset(&heard, 0, sizeof heard);
    heard.size = (uint32_t)sizeof heard;
    heard.hear = hear_nothing;
    memset(&offer, 0, sizeof offer);
    offer.size = (uint32_t)sizeof offer;
    offer.served = &heard;
    offer.served_description = wire_takes_definition_description();
    if (make_served_pair_of(&made, "takes_offer", wire_takes_offer_description(),
                            WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST, 0, 0)) {
        const takes_offer *takes = made.definition;
        before = engine_reference_count(ENGINE_OF(weivel_standard_wire_driver_engine(made.exporter.driver)));
        for (round = 0; round < 3; round++) {
            CHECK(takes->accept(takes->context, &offer) == WEIVEL_STATUS_REFUSED);
        }
        CHECK(engine_reference_count(ENGINE_OF(weivel_standard_wire_driver_engine(made.exporter.driver))) == before);
    }
    free_served_pair(&made);
}

/* Releases of a C provider the engine serves, and the release thread's waits. */

/** A C provider's state its calls reach through their context: a gate on `scalars`, and the releases it ran. */
typedef struct counted_provider {
    probe definition;
    weivel_standard_lock *lock;
    guarded_flag entered;
    guarded_flag gate;
    int releases;
    int cursor;
} counted_provider;

static weivel_status gated_scalars(void *context, uint32_t flags, uint64_t big, int64_t delta, double ratio,
                                   size_t amount, uint32_t *inverted, uint64_t *doubled, int64_t *negated,
                                   double *half, size_t *grown) {
    counted_provider *provider = context;
    if (flags == GATED_FLAGS) {
        flag_set(&provider->entered);
        while (!flag_read(&provider->gate)) {
            sleep_milliseconds(1);
        }
    }
    return scalars(context, flags, big, delta, ratio, amount, inverted, doubled, negated, half, grown);
}

static weivel_status open_counted_cursor(void *context, const char *label, probe_cursor **cursor,
                                         weivel_standard_service_refusal *refusal) {
    counted_provider *provider = context;
    (void)label;
    (void)refusal;
    *cursor = (probe_cursor *)(void *)&provider->cursor;
    return WEIVEL_STATUS_OK;
}

static void count_cursor_release(void *context, probe_cursor *cursor) {
    counted_provider *provider = context;
    (void)cursor;
    weivel_standard_lock_acquire(provider->lock);
    provider->releases++;
    weivel_standard_lock_release(provider->lock);
}

static int counted_releases(counted_provider *provider) {
    int releases;
    weivel_standard_lock_acquire(provider->lock);
    releases = provider->releases;
    weivel_standard_lock_release(provider->lock);
    return releases;
}

/**
 * An exporter serving `provider` through the engine, at a pool ceiling of 1 unless made otherwise, and an importer
 * holding its mirror.
 */
typedef struct counted_pair {
    host exporter;
    host importer;
    const probe *mirror;
} counted_pair;

/** As make_counted_pair, the exporter's pool held to `thread_ceiling` threads, 0 for the default. */
static int make_counted_pair_at(counted_pair *made, counted_provider *provider, uint32_t thread_ceiling) {
    char endpoint[512];
    uint64_t connection = 0;
    memset(made, 0, sizeof *made);
    memset(provider, 0, sizeof *provider);
    provider->definition = a_provider();
    provider->definition.context = provider;
    provider->definition.scalars = gated_scalars;
    provider->definition.open = open_counted_cursor;
    provider->definition.release_cursor = count_cursor_release;
    provider->lock = weivel_standard_lock_create();
    flag_initialise(&provider->entered);
    flag_initialise(&provider->gate);
    CHECK(make_host_serving(&made->exporter, thread_ceiling, 0));
    CHECK(make_host(&made->importer));
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_probe(&made->exporter, &provider->definition, endpoint);
    CHECK(weivel_standard_wire_driver_api()->contract(weivel_standard_wire_driver_engine(made->importer.driver),
                                                      "probe", wire_probe_description(),
                                                      NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(weivel_standard_wire_driver_connect(made->importer.driver, endpoint, TEST_SECRET, 32, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_seen(&made->importer, &made->importer.mirror));
    CHECK(weivel_standard_wire_driver_api()->stand_in(weivel_standard_wire_driver_engine(made->importer.driver),
                                                      read_seen(&made->importer, &made->importer.mirror),
                                                      (const void **)&made->mirror) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    return made->mirror != NULL;
}

static int make_counted_pair(counted_pair *made, counted_provider *provider) {
    return make_counted_pair_at(made, provider, 1);
}

static void free_counted_pair(counted_pair *made, counted_provider *provider) {
    free_host(&made->importer);
    free_host(&made->exporter);
    flag_destroy(&provider->entered);
    flag_destroy(&provider->gate);
    weivel_standard_lock_destroy(provider->lock);
}

static int await_releases(counted_provider *provider, int releases) {
    time_t deadline = time(NULL) + 10;
    while (counted_releases(provider) < releases) {
        if (time(NULL) > deadline) {
            return 0;
        }
        sleep_milliseconds(1);
    }
    return 1;
}

/**
 * At a pool ceiling of 1, a C provider's release made while its only thread runs a call still runs once that thread
 * is free, with nothing else arriving to wake it: the pool owns that a release is never refused.
 */
static void check_a_release_past_the_ceiling_runs_once_a_thread_is_free(void) {
    counted_pair made;
    counted_provider provider;
    probe_cursor *cursor = NULL;
    scalars_call gated;
    if (make_counted_pair(&made, &provider)) {
        CHECK(made.mirror->open(made.mirror->context, "walk", &cursor, NULL) == WEIVEL_STATUS_OK && cursor != NULL);
        CHECK(start_scalars_call(&gated, made.mirror, GATED_FLAGS));
        CHECK(wait_for(&provider.entered));
        if (cursor != NULL) {
            made.mirror->release_cursor(made.mirror->context, cursor);
        }
        sleep_milliseconds(200);
        flag_set(&provider.gate);
        join_scalars_call(&gated);
        CHECK(answered_whole(&gated));
        CHECK(await_releases(&provider, 1));
    }
    free_counted_pair(&made, &provider);
}

/** At a pool ceiling of 1, destroying the exporter runs the C provider's release of every cursor still held. */
static void check_destroy_runs_every_engine_release_at_a_ceiling_of_one(void) {
    counted_pair made;
    counted_provider provider;
    size_t at;
    size_t opened = 0;
    if (make_counted_pair(&made, &provider)) {
        for (at = 0; at < 8; at++) {
            probe_cursor *cursor = NULL;
            opened += made.mirror->open(made.mirror->context, "walk", &cursor, NULL) == WEIVEL_STATUS_OK &&
                      cursor != NULL;
        }
    }
    CHECK(opened == 8);
    weivel_standard_wire_driver_destroy(made.exporter.driver);
    made.exporter.driver = NULL;
    CHECK(counted_releases(&provider) == 8);
    free_counted_pair(&made, &provider);
}

/** A `subscriptions` provider whose release of a subscription waits for a gate. */
typedef struct gated_subscriptions {
    subscriptions definition;
    guarded_flag gate;
    char subscription;
} gated_subscriptions;

static weivel_status subscribe_listener(void *context, const listener *heard, subscription **answered) {
    gated_subscriptions *provider = context;
    (void)heard;
    *answered = (subscription *)(void *)&provider->subscription;
    return WEIVEL_STATUS_OK;
}

static void release_when_let(void *context, subscription *answered) {
    gated_subscriptions *provider = context;
    (void)answered;
    while (!flag_read(&provider->gate)) {
        sleep_milliseconds(1);
    }
}

static int flag_within(guarded_flag *flag, unsigned milliseconds) {
    unsigned waited;
    for (waited = 0; waited < milliseconds; waited++) {
        if (flag_read(flag)) {
            return 1;
        }
        sleep_milliseconds(1);
    }
    return flag_read(flag);
}

static void reset_listed(host *seen) {
    weivel_standard_lock_acquire(seen->lock);
    seen->listed = 0;
    weivel_standard_lock_release(seen->lock);
}

/**
 * A release-thread callback dropping a received handle whose call lent a definition returns at once, rather than
 * waiting for the peer to release what it was lent: the peer's release is held here by a gate, and `ended` drops the
 * subscription answered on another connection of the same export.
 */
static void check_the_release_thread_never_waits_on_a_dropped_handle(void) {
    host exporter;
    host importer;
    gated_subscriptions provider;
    listener heard;
    char endpoint[512];
    uint64_t first = 0;
    uint64_t second = 0;
    const subscriptions *mirror = NULL;
    subscription *answered = NULL;
    memset(&provider, 0, sizeof provider);
    provider.definition.size = (uint32_t)sizeof provider.definition;
    provider.definition.context = &provider;
    provider.definition.subscribe = subscribe_listener;
    provider.definition.release_subscription = release_when_let;
    flag_initialise(&provider.gate);
    memset(&heard, 0, sizeof heard);
    heard.size = (uint32_t)sizeof heard;
    heard.hear = hear_nothing;
    CHECK(make_host(&exporter));
    CHECK(make_host(&importer));
    importer.capability = "subscriptions";
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_described(&exporter, &provider.definition, wire_subscriptions_description(), endpoint, "subscriptions",
                      "fixture", "fixture.identity");
    CHECK(weivel_standard_wire_driver_api()->contract(weivel_standard_wire_driver_engine(importer.driver),
                                                      "subscriptions", wire_subscriptions_description(),
                                                      NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(weivel_standard_wire_driver_connect(importer.driver, endpoint, TEST_SECRET, 32, &first, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_seen(&importer, &importer.mirror));
    CHECK(weivel_standard_wire_driver_api()->stand_in(weivel_standard_wire_driver_engine(importer.driver),
                                                      read_seen(&importer, &importer.mirror),
                                                      (const void **)&mirror) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    if (mirror != NULL &&
        mirror->subscribe(mirror->context, &heard, &answered) == WEIVEL_STATUS_OK && answered != NULL) {
        reset_listed(&importer);
        CHECK(weivel_standard_wire_driver_connect(importer.driver, endpoint, TEST_SECRET, 32, &second, NULL) ==
              WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        CHECK(await_seen(&importer, &importer.listed));
        weivel_standard_lock_acquire(importer.lock);
        importer.subscriptions_mirror = mirror;
        importer.held_subscription = answered;
        importer.drop_on_end = second;
        weivel_standard_lock_release(importer.lock);
        weivel_standard_wire_driver_end(importer.driver, second);
        CHECK(flag_within(&importer.dropped, 3000));
    } else {
        CHECK(0);
    }
    flag_set(&provider.gate);
    wait_for(&importer.dropped);
    free_host(&importer);
    free_host(&exporter);
    flag_destroy(&provider.gate);
}

/**
 * A slow release callback that then releases an adopted handle while destroy runs queues that handle's LET_GO from
 * the release thread, after the drain had drained everything; destroy still hands it to the host before it returns.
 */
static void check_destroy_delivers_what_a_release_callback_queues(void) {
    served_pair made;
    weivel_standard_wire_engine_adoption adoption;
    probe_cursor *cursor = NULL;
    uint64_t adopted = 0;
    uint64_t generation = 0;
    if (make_served_pair(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST_NATIVE, 0, 1)) {
        CHECK(made.mirror->open(made.mirror->context, "walk", &cursor, NULL) == WEIVEL_STATUS_OK && cursor != NULL);
        memset(&adoption, 0, sizeof adoption);
        adoption.size = (uint32_t)sizeof adoption;
        adoption.kind = WEIVEL_STANDARD_WIRE_ENGINE_ADOPT_HANDLE;
        adoption.token = CURSOR_TOKEN;
        adoption.handle_type = "probe_cursor";
        CHECK(weivel_standard_wire_driver_api()->adopt(weivel_standard_wire_driver_engine(made.exporter.driver),
                                                       &adoption, &adopted, &generation) ==
              WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        weivel_standard_lock_acquire(made.exporter.lock);
        made.exporter.release_on_release = adopted;
        made.exporter.release_milliseconds = 300;
        weivel_standard_lock_release(made.exporter.lock);
    }
    weivel_standard_wire_driver_destroy(made.exporter.driver);
    made.exporter.driver = NULL;
    CHECK(adopted != 0 && made.exporter.let_go_reference == adopted);
    free_served_pair(&made);
}

/**
 * An export ending a connection under a served call it still waits out fails the importer's waiting call at once, on
 * every platform, and still reports ENDED only once the call returned.
 */
static void check_an_ending_export_fails_the_importers_call_at_once(void) {
    counted_pair made;
    counted_provider provider;
    scalars_call gated;
    unsigned long long began;
    if (make_counted_pair(&made, &provider)) {
        CHECK(await_seen(&made.exporter, &made.exporter.accepted));
        CHECK(start_scalars_call(&gated, made.mirror, GATED_FLAGS));
        CHECK(wait_for(&provider.entered));
        began = milliseconds_now();
        weivel_standard_wire_driver_end(made.exporter.driver, read_seen(&made.exporter, &made.exporter.accepted));
        CHECK(wait_for(&gated.done));
        CHECK(milliseconds_now() - began < PROMPTLY_MILLISECONDS);
        CHECK(gated.status != WEIVEL_STATUS_OK);
        CHECK(await_seen(&made.importer, &made.importer.withdrawn));
        CHECK(read_int(&made.exporter, &made.exporter.ended) == 0);
        flag_set(&provider.gate);
        CHECK(await_ended(&made.exporter, 1));
        join_scalars_call(&gated);
    } else {
        flag_set(&provider.gate);
    }
    free_counted_pair(&made, &provider);
}

/** As above, for a call served HOST_NATIVE through the driver's `serve`. */
static void check_an_ending_export_fails_the_importers_served_call_at_once(void) {
    served_pair made;
    scalars_call gated;
    unsigned long long began;
    if (!make_served_pair(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST_NATIVE, 0, 1)) {
        flag_set(&made.exporter.gate);
        free_served_pair(&made);
        return;
    }
    CHECK(await_seen(&made.exporter, &made.exporter.accepted));
    CHECK(start_scalars_call(&gated, made.mirror, GATED_FLAGS));
    CHECK(wait_for(&made.exporter.entered));
    began = milliseconds_now();
    weivel_standard_wire_driver_end(made.exporter.driver, read_seen(&made.exporter, &made.exporter.accepted));
    CHECK(wait_for(&gated.done));
    CHECK(milliseconds_now() - began < PROMPTLY_MILLISECONDS);
    CHECK(gated.status != WEIVEL_STATUS_OK);
    CHECK(read_int(&made.exporter, &made.exporter.ended) == 0);
    flag_set(&made.exporter.gate);
    CHECK(await_ended(&made.exporter, 1));
    join_scalars_call(&gated);
    free_served_pair(&made);
}

/** A `subscriptions` provider keeping the listener it was handed, so a test calls into the importer through it. */
typedef struct keeping_subscriptions {
    subscriptions definition;
    weivel_standard_lock *lock;
    const listener *kept;
    char subscription;
} keeping_subscriptions;

static weivel_status keep_listener(void *context, const listener *heard, subscription **answered) {
    keeping_subscriptions *provider = context;
    weivel_standard_lock_acquire(provider->lock);
    provider->kept = heard;
    weivel_standard_lock_release(provider->lock);
    *answered = (subscription *)(void *)&provider->subscription;
    return WEIVEL_STATUS_OK;
}

static void release_kept(void *context, subscription *answered) {
    (void)context;
    (void)answered;
}

/** An importer's listener whose `hear` waits for a gate, so a call into it stays in flight on the importer. */
typedef struct gated_listener {
    listener definition;
    guarded_flag entered;
    guarded_flag gate;
} gated_listener;

static weivel_status hear_when_let(void *context, uint64_t value) {
    gated_listener *heard = context;
    (void)value;
    flag_set(&heard->entered);
    while (!flag_read(&heard->gate)) {
        sleep_milliseconds(1);
    }
    return WEIVEL_STATUS_OK;
}

/** The exporter's call into the importer's listener, made on a thread of its own. */
typedef struct hearing_call {
    const listener *kept;
    weivel_status status;
    guarded_flag done;
    started_thread thread;
} hearing_call;

static void make_hearing_call(void *argument) {
    hearing_call *call = argument;
    call->status = call->kept->hear(call->kept->context, 7);
    flag_set(&call->done);
}

/**
 * An import ending a connection under a call the exporter made into a listener the import lent, which the import
 * still waits out before its ENDED, is heard by the exporter at once on every platform: the exporter's waiting call
 * fails within the bound.
 */
static void check_an_ending_import_is_heard_by_the_exporter_at_once(void) {
    host exporter;
    host importer;
    keeping_subscriptions provider;
    gated_listener heard;
    hearing_call hearing;
    char endpoint[512];
    uint64_t connection = 0;
    const subscriptions *mirror = NULL;
    subscription *answered = NULL;
    const listener *kept = NULL;
    unsigned long long began;
    memset(&provider, 0, sizeof provider);
    provider.definition.size = (uint32_t)sizeof provider.definition;
    provider.definition.context = &provider;
    provider.definition.subscribe = keep_listener;
    provider.definition.release_subscription = release_kept;
    provider.lock = weivel_standard_lock_create();
    memset(&heard, 0, sizeof heard);
    heard.definition.size = (uint32_t)sizeof heard.definition;
    heard.definition.context = &heard;
    heard.definition.hear = hear_when_let;
    flag_initialise(&heard.entered);
    flag_initialise(&heard.gate);
    memset(&hearing, 0, sizeof hearing);
    flag_initialise(&hearing.done);
    CHECK(make_host(&exporter));
    CHECK(make_host(&importer));
    importer.capability = "subscriptions";
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_described(&exporter, &provider.definition, wire_subscriptions_description(), endpoint, "subscriptions",
                      "fixture", "fixture.identity");
    CHECK(weivel_standard_wire_driver_api()->contract(weivel_standard_wire_driver_engine(importer.driver),
                                                      "subscriptions", wire_subscriptions_description(),
                                                      NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(weivel_standard_wire_driver_connect(importer.driver, endpoint, TEST_SECRET, 32, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_seen(&importer, &importer.mirror));
    CHECK(weivel_standard_wire_driver_api()->stand_in(weivel_standard_wire_driver_engine(importer.driver),
                                                      read_seen(&importer, &importer.mirror),
                                                      (const void **)&mirror) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    if (mirror != NULL &&
        mirror->subscribe(mirror->context, &heard.definition, &answered) == WEIVEL_STATUS_OK && answered != NULL) {
        weivel_standard_lock_acquire(provider.lock);
        kept = provider.kept;
        weivel_standard_lock_release(provider.lock);
        hearing.kept = kept;
        CHECK(kept != NULL && thread_start(&hearing.thread, make_hearing_call, &hearing));
        CHECK(wait_for(&heard.entered));
        began = milliseconds_now();
        weivel_standard_wire_driver_end(importer.driver, connection);
        CHECK(wait_for(&hearing.done));
        CHECK(milliseconds_now() - began < PROMPTLY_MILLISECONDS);
        CHECK(hearing.status != WEIVEL_STATUS_OK);
        CHECK(read_int(&importer, &importer.ended) == 0);
        flag_set(&heard.gate);
        CHECK(await_ended(&importer, 1));
        if (kept != NULL) {
            thread_join(&hearing.thread);
        }
    } else {
        CHECK(0);
    }
    flag_set(&heard.gate);
    free_host(&importer);
    free_host(&exporter);
    flag_destroy(&heard.entered);
    flag_destroy(&heard.gate);
    flag_destroy(&hearing.done);
    weivel_standard_lock_destroy(provider.lock);
}

/**
 * An end the engine starts on its own, here the host calling the engine's `end` directly rather than the driver's,
 * under a call the exporter still serves fails the importer's waiting call at once: the driver hears it through the
 * OUTGOING record the end queues and ends the transport.
 */
static void check_an_end_the_engine_starts_fails_the_importers_call_at_once(void) {
    counted_pair made;
    counted_provider provider;
    scalars_call gated;
    unsigned long long began;
    if (make_counted_pair(&made, &provider)) {
        CHECK(await_seen(&made.exporter, &made.exporter.accepted));
        CHECK(start_scalars_call(&gated, made.mirror, GATED_FLAGS));
        CHECK(wait_for(&provider.entered));
        began = milliseconds_now();
        weivel_standard_wire_driver_api()->end(weivel_standard_wire_driver_engine(made.exporter.driver),
                                               read_seen(&made.exporter, &made.exporter.accepted),
                                               WEIVEL_STANDARD_WIRE_ENGINE_WHY_HOST, NULL);
        CHECK(wait_for(&gated.done));
        CHECK(milliseconds_now() - began < PROMPTLY_MILLISECONDS);
        CHECK(gated.status != WEIVEL_STATUS_OK);
        CHECK(read_int(&made.exporter, &made.exporter.ended) == 0);
        flag_set(&provider.gate);
        CHECK(await_ended(&made.exporter, 1));
        join_scalars_call(&gated);
    } else {
        flag_set(&provider.gate);
    }
    free_counted_pair(&made, &provider);
}

/* Cancelling what a dropped connection was serving (spec 9.12). */

/**
 * A C `cancellable` provider: `wait` and `handle` hold their thread until a cancel naming their ticket or token lets
 * them go, or ten seconds pass; `finds_nothing` makes every cancel find nothing to end.
 */
typedef struct cancellable_provider {
    cancellable definition;
    weivel_standard_lock *lock;
    guarded_flag entered;
    guarded_flag let_go;
    uint64_t running;
    int cancels;
    uint64_t cancelled;
    uint32_t cancelled_size;
    int finds_nothing;
} cancellable_provider;

static weivel_status run_until_cancelled(cancellable_provider *provider, uint64_t ticket) {
    weivel_standard_lock_acquire(provider->lock);
    provider->running = ticket;
    weivel_standard_lock_release(provider->lock);
    flag_set(&provider->entered);
    wait_for(&provider->let_go);
    return WEIVEL_STATUS_OK;
}

static weivel_status cancel_running(cancellable_provider *provider, uint64_t ticket, uint32_t size) {
    int ends;
    weivel_standard_lock_acquire(provider->lock);
    provider->cancels++;
    provider->cancelled = ticket;
    provider->cancelled_size = size;
    ends = !provider->finds_nothing && provider->running == ticket;
    weivel_standard_lock_release(provider->lock);
    if (ends) {
        flag_set(&provider->let_go);
    }
    return WEIVEL_STATUS_OK;
}

static weivel_status wait_for_ticket(void *context, uint64_t ticket) {
    return run_until_cancelled(context, ticket);
}

static weivel_status cancel_ticket(void *context, uint64_t ticket) {
    return cancel_running(context, ticket, 0);
}

/** The `size` a cancel reports for a request that reached it NULL. */
#define REQUEST_WAS_NULL UINT32_MAX

static weivel_status handle_request(void *context, const handling_request *argument) {
    return run_until_cancelled(context, argument == NULL ? 0 : argument->token);
}

static weivel_status cancel_request(void *context, const handling_request *argument) {
    return argument == NULL ? cancel_running(context, 0, REQUEST_WAS_NULL)
                            : cancel_running(context, argument->token, argument->size);
}

static int cancels_seen(cancellable_provider *provider, uint64_t *cancelled, uint32_t *size) {
    int cancels;
    weivel_standard_lock_acquire(provider->lock);
    cancels = provider->cancels;
    *cancelled = provider->cancelled;
    *size = provider->cancelled_size;
    weivel_standard_lock_release(provider->lock);
    return cancels;
}

/** An exporter serving `provider` through the engine, and an importer holding its mirror. */
typedef struct cancellable_pair {
    host exporter;
    host importer;
    const cancellable *mirror;
} cancellable_pair;

/** As make_cancellable_pair, the exporter's pool held to `thread_ceiling` threads, 0 for the default. */
static int make_cancellable_pair_at(cancellable_pair *made, cancellable_provider *provider, int finds_nothing,
                                    uint32_t thread_ceiling) {
    const weivel_standard_wire_engine_functions *api = weivel_standard_wire_driver_api();
    char endpoint[512];
    uint64_t connection = 0;
    memset(made, 0, sizeof *made);
    memset(provider, 0, sizeof *provider);
    provider->definition.size = (uint32_t)sizeof provider->definition;
    provider->definition.context = provider;
    provider->definition.wait = wait_for_ticket;
    provider->definition.cancel = cancel_ticket;
    provider->definition.handle = handle_request;
    provider->definition.cancel_handling = cancel_request;
    provider->finds_nothing = finds_nothing;
    provider->lock = weivel_standard_lock_create();
    flag_initialise(&provider->entered);
    flag_initialise(&provider->let_go);
    CHECK(make_host_serving(&made->exporter, thread_ceiling, 0));
    CHECK(make_host(&made->importer));
    made->importer.capability = "cancellable";
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_described(&made->exporter, &provider->definition, wire_cancellable_description(), endpoint, "cancellable",
                      "fixture", "fixture.identity");
    CHECK(api->contract(weivel_standard_wire_driver_engine(made->importer.driver), "cancellable",
                        wire_cancellable_description(), NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(weivel_standard_wire_driver_connect(made->importer.driver, endpoint, TEST_SECRET, 32, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_seen(&made->importer, &made->importer.mirror));
    CHECK(api->stand_in(weivel_standard_wire_driver_engine(made->importer.driver),
                        read_seen(&made->importer, &made->importer.mirror),
                        (const void **)&made->mirror) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    return made->mirror != NULL;
}

static int make_cancellable_pair(cancellable_pair *made, cancellable_provider *provider, int finds_nothing) {
    return make_cancellable_pair_at(made, provider, finds_nothing, 0);
}

static void free_cancellable_pair(cancellable_pair *made, cancellable_provider *provider) {
    flag_set(&provider->let_go);
    free_host(&made->importer);
    free_host(&made->exporter);
    flag_destroy(&provider->entered);
    flag_destroy(&provider->let_go);
    weivel_standard_lock_destroy(provider->lock);
}

enum { CALLS_WAIT, CALLS_HANDLE, CALLS_HANDLE_WITH_NULL };

/** One `wait` or `handle` call through the mirror, made on a thread of its own. */
typedef struct cancellable_call {
    const cancellable *mirror;
    int handles;
    uint64_t ticket;
    weivel_status status;
    guarded_flag done;
    started_thread thread;
} cancellable_call;

static void make_cancellable_call(void *argument) {
    cancellable_call *call = argument;
    handling_request request;
    request.size = (uint32_t)sizeof request;
    request.token = call->ticket;
    if (call->handles == CALLS_WAIT) {
        call->status = call->mirror->wait(call->mirror->context, call->ticket);
    } else {
        call->status =
            call->mirror->handle(call->mirror->context, call->handles == CALLS_HANDLE_WITH_NULL ? NULL : &request);
    }
    flag_set(&call->done);
}

static int start_cancellable_call(cancellable_call *call, const cancellable *mirror, int handles, uint64_t ticket) {
    memset(call, 0, sizeof *call);
    call->mirror = mirror;
    call->handles = handles;
    call->ticket = ticket;
    flag_initialise(&call->done);
    return thread_start(&call->thread, make_cancellable_call, call);
}

static void join_cancellable_call(cancellable_call *call) {
    thread_join(&call->thread);
    flag_destroy(&call->done);
}

/** A NULL pointer in the running call reaches the cancel as NULL, never as a struct the engine made up. */
static void check_a_null_in_the_running_call_reaches_the_cancel_as_null(void) {
    cancellable_pair made;
    cancellable_provider provider;
    cancellable_call call;
    uint64_t cancelled = 1;
    uint32_t size = 0;
    if (make_cancellable_pair(&made, &provider, 0)) {
        CHECK(await_seen(&made.exporter, &made.exporter.accepted));
        CHECK(start_cancellable_call(&call, made.mirror, CALLS_HANDLE_WITH_NULL, 0));
        CHECK(wait_for(&provider.entered));
        weivel_standard_wire_driver_end(made.exporter.driver, read_seen(&made.exporter, &made.exporter.accepted));
        CHECK(await_ended(&made.exporter, 1));
        CHECK(cancels_seen(&provider, &cancelled, &size) == 1);
        CHECK(size == REQUEST_WAS_NULL);
        CHECK(cancelled == 0);
        CHECK(wait_for(&call.done));
        join_cancellable_call(&call);
    }
    free_cancellable_pair(&made, &provider);
}

/**
 * The exporter drops the connection while it serves a blocking `wait` (or `handle`): the cancel runs once on the same
 * provider with the ticket (or the token, in a struct whose `size` is its own) copied, so the wait returns and the
 * drop finishes at once, never waiting for the call's own end.
 */
static void check_a_drop_cancels_the_call_it_was_serving(int handles) {
    cancellable_pair made;
    cancellable_provider provider;
    cancellable_call call;
    unsigned long long began;
    uint64_t cancelled = 0;
    uint32_t size = 0;
    if (make_cancellable_pair(&made, &provider, 0)) {
        CHECK(await_seen(&made.exporter, &made.exporter.accepted));
        CHECK(start_cancellable_call(&call, made.mirror, handles, 42));
        CHECK(wait_for(&provider.entered));
        began = milliseconds_now();
        weivel_standard_wire_driver_end(made.exporter.driver, read_seen(&made.exporter, &made.exporter.accepted));
        CHECK(await_ended(&made.exporter, 1));
        CHECK(milliseconds_now() - began < PROMPTLY_MILLISECONDS);
        CHECK(flag_read(&provider.let_go));
        CHECK(cancels_seen(&provider, &cancelled, &size) == 1);
        CHECK(cancelled == 42);
        CHECK(size == (handles ? (uint32_t)sizeof(handling_request) : 0u));
        CHECK(wait_for(&call.done));
        CHECK(call.status != WEIVEL_STATUS_OK);
        weivel_standard_wire_driver_end(made.exporter.driver, read_seen(&made.exporter, &made.exporter.accepted));
        CHECK(await_ended(&made.importer, 1));
        sleep_milliseconds(50);
        CHECK(cancels_seen(&provider, &cancelled, &size) == 1);
        join_cancellable_call(&call);
    }
    free_cancellable_pair(&made, &provider);
}

/** A cancel that finds nothing to end leaves the drop waiting for the call in flight, as a drop always did. */
static void check_a_cancel_finding_nothing_leaves_the_drop_waiting(void) {
    cancellable_pair made;
    cancellable_provider provider;
    cancellable_call call;
    uint64_t cancelled = 0;
    uint32_t size = 0;
    if (make_cancellable_pair(&made, &provider, 1)) {
        CHECK(await_seen(&made.exporter, &made.exporter.accepted));
        CHECK(start_cancellable_call(&call, made.mirror, 0, 7));
        CHECK(wait_for(&provider.entered));
        weivel_standard_wire_driver_end(made.exporter.driver, read_seen(&made.exporter, &made.exporter.accepted));
        CHECK(wait_for(&call.done));
        sleep_milliseconds(200);
        CHECK(cancels_seen(&provider, &cancelled, &size) == 1);
        CHECK(read_int(&made.exporter, &made.exporter.ended) == 0);
        flag_set(&provider.let_go);
        CHECK(await_ended(&made.exporter, 1));
        CHECK(cancels_seen(&provider, &cancelled, &size) == 1);
        join_cancellable_call(&call);
    }
    free_cancellable_pair(&made, &provider);
}

/* What a host hears once a drop's cancels ran (rev 59). */

static int cancels_of(void *watched) {
    uint64_t cancelled = 0;
    uint32_t size = 0;
    return cancels_seen(watched, &cancelled, &size);
}

static void watch_cancels(host *seen, cancellable_provider *provider) {
    weivel_standard_lock_acquire(seen->lock);
    seen->count_cancels = cancels_of;
    seen->watched = provider;
    weivel_standard_lock_release(seen->lock);
}

static int await_cancels_ran(host *seen) {
    time_t deadline = time(NULL) + 10;
    while (read_int(seen, &seen->cancels_ran) == 0) {
        if (time(NULL) > deadline) {
            return 0;
        }
        sleep_milliseconds(1);
    }
    return 1;
}

/** The report came once for `connection`, before its ENDED, after `cancels` cancels had run. */
static void check_reported_once_before_ended(host *seen, uint64_t connection, int cancels) {
    CHECK(read_int(seen, &seen->cancels_ran) == 1);
    CHECK(read_seen(seen, &seen->cancels_ran_connection) == connection);
    CHECK(read_int(seen, &seen->ended_before_cancels_ran) == 0);
    CHECK(read_int(seen, &seen->cancels_when_ran) == cancels);
}

/** A drop whose one cancel stops the call reports once, after that cancel ran and before ENDED. */
static void check_a_drop_reports_its_cancel_ran(void) {
    cancellable_pair made;
    cancellable_provider provider;
    cancellable_call call;
    uint64_t connection;
    if (make_cancellable_pair(&made, &provider, 0)) {
        watch_cancels(&made.exporter, &provider);
        CHECK(await_seen(&made.exporter, &made.exporter.accepted));
        connection = read_seen(&made.exporter, &made.exporter.accepted);
        CHECK(start_cancellable_call(&call, made.mirror, 0, 42));
        CHECK(wait_for(&provider.entered));
        weivel_standard_wire_driver_end(made.exporter.driver, connection);
        CHECK(await_ended(&made.exporter, 1));
        check_reported_once_before_ended(&made.exporter, connection, 1);
        CHECK(wait_for(&call.done));
        sleep_milliseconds(50);
        CHECK(read_int(&made.exporter, &made.exporter.cancels_ran) == 1);
        join_cancellable_call(&call);
    }
    free_cancellable_pair(&made, &provider);
}

/** A drop that queued no cancel reports at once, while the call it could not cancel still runs. */
static void check_a_drop_with_no_cancel_reports_at_once(void) {
    served_pair made;
    scalars_call gated;
    uint64_t connection;
    if (!make_served_pair(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST_NATIVE, 0, 1)) {
        flag_set(&made.exporter.gate);
        free_served_pair(&made);
        return;
    }
    CHECK(await_seen(&made.exporter, &made.exporter.accepted));
    connection = read_seen(&made.exporter, &made.exporter.accepted);
    CHECK(start_scalars_call(&gated, made.mirror, GATED_FLAGS));
    CHECK(wait_for(&made.exporter.entered));
    weivel_standard_wire_driver_end(made.exporter.driver, connection);
    CHECK(await_cancels_ran(&made.exporter));
    CHECK(read_int(&made.exporter, &made.exporter.ended) == 0);
    flag_set(&made.exporter.gate);
    CHECK(await_ended(&made.exporter, 1));
    check_reported_once_before_ended(&made.exporter, connection, 0);
    join_scalars_call(&gated);
    free_served_pair(&made);
}

/**
 * A cancel that answers without stopping the call still reports, after it ran, while the call runs on; `ceiling` 1
 * leaves the cancel no thread, so the pool refuses it, which counts as run.
 */
static void check_a_drop_reports_a_cancel_that_left_the_call_running(int finds_nothing, uint32_t ceiling) {
    cancellable_pair made;
    cancellable_provider provider;
    cancellable_call call;
    uint64_t connection;
    if (make_cancellable_pair_at(&made, &provider, finds_nothing, ceiling)) {
        watch_cancels(&made.exporter, &provider);
        CHECK(await_seen(&made.exporter, &made.exporter.accepted));
        connection = read_seen(&made.exporter, &made.exporter.accepted);
        CHECK(start_cancellable_call(&call, made.mirror, 0, 7));
        CHECK(wait_for(&provider.entered));
        weivel_standard_wire_driver_end(made.exporter.driver, connection);
        CHECK(await_cancels_ran(&made.exporter));
        CHECK(read_int(&made.exporter, &made.exporter.ended) == 0);
        CHECK(!flag_read(&provider.let_go));
        flag_set(&provider.let_go);
        CHECK(await_ended(&made.exporter, 1));
        check_reported_once_before_ended(&made.exporter, connection, ceiling == 1 ? 0 : 1);
        CHECK(wait_for(&call.done));
        join_cancellable_call(&call);
    }
    free_cancellable_pair(&made, &provider);
}


/**
 * CANCELS_RAN waits for nothing on the release lane: with a release of the connection's holding blocked in the host,
 * the drop's report comes at once, while the connection's ENDED waits for that release.
 */
static void check_a_blocked_release_holds_ended_but_not_cancels_ran(void) {
    served_pair made;
    probe_cursor *cursor = NULL;
    uint64_t connection = 0;
    int reported = 0;
    if (make_served_pair(&made, WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST, 0, 1)) {
        CHECK(made.mirror->open(made.mirror->context, "walk", &cursor, NULL) == WEIVEL_STATUS_OK && cursor != NULL);
        CHECK(await_seen(&made.exporter, &made.exporter.accepted));
        connection = read_seen(&made.exporter, &made.exporter.accepted);
        gate_releases(&made.exporter, made.exporter.provider, connection);
        if (cursor != NULL) {
            made.mirror->release_cursor(made.mirror->context, cursor);
            CHECK(wait_for(&made.exporter.release_entered));
        }
        weivel_standard_wire_driver_end(made.exporter.driver, connection);
        reported = int_within(&made.exporter, &made.exporter.cancels_ran, 1, 2000u);
        CHECK(reported);
        CHECK(read_int(&made.exporter, &made.exporter.ended) == 0);
        flag_set(&made.exporter.release_gate);
        CHECK(await_ended(&made.exporter, 1));
        check_reported_once_before_ended(&made.exporter, connection, 0);
    }
    flag_set(&made.exporter.release_gate);
    free_served_pair(&made);
}

/**
 * `accepted` lists the connection an export accepted until the driver hears it end, and none for an import's export 0;
 * it counts past its capacity and refuses NULL ids with one. The end names that export to its own side alone.
 */
static void check_accepted_lists_an_exports_connections(void) {
    cancellable_pair made;
    cancellable_provider provider;
    uint64_t ids[4] = {0};
    size_t count = 9;
    uint64_t connection;
    uint64_t export_id;
    if (make_cancellable_pair(&made, &provider, 0)) {
        CHECK(await_seen(&made.exporter, &made.exporter.accepted));
        connection = read_seen(&made.exporter, &made.exporter.accepted);
        export_id = read_seen(&made.exporter, &made.exporter.accepted_export);
        CHECK(weivel_standard_wire_driver_accepted(made.exporter.driver, export_id, ids, 4, &count) ==
              WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        CHECK(count == 1 && ids[0] == connection);
        CHECK(weivel_standard_wire_driver_accepted(made.exporter.driver, export_id, NULL, 0, &count) ==
              WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        CHECK(count == 1);
        CHECK(weivel_standard_wire_driver_accepted(made.exporter.driver, export_id, NULL, 1, &count) ==
              WEIVEL_STANDARD_WIRE_ENGINE_MALFORMED);
        CHECK(weivel_standard_wire_driver_accepted(made.importer.driver, 0, ids, 4, &count) ==
              WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        CHECK(count == 0);
        weivel_standard_wire_driver_end(made.exporter.driver, connection);
        CHECK(await_ended(&made.exporter, 1));
        CHECK(await_ended(&made.importer, 1));
        CHECK(read_seen(&made.exporter, &made.exporter.ended_export) == export_id);
        CHECK(read_seen(&made.importer, &made.importer.ended_export) == 0);
        CHECK(weivel_standard_wire_driver_accepted(made.exporter.driver, export_id, ids, 4, &count) ==
              WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        CHECK(count == 0);
    }
    free_cancellable_pair(&made, &provider);
}

/** A C `receipt_cancellable`: `wait` holds until `cancel` lets it go, and `cancel` answers a receipt. */
typedef struct receipt_provider {
    receipt_cancellable definition;
    weivel_standard_lock *lock;
    guarded_flag entered;
    guarded_flag let_go;
    char receipts[4];
    int answered;
    int released;
} receipt_provider;

static weivel_status receipt_wait(void *context, uint64_t ticket) {
    receipt_provider *provider = context;
    (void)ticket;
    flag_set(&provider->entered);
    wait_for(&provider->let_go);
    return WEIVEL_STATUS_OK;
}

static weivel_status receipt_cancel(void *context, uint64_t ticket, cancel_receipt **receipt) {
    receipt_provider *provider = context;
    (void)ticket;
    weivel_standard_lock_acquire(provider->lock);
    *receipt = (cancel_receipt *)(void *)&provider->receipts[provider->answered++ % 4];
    weivel_standard_lock_release(provider->lock);
    flag_set(&provider->let_go);
    return WEIVEL_STATUS_OK;
}

static void receipt_release(void *context, cancel_receipt *receipt) {
    receipt_provider *provider = context;
    (void)receipt;
    weivel_standard_lock_acquire(provider->lock);
    provider->released++;
    weivel_standard_lock_release(provider->lock);
}

/** How many receipts the provider answered and released, waiting up to ten seconds for the two to agree. */
static int receipts_settled(receipt_provider *provider, int *answered) {
    time_t deadline = time(NULL) + 10;
    int released;
    do {
        weivel_standard_lock_acquire(provider->lock);
        *answered = provider->answered;
        released = provider->released;
        weivel_standard_lock_release(provider->lock);
        if (*answered > 0 && released == *answered) {
            return 1;
        }
        sleep_milliseconds(1);
    } while (time(NULL) <= deadline);
    return 0;
}

/** One `wait` through a `receipt_cancellable` mirror, made on a thread of its own. */
typedef struct receipt_call {
    const receipt_cancellable *mirror;
    weivel_status status;
    started_thread thread;
} receipt_call;

static void make_receipt_call(void *argument) {
    receipt_call *call = argument;
    call->status = call->mirror->wait(call->mirror->context, 5);
}

static int start_receipt_call(receipt_call *call, const void *mirror) {
    memset(call, 0, sizeof *call);
    call->mirror = mirror;
    return thread_start(&call->thread, make_receipt_call, call);
}

/** A handle the cancel a drop runs answers is released through its provider's release, as nothing sends it. */
static void check_a_cancel_releases_the_handle_it_answered(void) {
    const weivel_standard_wire_engine_functions *api = weivel_standard_wire_driver_api();
    receipt_provider provider;
    host exporter;
    host importer;
    receipt_call call;
    char endpoint[512];
    uint64_t connection = 0;
    const void *mirror = NULL;
    int answered = 0;
    memset(&provider, 0, sizeof provider);
    provider.definition.size = (uint32_t)sizeof provider.definition;
    provider.definition.context = &provider;
    provider.definition.wait = receipt_wait;
    provider.definition.cancel = receipt_cancel;
    provider.definition.release_receipt = receipt_release;
    provider.lock = weivel_standard_lock_create();
    flag_initialise(&provider.entered);
    flag_initialise(&provider.let_go);
    CHECK(make_host(&exporter));
    CHECK(make_host(&importer));
    importer.capability = "receipts";
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_described(&exporter, &provider.definition, wire_receipt_cancellable_description(), endpoint, "receipts",
                      "fixture", "fixture.identity");
    CHECK(api->contract(weivel_standard_wire_driver_engine(importer.driver), "receipts",
                        wire_receipt_cancellable_description(), NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(weivel_standard_wire_driver_connect(importer.driver, endpoint, TEST_SECRET, 32, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_seen(&importer, &importer.mirror));
    CHECK(api->stand_in(weivel_standard_wire_driver_engine(importer.driver), read_seen(&importer, &importer.mirror),
                        &mirror) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    if (mirror != NULL && await_seen(&exporter, &exporter.accepted) && start_receipt_call(&call, mirror)) {
        CHECK(wait_for(&provider.entered));
        weivel_standard_wire_driver_end(exporter.driver, read_seen(&exporter, &exporter.accepted));
        CHECK(await_ended(&exporter, 1));
        CHECK(receipts_settled(&provider, &answered));
        CHECK(answered == 1);
        thread_join(&call.thread);
    }
    flag_set(&provider.let_go);
    free_host(&importer);
    free_host(&exporter);
    flag_destroy(&provider.entered);
    flag_destroy(&provider.let_go);
    weivel_standard_lock_destroy(provider.lock);
}

/** The same served natively by the host: the handle reaches the host's `release` as a RELEASE record. */
static void check_a_host_cancel_releases_the_handle_it_answered(void) {
    served_pair made;
    receipt_call call;
    if (make_served_pair_of(&made, "receipts", wire_receipt_cancellable_description(),
                            WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST_NATIVE, 0, 1)) {
        weivel_standard_lock_acquire(made.exporter.lock);
        made.exporter.serves_receipts = 1;
        weivel_standard_lock_release(made.exporter.lock);
        if (await_seen(&made.exporter, &made.exporter.accepted) && start_receipt_call(&call, made.definition)) {
            CHECK(wait_for(&made.exporter.entered));
            weivel_standard_wire_driver_end(made.exporter.driver, read_seen(&made.exporter, &made.exporter.accepted));
            CHECK(await_ended(&made.exporter, 1));
            CHECK(await_seen(&made.exporter, &made.exporter.releases));
            CHECK(read_seen(&made.exporter, &made.exporter.released) == (uint64_t)(uintptr_t)made.exporter.cursor);
            thread_join(&call.thread);
        }
    }
    flag_set(&made.exporter.gate);
    free_served_pair(&made);
}

/* Calls made where they are read (spec 10.6). */

/**
 * At a pool ceiling of 1, with its one thread held by a blocking call, a second blocking call is refused for want of a
 * thread while a non-blocking call is made on the reader that read it, so the cancel lets the first call go.
 */
static void check_a_nonblocking_call_runs_on_the_reader_while_the_pool_is_full(void) {
    cancellable_pair made;
    cancellable_provider provider;
    cancellable_call held;
    cancellable_call refused;
    if (make_cancellable_pair_at(&made, &provider, 0, 1)) {
        CHECK(start_cancellable_call(&held, made.mirror, CALLS_WAIT, 7));
        CHECK(wait_for(&provider.entered));
        CHECK(start_cancellable_call(&refused, made.mirror, CALLS_WAIT, 8));
        CHECK(wait_for(&refused.done));
        CHECK(refused.status == WEIVEL_STATUS_REFUSED);
        CHECK(made.mirror->cancel(made.mirror->context, 7) == WEIVEL_STATUS_OK);
        CHECK(wait_for(&held.done));
        CHECK(held.status == WEIVEL_STATUS_OK);
        join_cancellable_call(&refused);
        join_cancellable_call(&held);
    }
    free_cancellable_pair(&made, &provider);
}

#define CONCURRENT_CALLERS 16
#define CALLS_EACH 200

/** One of many threads calling through one connection at once, each answer checked against its own call. */
typedef struct concurrent_caller {
    const probe *mirror;
    uint64_t first;
    int wrong;
    started_thread thread;
} concurrent_caller;

static int answers_its_call(const probe *mirror, uint64_t value) {
    uint32_t inverted = 0;
    uint64_t doubled = 0;
    int64_t negated = 0;
    double half = 0;
    size_t grown = 0;
    return mirror->scalars(mirror->context, (uint32_t)value, value, (int64_t)value, 2.0 * (double)value,
                           (size_t)value, &inverted, &doubled, &negated, &half, &grown) == WEIVEL_STATUS_OK &&
           inverted == ~(uint32_t)value && doubled == value * 2 && negated == -(int64_t)value &&
           half == (double)value && grown == (size_t)value + 1;
}

static void call_in_turn(void *argument) {
    concurrent_caller *caller = argument;
    uint64_t at;
    for (at = 0; at < CALLS_EACH; at++) {
        if (!answers_its_call(caller->mirror, caller->first + at)) {
            caller->wrong++;
        }
    }
}

/**
 * Many threads calling through one connection at once each get their own call's answer: frames written by the thread
 * that made them and by the writer thread never interleave, in either direction.
 */
static void check_concurrent_calls_each_get_their_own_answer(void) {
    counted_pair made;
    counted_provider provider;
    concurrent_caller callers[CONCURRENT_CALLERS];
    size_t at;
    if (make_counted_pair_at(&made, &provider, 0)) {
        for (at = 0; at < CONCURRENT_CALLERS; at++) {
            memset(&callers[at], 0, sizeof callers[at]);
            callers[at].mirror = made.mirror;
            callers[at].first = (uint64_t)(at + 1) * 100000u;
            CHECK(thread_start(&callers[at].thread, call_in_turn, &callers[at]));
        }
        for (at = 0; at < CONCURRENT_CALLERS; at++) {
            thread_join(&callers[at].thread);
            CHECK(callers[at].wrong == 0);
        }
    }
    free_counted_pair(&made, &provider);
}

/** An importer's listener counting what it hears. */
typedef struct counting_listener {
    listener definition;
    weivel_standard_lock *lock;
    int heard;
} counting_listener;

static weivel_status hear_counted(void *context, uint64_t value) {
    counting_listener *heard = context;
    (void)value;
    weivel_standard_lock_acquire(heard->lock);
    heard->heard++;
    weivel_standard_lock_release(heard->lock);
    return WEIVEL_STATUS_OK;
}

static weivel_status subscribe_nowhere(void *context, uint64_t topic, const listener *heard) {
    (void)context;
    (void)topic;
    (void)heard;
    return WEIVEL_STATUS_OK;
}

static weivel_status visit_each(void *context, uint64_t values, const listener *visitor) {
    uint64_t at;
    (void)context;
    for (at = 0; at < values; at++) {
        weivel_status status = visitor->hear(visitor->context, at);
        if (status != WEIVEL_STATUS_OK) {
            return status;
        }
    }
    return WEIVEL_STATUS_OK;
}

#define VISITS 50
#define VALUES_A_VISIT 3

/**
 * A non-blocking call made on the reader that read it calls back across into the caller's listener, whose answer only
 * that connection's reading brings: the reading is handed on before the call waits, so every visit is answered, and
 * handed back between them.
 */
static void check_a_call_calling_back_from_the_reader_is_answered(void) {
    const weivel_standard_wire_engine_functions *api = weivel_standard_wire_driver_api();
    host exporter;
    host importer;
    takes_definition provider;
    counting_listener heard;
    char endpoint[512];
    uint64_t connection = 0;
    const takes_definition *mirror = NULL;
    int visit;
    memset(&provider, 0, sizeof provider);
    provider.size = (uint32_t)sizeof provider;
    provider.subscribe = subscribe_nowhere;
    provider.visit = visit_each;
    memset(&heard, 0, sizeof heard);
    heard.definition.size = (uint32_t)sizeof heard.definition;
    heard.definition.context = &heard;
    heard.definition.hear = hear_counted;
    heard.lock = weivel_standard_lock_create();
    CHECK(make_host(&exporter));
    CHECK(make_host(&importer));
    importer.capability = "takes";
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_described(&exporter, &provider, wire_takes_definition_description(), endpoint, "takes", "fixture",
                      "fixture.identity");
    CHECK(api->contract(weivel_standard_wire_driver_engine(importer.driver), "takes",
                        wire_takes_definition_description(), NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(weivel_standard_wire_driver_connect(importer.driver, endpoint, TEST_SECRET, 32, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_seen(&importer, &importer.mirror));
    CHECK(api->stand_in(weivel_standard_wire_driver_engine(importer.driver), read_seen(&importer, &importer.mirror),
                        (const void **)&mirror) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    for (visit = 0; mirror != NULL && visit < VISITS; visit++) {
        CHECK(mirror->visit(mirror->context, VALUES_A_VISIT, &heard.definition) == WEIVEL_STATUS_OK);
    }
    weivel_standard_lock_acquire(heard.lock);
    CHECK(mirror == NULL || heard.heard == VISITS * VALUES_A_VISIT);
    weivel_standard_lock_release(heard.lock);
    free_host(&importer);
    free_host(&exporter);
    weivel_standard_lock_destroy(heard.lock);
}

static int make_host_bounded(host *made, uint32_t thread_ceiling, const weivel_standard_wire_engine_bounds *bounds) {
    weivel_standard_wire_driver_callbacks callbacks;
    weivel_standard_wire_driver_options options;
    memset(made, 0, sizeof *made);
    flag_initialise(&made->entered);
    flag_initialise(&made->gate);
    flag_initialise(&made->dropped);
    flag_initialise(&made->release_entered);
    flag_initialise(&made->release_gate);
    made->lock = weivel_standard_lock_create();
    memset(&callbacks, 0, sizeof callbacks);
    callbacks.size = (uint32_t)sizeof callbacks;
    callbacks.context = made;
    callbacks.mirror = on_mirror;
    callbacks.withdrawn = on_withdrawn;
    callbacks.provider_idle = on_idle;
    callbacks.ended = on_ended;
    callbacks.listed = on_listed;
    callbacks.connected = on_connected;
    callbacks.release = on_release;
    callbacks.let_go = on_let_go;
    callbacks.cancels_ran = on_cancels_ran;
    memset(&options, 0, sizeof options);
    options.size = (uint32_t)sizeof options;
    options.callbacks = &callbacks;
    options.thread_ceiling = thread_ceiling;
    options.bounds = bounds;
    return made->lock != NULL &&
           weivel_standard_wire_driver_create(&options, &made->driver) == WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}



#define BIG_BYTES ((size_t)256 * 1024)
static uint8_t *racing_big;
static weivel_standard_lock *progress_lock;
static long long progress_calls;
static long long progress_refused;
static guarded_flag racing_stop;

static weivel_status big_reflect(void *context, const probe_sample *sample, probe_reflection *reflection,
                                 weivel_standard_service_refusal *refusal) {
    (void)context;
    (void)sample;
    (void)refusal;
    memset(reflection, 0, sizeof *reflection);
    reflection->size = (uint32_t)sizeof *reflection;
    reflection->sample.size = (uint32_t)sizeof reflection->sample;
    reflection->sample.shade = PROBE_SHADE_LIGHT;
    reflection->sample.label = "big";
    reflection->sample.bytes = racing_big;
    reflection->sample.length = BIG_BYTES;
    return WEIVEL_STATUS_OK;
}

static weivel_status slow_scalars(void *context, uint32_t flags, uint64_t big, int64_t delta, double ratio,
                                  size_t amount, uint32_t *inverted, uint64_t *doubled, int64_t *negated,
                                  double *half, size_t *grown) {
    sleep_milliseconds(3);
    return scalars(context, flags, big, delta, ratio, amount, inverted, doubled, negated, half, grown);
}

typedef struct pause_caller {
    const probe *mirror;
    started_thread thread;
    int index;
} pause_caller;

static void note_progress(weivel_status status) {
    weivel_standard_lock_acquire(progress_lock);
    progress_calls++;
    if (status != WEIVEL_STATUS_OK) {
        progress_refused++;
    }
    weivel_standard_lock_release(progress_lock);
}

static void pause_call_loop(void *argument) {
    pause_caller *caller = argument;
    while (!flag_read(&racing_stop)) {
        probe_sample sample;
        probe_reflection reflection;
        uint32_t inverted = 0;
        uint64_t doubled = 0;
        int64_t negated = 0;
        double half = 0;
        size_t grown = 0;
        weivel_status status;
        memset(&sample, 0, sizeof sample);
        sample.size = (uint32_t)sizeof sample;
        sample.shade = PROBE_SHADE_LIGHT;
        sample.label = "x";
        memset(&reflection, 0, sizeof reflection);
        reflection.size = (uint32_t)sizeof reflection;
        if (caller->index % 2 == 0) {
            status = caller->mirror->reflect(caller->mirror->context, &sample, &reflection, NULL);
            if (status == WEIVEL_STATUS_OK) {
                caller->mirror->release_reflection(caller->mirror->context, &reflection);
            }
        } else {
            status = caller->mirror->scalars(caller->mirror->context, 1, 2, 3, 4.0, 5, &inverted, &doubled,
                                             &negated, &half, &grown);
        }
        note_progress(status);
    }
}

#define PAUSE_CALLERS 24

/** The callers never return, so neither they nor the hosts they call into could be let go before another case. */
static void end_the_run_beside_stalled_callers(void) {
    endpoints_end();
    exit(check_summary("wire_driver_test"));
}

static int pause_flow(uint32_t frames_high, int seconds) {
    weivel_standard_wire_engine_bounds bounds;
    host exporter;
    host importer;
    probe provider = a_provider();
    char endpoint[512];
    uint64_t connection = 0;
    const probe *mirror = NULL;
    pause_caller callers[PAUSE_CALLERS];
    long long last = -1;
    time_t last_change = time(NULL);
    time_t begun = time(NULL);
    int stalled = 0;
    int at;
    racing_big = calloc(1, BIG_BYTES);
    flag_initialise(&racing_stop);
    progress_lock = weivel_standard_lock_create();
    memset(&bounds, 0, sizeof bounds);
    bounds.size = (uint32_t)sizeof bounds;
    bounds.frames_high = frames_high;
    bounds.frames_bound = 100000;
    bounds.nonblocking_per_connection = 100000;
    bounds.nonblocking_per_export = 100000;
    provider.reflect = big_reflect;
    provider.scalars = slow_scalars;
    CHECK(make_host_bounded(&exporter, 0, &bounds));
    CHECK(make_host(&importer));
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_probe(&exporter, &provider, endpoint);
    CHECK(weivel_standard_wire_driver_api()->contract(weivel_standard_wire_driver_engine(importer.driver), "probe",
                                                      wire_probe_description(), NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(weivel_standard_wire_driver_connect(importer.driver, endpoint, TEST_SECRET, 32, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_seen(&importer, &importer.mirror));
    CHECK(weivel_standard_wire_driver_api()->stand_in(weivel_standard_wire_driver_engine(importer.driver),
                                                      read_seen(&importer, &importer.mirror),
                                                      (const void **)&mirror) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    for (at = 0; mirror != NULL && at < PAUSE_CALLERS; at++) {
        callers[at].mirror = mirror;
        callers[at].index = at;
        CHECK(thread_start(&callers[at].thread, pause_call_loop, &callers[at]));
    }
    while (mirror != NULL && time(NULL) - begun < seconds) {
        long long now_calls;
        sleep_milliseconds(200);
        weivel_standard_lock_acquire(progress_lock);
        now_calls = progress_calls;
        weivel_standard_lock_release(progress_lock);
        if (now_calls != last) {
            last = now_calls;
            last_change = time(NULL);
        } else if (time(NULL) - last_change >= 3) {
            stalled = 1;
            break;
        }
    }
    CHECK(!stalled);
    if (stalled) {
        end_the_run_beside_stalled_callers();
    }
    flag_set(&racing_stop);
    for (at = 0; mirror != NULL && at < PAUSE_CALLERS; at++) {
        thread_join(&callers[at].thread);
    }
    free_host(&importer);
    free_host(&exporter);
    flag_destroy(&racing_stop);
    return 0;
}



static void make_takes_provider(takes_definition *provider) {
    memset(provider, 0, sizeof *provider);
    provider->size = (uint32_t)sizeof *provider;
    provider->subscribe = subscribe_nowhere;
    provider->visit = visit_each;
}

static const takes_definition *connect_takes(host *importer, const char *endpoint) {
    const weivel_standard_wire_engine_functions *api = weivel_standard_wire_driver_api();
    uint64_t connection = 0;
    const takes_definition *mirror = NULL;
    importer->capability = "takes";
    CHECK(api->contract(weivel_standard_wire_driver_engine(importer->driver), "takes",
                        wire_takes_definition_description(), NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(weivel_standard_wire_driver_connect(importer->driver, endpoint, TEST_SECRET, 32, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_seen(importer, &importer->mirror));
    CHECK(api->stand_in(weivel_standard_wire_driver_engine(importer->driver), read_seen(importer, &importer->mirror),
                        (const void **)&mirror) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    return mirror;
}

static int park_flow(uint32_t ceiling, int same_connection) {
    host exporter;
    host first;
    host second;
    takes_definition provider;
    counting_listener heard;
    char endpoint[512];
    const takes_definition *one;
    const takes_definition *two;
    weivel_status status_one = WEIVEL_STATUS_REFUSED;
    weivel_status status_two = WEIVEL_STATUS_REFUSED;
    weivel_status status_three = WEIVEL_STATUS_REFUSED;
    make_takes_provider(&provider);
    memset(&heard, 0, sizeof heard);
    heard.definition.size = (uint32_t)sizeof heard.definition;
    heard.definition.context = &heard;
    heard.definition.hear = hear_counted;
    heard.lock = weivel_standard_lock_create();
    CHECK(make_host_serving(&exporter, ceiling, 0));
    CHECK(make_host(&first));
    CHECK(make_host(&second));
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_described(&exporter, &provider, wire_takes_definition_description(), endpoint, "takes", "fixture",
                      "fixture.identity");
    one = connect_takes(&first, endpoint);
    two = same_connection ? one : connect_takes(&second, endpoint);
    if (one != NULL && two != NULL) {
        status_one = one->visit(one->context, 2, &heard.definition);
        sleep_milliseconds(300);
        status_two = two->visit(two->context, 2, &heard.definition);
        sleep_milliseconds(300);
        status_three = two->visit(two->context, 2, &heard.definition);
    }
    free_host(&second);
    free_host(&first);
    free_host(&exporter);
    weivel_standard_lock_destroy(heard.lock);
    return status_one == WEIVEL_STATUS_OK && status_two == WEIVEL_STATUS_OK && status_three == WEIVEL_STATUS_OK
               ? 0
               : 4;
}



typedef struct churn_caller {
    /** NULL when the importer never got it, a failed check already: the caller then makes no call. */
    const takes_definition *takes;
    counting_listener *heard;
    started_thread thread;
} churn_caller;

static void churn_loop(void *argument) {
    churn_caller *caller = argument;
    while (caller->takes != NULL && !flag_read(&racing_stop)) {
        if (caller->takes->visit(caller->takes->context, 3, &caller->heard->definition) != WEIVEL_STATUS_OK) {
            break;
        }
    }
}

static int churn_flow(int rounds) {
    int round;
    for (round = 0; round < rounds; round++) {
        host exporter;
        host importer;
        takes_definition provider;
        counting_listener heard;
        char endpoint[512];
        churn_caller callers[6];
        int at;
        flag_initialise(&racing_stop);
        make_takes_provider(&provider);
        memset(&heard, 0, sizeof heard);
        heard.definition.size = (uint32_t)sizeof heard.definition;
        heard.definition.context = &heard;
        heard.definition.hear = hear_counted;
        heard.lock = weivel_standard_lock_create();
        CHECK(make_host(&exporter));
        CHECK(make_host(&importer));
        fresh_endpoint(endpoint, sizeof endpoint);
        provide_described(&exporter, &provider, wire_takes_definition_description(), endpoint, "takes", "fixture",
                          "fixture.identity");
        callers[0].takes = connect_takes(&importer, endpoint);
        for (at = 0; at < 6; at++) {
            callers[at].takes = callers[0].takes;
            callers[at].heard = &heard;
            CHECK(thread_start(&callers[at].thread, churn_loop, &callers[at]));
        }
        sleep_milliseconds(20 + (round % 7) * 15);
        if (round % 2 == 0) {
            free_host(&exporter);
            flag_set(&racing_stop);
            for (at = 0; at < 6; at++) {
                thread_join(&callers[at].thread);
            }
            free_host(&importer);
        } else {
            weivel_standard_wire_driver_end(exporter.driver, read_seen(&exporter, &exporter.accepted));
            flag_set(&racing_stop);
            for (at = 0; at < 6; at++) {
                thread_join(&callers[at].thread);
            }
            free_host(&importer);
            free_host(&exporter);
        }
        weivel_standard_lock_destroy(heard.lock);
        flag_destroy(&racing_stop);
    }
    return 0;
}



typedef struct uaf_caller {
    const probe *mirror;
    started_thread thread;
    int failed;
} uaf_caller;

static void uaf_loop(void *argument) {
    uaf_caller *caller = argument;
    while (caller->mirror != NULL && !flag_read(&racing_stop)) {
        uint32_t inverted = 0;
        uint64_t doubled = 0;
        int64_t negated = 0;
        double half = 0;
        size_t grown = 0;
        if (caller->mirror->scalars(caller->mirror->context, 1, 2, 3, 4.0, 5, &inverted, &doubled, &negated, &half,
                                    &grown) != WEIVEL_STATUS_OK) {
            caller->failed++;
            sleep_milliseconds(1);
        }
    }
}

static int end_under_writes(int rounds) {
    int round;
    for (round = 0; round < rounds; round++) {
        host exporter;
        host importer;
        probe provider = a_provider();
        char endpoint[512];
        uint64_t connection = 0;
        const probe *mirror = NULL;
        uaf_caller callers[4];
        int at;
        flag_initialise(&racing_stop);
        CHECK(make_host(&exporter));
        CHECK(make_host(&importer));
        fresh_endpoint(endpoint, sizeof endpoint);
        provide_probe(&exporter, &provider, endpoint);
        CHECK(weivel_standard_wire_driver_api()->contract(weivel_standard_wire_driver_engine(importer.driver), "probe",
                                                          wire_probe_description(), NULL) ==
              WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        CHECK(weivel_standard_wire_driver_connect(importer.driver, endpoint, TEST_SECRET, 32, &connection, NULL) ==
              WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        CHECK(await_seen(&importer, &importer.mirror));
        CHECK(weivel_standard_wire_driver_api()->stand_in(weivel_standard_wire_driver_engine(importer.driver),
                                                          read_seen(&importer, &importer.mirror),
                                                          (const void **)&mirror) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
        for (at = 0; at < 4; at++) {
            callers[at].mirror = mirror;
            callers[at].failed = 0;
            CHECK(thread_start(&callers[at].thread, uaf_loop, &callers[at]));
        }
        sleep_milliseconds(50);
        weivel_standard_wire_driver_end(exporter.driver, read_seen(&exporter, &exporter.accepted));
        sleep_milliseconds(300);
        flag_set(&racing_stop);
        for (at = 0; at < 4; at++) {
            thread_join(&callers[at].thread);
        }
        free_host(&importer);
        free_host(&exporter);
        flag_destroy(&racing_stop);
    }
    return 0;
}


/**
 * With a frames high-water mark of 1 every few answers pause the reading: whatever order the engine's PAUSE and RESUME
 * and the FED runs between them take, the reading always resumes and calls keep finishing.
 */
static void check_a_paused_reading_always_resumes(void) {
    CHECK(pause_flow(1, 5) == 0);
}

/**
 * A FED run letting go of the reading takes no pool thread: at a pool ceiling of 1 and of 2, callbacks on one and on
 * two connections are each answered after the connections went quiet.
 */
static void check_letting_go_of_the_reading_takes_no_pool_thread(void) {
    CHECK(park_flow(1, 1) == 0);
    CHECK(park_flow(1, 0) == 0);
    CHECK(park_flow(2, 0) == 0);
}

/** Callbacks and FED runs racing a connection's end and a driver's destroy free nothing a thread still uses. */
static void check_ends_and_destroys_under_callbacks_use_nothing_freed(void) {
    CHECK(churn_flow(8) == 0);
}

/** Writes made by calling threads racing the connection's end use nothing ENDED freed. */
static void check_writes_racing_an_end_use_nothing_freed(void) {
    CHECK(end_under_writes(4) == 0);
}

#define MANY_CALLERS 128
#define MANY_CALLS 20

static void call_many(void *argument) {
    concurrent_caller *caller = argument;
    uint64_t at;
    for (at = 0; at < MANY_CALLS; at++) {
        if (!answers_its_call(caller->mirror, caller->first + at)) {
            caller->wrong++;
        }
    }
}

/** More calls arriving in one read than the FED runs a reader keeps are each answered, the rest made on the pool. */
static void check_calls_past_the_kept_runs_are_each_answered(void) {
    weivel_standard_wire_engine_bounds bounds;
    host exporter;
    host importer;
    probe provider = a_provider();
    char endpoint[512];
    uint64_t connection = 0;
    const probe *mirror = NULL;
    concurrent_caller callers[MANY_CALLERS];
    size_t at;
    memset(&bounds, 0, sizeof bounds);
    bounds.size = (uint32_t)sizeof bounds;
    bounds.nonblocking_per_connection = 1000;
    bounds.nonblocking_per_export = 1000;
    bounds.frames_high = 1000;
    bounds.frames_bound = 2000;
    CHECK(make_host_bounded(&exporter, 0, &bounds));
    CHECK(make_host_bounded(&importer, 0, &bounds));
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_probe(&exporter, &provider, endpoint);
    CHECK(weivel_standard_wire_driver_api()->contract(weivel_standard_wire_driver_engine(importer.driver), "probe",
                                                      wire_probe_description(), NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(weivel_standard_wire_driver_connect(importer.driver, endpoint, TEST_SECRET, 32, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_seen(&importer, &importer.mirror));
    CHECK(weivel_standard_wire_driver_api()->stand_in(weivel_standard_wire_driver_engine(importer.driver),
                                                      read_seen(&importer, &importer.mirror),
                                                      (const void **)&mirror) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    for (at = 0; mirror != NULL && at < MANY_CALLERS; at++) {
        memset(&callers[at], 0, sizeof callers[at]);
        callers[at].mirror = mirror;
        callers[at].first = (uint64_t)(at + 1) * 1000u;
        CHECK(thread_start(&callers[at].thread, call_many, &callers[at]));
    }
    for (at = 0; mirror != NULL && at < MANY_CALLERS; at++) {
        thread_join(&callers[at].thread);
        CHECK(callers[at].wrong == 0);
    }
    free_host(&importer);
    free_host(&exporter);
}


static void subscribe_in_turn(void *argument) {
    churn_caller *caller = argument;
    while (caller->takes != NULL && !flag_read(&racing_stop)) {
        if (caller->takes->subscribe(caller->takes->context, 7, &caller->heard->definition) != WEIVEL_STATUS_OK) {
            sleep_milliseconds(1);
        }
    }
}

/**
 * Destroying an exporter while its pool threads answer @blocking calls frees no connection record a pool thread still
 * writes through: destroy frees them only once the pool, the drain and the lane returned.
 */
static void check_destroy_under_blocking_answers_uses_nothing_freed(void) {
    int round;
    for (round = 0; round < 6; round++) {
        host exporter;
        host importer;
        takes_definition provider;
        counting_listener heard;
        char endpoint[512];
        churn_caller callers[6];
        int at;
        flag_initialise(&racing_stop);
        make_takes_provider(&provider);
        memset(&heard, 0, sizeof heard);
        heard.definition.size = (uint32_t)sizeof heard.definition;
        heard.definition.context = &heard;
        heard.definition.hear = hear_counted;
        heard.lock = weivel_standard_lock_create();
        CHECK(make_host(&exporter));
        CHECK(make_host(&importer));
        fresh_endpoint(endpoint, sizeof endpoint);
        provide_described(&exporter, &provider, wire_takes_definition_description(), endpoint, "takes", "fixture",
                          "fixture.identity");
        callers[0].takes = connect_takes(&importer, endpoint);
        for (at = 0; at < 6; at++) {
            callers[at].takes = callers[0].takes;
            callers[at].heard = &heard;
            CHECK(thread_start(&callers[at].thread, subscribe_in_turn, &callers[at]));
        }
        sleep_milliseconds(100);
        free_host(&exporter);
        flag_set(&racing_stop);
        for (at = 0; at < 6; at++) {
            thread_join(&callers[at].thread);
        }
        free_host(&importer);
        weivel_standard_lock_destroy(heard.lock);
        flag_destroy(&racing_stop);
    }
}

#if defined(__linux__)
#include <dirent.h>

static int live_threads(void) {
    DIR *tasks = opendir("/proc/self/task");
    struct dirent *entry;
    int count = 0;
    if (tasks == NULL) {
        return -1;
    }
    while ((entry = readdir(tasks)) != NULL) {
        count += entry->d_name[0] != '.';
    }
    closedir(tasks);
    return count;
}
#else
static int live_threads(void) {
    return -1;
}
#endif

#define NESTING_CALLERS 16
#define NESTING_VISITS 20

static void visit_in_turn(void *argument) {
    churn_caller *caller = argument;
    int visit;
    for (visit = 0; caller->takes != NULL && visit < NESTING_VISITS; visit++) {
        CHECK(caller->takes->visit(caller->takes->context, 2, &caller->heard->definition) == WEIVEL_STATUS_OK);
    }
}

/**
 * The reading threads that many callbacks at once made a connection start return once idle but one: after the calls
 * unwind, the process runs about as many threads as before them (counted where the system lists them).
 */
static void check_idle_reading_threads_return(void) {
    host exporter;
    host importer;
    takes_definition provider;
    counting_listener heard;
    char endpoint[512];
    churn_caller callers[NESTING_CALLERS];
    int before;
    int at;
    make_takes_provider(&provider);
    memset(&heard, 0, sizeof heard);
    heard.definition.size = (uint32_t)sizeof heard.definition;
    heard.definition.context = &heard;
    heard.definition.hear = hear_counted;
    heard.lock = weivel_standard_lock_create();
    CHECK(make_host_serving(&exporter, 1, 0));
    CHECK(make_host(&importer));
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_described(&exporter, &provider, wire_takes_definition_description(), endpoint, "takes", "fixture",
                      "fixture.identity");
    callers[0].takes = connect_takes(&importer, endpoint);
    CHECK(callers[0].takes != NULL &&
          callers[0].takes->visit(callers[0].takes->context, 1, &heard.definition) == WEIVEL_STATUS_OK);
    sleep_milliseconds(200);
    before = live_threads();
    for (at = 0; at < NESTING_CALLERS; at++) {
        callers[at].takes = callers[0].takes;
        callers[at].heard = &heard;
        CHECK(thread_start(&callers[at].thread, visit_in_turn, &callers[at]));
    }
    for (at = 0; at < NESTING_CALLERS; at++) {
        thread_join(&callers[at].thread);
    }
    sleep_milliseconds(300);
    CHECK(before < 0 || live_threads() <= before + 3);
    free_host(&importer);
    free_host(&exporter);
    weivel_standard_lock_destroy(heard.lock);
}


#if defined(WEIVEL_STANDARD_TESTING)
#include "allocation.h"

/** As visit_each, with its own thread's next allocation failing just before the callback. */
static weivel_status visit_with_no_memory(void *context, uint64_t values, const listener *visitor) {
    weivel_status status;
    (void)context;
    (void)values;
    weivel_standard_memory_fail_at(1);
    status = visitor->hear(visitor->context, 0);
    weivel_standard_memory_fail_at(0);
    return status;
}

/**
 * A callback from a call on the reading thread, when no other reading thread can be had (here, no memory for one), is
 * refused unsent rather than waiting on the reading it holds.
 */
static void check_a_callback_with_no_reading_thread_is_refused(void) {
    host exporter;
    host importer;
    takes_definition provider;
    counting_listener heard;
    char endpoint[512];
    const takes_definition *mirror;
    make_takes_provider(&provider);
    provider.visit = visit_with_no_memory;
    memset(&heard, 0, sizeof heard);
    heard.definition.size = (uint32_t)sizeof heard.definition;
    heard.definition.context = &heard;
    heard.definition.hear = hear_counted;
    heard.lock = weivel_standard_lock_create();
    CHECK(make_host(&exporter));
    CHECK(make_host(&importer));
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_described(&exporter, &provider, wire_takes_definition_description(), endpoint, "takes", "fixture",
                      "fixture.identity");
    mirror = connect_takes(&importer, endpoint);
    if (mirror != NULL) {
        CHECK(mirror->visit(mirror->context, 1, &heard.definition) == WEIVEL_STATUS_REFUSED);
        CHECK(heard.heard == 0);
    }
    free_host(&importer);
    free_host(&exporter);
    weivel_standard_lock_destroy(heard.lock);
}


/** A `subscriptions` provider keeping each listener it was lent, its releases held by a gate. */
typedef struct rw_keeping_subscriptions {
    subscriptions definition;
    guarded_flag gate;
    const listener *kept[2];
    int count;
    char tokens[2];
} rw_keeping_subscriptions;

static weivel_status rw_subscribe_keeping(void *context, const listener *heard, subscription **answered) {
    rw_keeping_subscriptions *provider = context;
    int at = provider->count < 2 ? provider->count++ : 1;
    provider->kept[at] = heard;
    *answered = (subscription *)(void *)&provider->tokens[at];
    return WEIVEL_STATUS_OK;
}

static void rw_release_kept_when_let(void *context, subscription *answered) {
    rw_keeping_subscriptions *provider = context;
    (void)answered;
    while (!flag_read(&provider->gate)) {
        sleep_milliseconds(1);
    }
}

/** The importer side: the first subscription, released from inside the second listener's call. */
typedef struct rw_releasing_listener {
    listener definition;
    const subscriptions *mirror;
    subscription *first;
    uint64_t fail_at;
    guarded_flag released;
} rw_releasing_listener;

static weivel_status rw_hear_and_release_first(void *context, uint64_t value) {
    rw_releasing_listener *heard = context;
    (void)value;
    weivel_standard_memory_fail_at(heard->fail_at);
    heard->mirror->release_subscription(heard->mirror->context, heard->first);
    weivel_standard_memory_fail_at(0);
    flag_set(&heard->released);
    return WEIVEL_STATUS_OK;
}

/**
 * The reading thread's allocation, counted from inside `hear`, that starting a second reading thread makes; the two
 * before it go to sending the release (measured).
 */
#define RW_READING_THREAD_ALLOCATION 3

static int rw_logged_no_wait;

static void rw_log_no_wait(void *context, uint32_t level, const char *text) {
    (void)context;
    (void)level;
    if (text != NULL && strstr(text, "without waiting") != NULL) {
        rw_logged_no_wait = 1;
    }
}

typedef struct rw_exporter_call {
    const listener *target;
    weivel_status status;
    guarded_flag done;
    started_thread thread;
} rw_exporter_call;

static int rw_done_within_two_seconds(guarded_flag *flag) {
    time_t deadline = time(NULL) + 3;
    while (!flag_read(flag) && time(NULL) < deadline) {
        sleep_milliseconds(1);
    }
    return flag_read(flag);
}

static void rw_call_kept_listener(void *argument) {
    rw_exporter_call *call = argument;
    call->status = call->target->hear(call->target->context, 1);
    flag_set(&call->done);
}

/**
 * One attempt: the exporter calls the importer's second listener, whose call (on the importer's reading thread)
 * releases the first subscription while the exporter holds its release of the first listener behind a gate, with the
 * reading thread's `fail_at`th allocation from there failing. Answers 1 when the release returned at once with the
 * gate still closed and the engine logged it, 0 when the failure fell elsewhere.
 */
static int rw_release_without_wait_attempt(uint64_t fail_at) {
    host exporter;
    host importer;
    rw_keeping_subscriptions provider;
    rw_releasing_listener second;
    listener first_listener;
    char endpoint[512];
    uint64_t connection = 0;
    const subscriptions *mirror = NULL;
    subscription *first = NULL;
    subscription *other = NULL;
    rw_exporter_call call;
    int returned_at_once = 0;
    memset(&provider, 0, sizeof provider);
    provider.definition.size = (uint32_t)sizeof provider.definition;
    provider.definition.context = &provider;
    provider.definition.subscribe = rw_subscribe_keeping;
    provider.definition.release_subscription = rw_release_kept_when_let;
    flag_initialise(&provider.gate);
    memset(&first_listener, 0, sizeof first_listener);
    first_listener.size = (uint32_t)sizeof first_listener;
    first_listener.hear = hear_nothing;
    memset(&second, 0, sizeof second);
    second.definition.size = (uint32_t)sizeof second.definition;
    second.definition.context = &second;
    second.definition.hear = rw_hear_and_release_first;
    second.fail_at = fail_at;
    flag_initialise(&second.released);
    memset(&call, 0, sizeof call);
    flag_initialise(&call.done);
    rw_logged_no_wait = 0;
    CHECK(make_host(&exporter));
    CHECK(make_host(&importer));
    {
        weivel_standard_wire_driver_callbacks callbacks;
        weivel_standard_wire_driver_options options;
        weivel_standard_wire_driver_destroy(importer.driver);
        memset(&callbacks, 0, sizeof callbacks);
        callbacks.size = (uint32_t)sizeof callbacks;
        callbacks.context = &importer;
        callbacks.mirror = on_mirror;
        callbacks.withdrawn = on_withdrawn;
        callbacks.provider_idle = on_idle;
        callbacks.ended = on_ended;
        callbacks.listed = on_listed;
        callbacks.connected = on_connected;
        callbacks.release = on_release;
        callbacks.let_go = on_let_go;
        callbacks.cancels_ran = on_cancels_ran;
        callbacks.log = rw_log_no_wait;
        memset(&options, 0, sizeof options);
        options.size = (uint32_t)sizeof options;
        options.callbacks = &callbacks;
        CHECK(weivel_standard_wire_driver_create(&options, &importer.driver) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    }
    importer.capability = "subscriptions";
    fresh_endpoint(endpoint, sizeof endpoint);
    provide_described(&exporter, &provider.definition, wire_subscriptions_description(), endpoint, "subscriptions",
                      "fixture", "fixture.identity");
    CHECK(weivel_standard_wire_driver_api()->contract(weivel_standard_wire_driver_engine(importer.driver),
                                                      "subscriptions", wire_subscriptions_description(),
                                                      NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(weivel_standard_wire_driver_connect(importer.driver, endpoint, TEST_SECRET, 32, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(await_seen(&importer, &importer.mirror));
    CHECK(weivel_standard_wire_driver_api()->stand_in(weivel_standard_wire_driver_engine(importer.driver),
                                                      read_seen(&importer, &importer.mirror),
                                                      (const void **)&mirror) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    if (mirror != NULL && mirror->subscribe(mirror->context, &first_listener, &first) == WEIVEL_STATUS_OK &&
        mirror->subscribe(mirror->context, &second.definition, &other) == WEIVEL_STATUS_OK &&
        provider.kept[1] != NULL) {
        second.mirror = mirror;
        second.first = first;
        call.target = provider.kept[1];
        CHECK(thread_start(&call.thread, rw_call_kept_listener, &call));
        returned_at_once = rw_done_within_two_seconds(&call.done) && !flag_read(&provider.gate);
        if (!returned_at_once) {
            weivel_standard_wire_driver_end(importer.driver, connection);
        }
        flag_set(&provider.gate);
        thread_join(&call.thread);
    }
    flag_set(&provider.gate);
    free_host(&importer);
    free_host(&exporter);
    return returned_at_once && call.status == WEIVEL_STATUS_OK && flag_read(&second.released) && rw_logged_no_wait;
}

/**
 * A release through a stand-in, made from a call on the reading thread when no other reading thread can be had (here,
 * no memory for one), returns without waiting for the peer to release what its handle's call lent, and the engine
 * logs that it did; with memory, the same release waits for the gate.
 */
static void check_a_release_with_no_reading_thread_returns_and_logs(void) {
    CHECK(rw_release_without_wait_attempt(RW_READING_THREAD_ALLOCATION));
    CHECK(!rw_release_without_wait_attempt(0));
}
#endif

static void check_a_driver_that_stopped_connecting_answers_ended(void) {
    host importer;
    char endpoint[512];
    uint64_t connection = 0;
    CHECK(make_host(&importer));
    fresh_endpoint(endpoint, sizeof endpoint);
    CHECK(weivel_standard_wire_driver_connect(importer.driver, endpoint, TEST_SECRET, 32, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_NO_ENDPOINT);
    weivel_standard_wire_driver_stop_connecting(NULL);
    weivel_standard_wire_driver_stop_connecting(importer.driver);
    CHECK(weivel_standard_wire_driver_connect(importer.driver, endpoint, TEST_SECRET, 32, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_ENDED);
    free_host(&importer);
}

int main(int argument_count, char **arguments) {
    if (!endpoints_begin()) {
        fprintf(stderr, "wire_driver_test: no directory for endpoints\n");
        return 1;
    }
#if defined(WEIVEL_STANDARD_TESTING)
    if (argument_count > 1 && strcmp(arguments[1], "memory") == 0) {
        check_a_callback_with_no_reading_thread_is_refused();
        check_a_release_with_no_reading_thread_returns_and_logs();
        endpoints_end();
        return check_summary("wire_driver_memory_test");
    }
#endif
    (void)argument_count;
    (void)arguments;
    check_a_call_crosses_two_drivers_over_the_transport();
    check_an_export_ends_a_connection_it_accepted();
    check_a_wrong_secret_never_lists();
    check_a_driver_that_stopped_connecting_answers_ended();
    check_connections_past_the_listeners_census_are_served();
    check_failed_handshakes_give_their_place_back();
    check_long_names_reach_the_host_whole();
    check_a_native_provider_is_served_from_serve();
    check_a_native_serve_calling_back_through_c_is_refused_while_the_loop_waits();
    check_a_native_provider_of_two_capabilities_is_served_each();
    check_a_blocking_serve_holds_no_call_behind_it(WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST_NATIVE);
    check_a_blocking_serve_holds_no_call_behind_it(WEIVEL_STANDARD_WIRE_ENGINE_SERVED_BY_HOST);
    check_a_release_reaches_release();
    check_no_serve_answers_refused();
    check_a_serve_past_the_ceiling_is_refused();
    check_a_connection_ending_under_a_serve();
    check_let_go_waits_for_its_release();
    check_provider_idle_waits_for_its_release();
    check_a_host_release_runs_while_every_call_thread_blocks();
    check_each_capability_releases_its_own_handle();
    check_a_blocking_release_holds_back_only_its_own_provider();
    check_destroy_delivers_a_blocked_release_and_what_waits_for_it();
    check_destroy_delivers_the_releases_its_ending_causes();
    check_a_serve_past_the_record_area_is_served();
    check_a_refused_serve_releases_its_references();
    check_a_release_past_the_ceiling_runs_once_a_thread_is_free();
    check_destroy_runs_every_engine_release_at_a_ceiling_of_one();
    check_an_ending_export_fails_the_importers_call_at_once();
    check_an_ending_export_fails_the_importers_served_call_at_once();
    check_a_drop_cancels_the_call_it_was_serving(0);
    check_a_drop_cancels_the_call_it_was_serving(1);
    check_a_cancel_finding_nothing_leaves_the_drop_waiting();
    check_a_drop_reports_its_cancel_ran();
    check_a_drop_with_no_cancel_reports_at_once();
    check_a_blocked_release_holds_ended_but_not_cancels_ran();
    check_accepted_lists_an_exports_connections();
    check_a_drop_reports_a_cancel_that_left_the_call_running(1, 0);
    check_a_drop_reports_a_cancel_that_left_the_call_running(0, 1);
    check_a_null_in_the_running_call_reaches_the_cancel_as_null();
    check_a_cancel_releases_the_handle_it_answered();
    check_a_host_cancel_releases_the_handle_it_answered();
    check_an_ending_import_is_heard_by_the_exporter_at_once();
    check_an_end_the_engine_starts_fails_the_importers_call_at_once();
    check_the_release_thread_never_waits_on_a_dropped_handle();
    check_destroy_delivers_what_a_release_callback_queues();
    check_a_nonblocking_call_runs_on_the_reader_while_the_pool_is_full();
    check_concurrent_calls_each_get_their_own_answer();
    check_a_call_calling_back_from_the_reader_is_answered();
    check_a_paused_reading_always_resumes();
    check_letting_go_of_the_reading_takes_no_pool_thread();
    check_ends_and_destroys_under_callbacks_use_nothing_freed();
    check_writes_racing_an_end_use_nothing_freed();
    check_calls_past_the_kept_runs_are_each_answered();
    check_destroy_under_blocking_answers_uses_nothing_freed();
    check_idle_reading_threads_return();
    endpoints_end();
    return check_summary("wire_driver_test");
}
