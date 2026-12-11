#include "check.h"
#include "test_threads.h"

#include <string.h>
#include <time.h>

#include "lock.h"
#include "weivel/wire_driver.h"
#include "wire/endpoints.h"
#include "wire/probe.h"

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
} host;

static void on_connected(void *context, uint64_t connection, uint64_t export_id) {
    host *seen = context;
    if (export_id == 0) {
        return;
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
    if (count != 1 || strcmp(capabilities[0].capability, "probe") != 0 || strcmp(import_name, "fixture") != 0 ||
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
    seen->idle = provider;
    weivel_standard_lock_release(seen->lock);
}

static void on_ended(void *context, uint64_t connection, uint32_t why, const char *detail) {
    host *seen = context;
    (void)connection;
    (void)why;
    (void)detail;
    weivel_standard_lock_acquire(seen->lock);
    seen->ended++;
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

static int make_host(host *made) {
    weivel_standard_wire_driver_callbacks callbacks;
    weivel_standard_wire_driver_options options;
    memset(made, 0, sizeof *made);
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
    memset(&options, 0, sizeof options);
    options.size = (uint32_t)sizeof options;
    options.callbacks = &callbacks;
    return made->lock != NULL &&
           weivel_standard_wire_driver_create(&options, &made->driver) == WEIVEL_STANDARD_WIRE_ENGINE_DONE;
}

static void free_host(host *made) {
    weivel_standard_wire_driver_destroy(made->driver);
    weivel_standard_lock_destroy(made->lock);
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

/** Provides `capability` as `import_name` and `identity` on a fresh export the exporter listens for at `endpoint`. */
static uint64_t provide_named(host *exporter, const probe *provider, const char *endpoint, const char *capability,
                              const char *import_name, const char *identity) {
    const weivel_standard_wire_engine_functions *api = weivel_standard_wire_driver_api();
    weivel_standard_wire_engine *engine = weivel_standard_wire_driver_engine(exporter->driver);
    const char *capabilities[1];
    weivel_standard_host_export planned;
    weivel_standard_wire_engine_provider described;
    uint64_t export_id = 0;
    uint64_t provider_id = 0;
    capabilities[0] = capability;
    CHECK(api->contract(engine, capability, wire_probe_description(), NULL) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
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
    described.definition = provider;
    CHECK(api->provide(engine, export_id, &described, &provider_id) == WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    CHECK(weivel_standard_wire_driver_listen(exporter->driver, export_id, endpoint, TEST_SECRET, 32, NULL) ==
          WEIVEL_STANDARD_WIRE_ENGINE_DONE);
    return provider_id;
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

/**
 * An export is told each connection it accepted, with the export it serves, and ends it at once: the importer's
 * connection ends, and the withdrawn provider is idle without waiting for its importer.
 */
static void check_an_export_ends_a_connection_it_accepted(void) {
    host exporter;
    host importer;
    probe provider;
    char endpoint[512];
    uint64_t provider_id;
    uint64_t connection = 0;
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
    ending = weivel_standard_wire_driver_end(exporter.driver, read_seen(&exporter, &exporter.accepted));
    CHECK(ending == WEIVEL_STANDARD_WIRE_ENGINE_DONE || ending == WEIVEL_STANDARD_WIRE_ENGINE_ENDED);
    CHECK(await_seen(&importer, &importer.withdrawn));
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

int main(void) {
    if (!endpoints_begin()) {
        fprintf(stderr, "wire_driver_test: no directory for endpoints\n");
        return 1;
    }
    check_a_call_crosses_two_drivers_over_the_transport();
    check_an_export_ends_a_connection_it_accepted();
    check_a_wrong_secret_never_lists();
    check_connections_past_the_listeners_census_are_served();
    check_failed_handshakes_give_their_place_back();
    check_long_names_reach_the_host_whole();
    endpoints_end();
    return check_summary("wire_driver_test");
}
