/**
 * Drives one bus from many threads at once, for a run under a thread sanitizer: four publishers on their own topics, a
 * thread delivering until told to stop, a thread subscribing and releasing over and over, and a listener that releases
 * and subscribes again from inside its own `hear`. Every listener checks that each publisher's events arrive in order.
 */
#include "check.h"
#include "test_threads.h"
#include "weivel/event_bus.h"
#include "weivel/events.h"

#define PUBLISHERS 4
#define EVENTS_EACH 5000
#define RESUBSCRIBE_EVERY 50

static const char *const TOPICS[PUBLISHERS] = {"t.a", "t.b", "t.c", "t.d"};
static const char *const PUBLISHER_NAMES[PUBLISHERS] = {"p0", "p1", "p2", "p3"};

typedef struct listener_state {
    double last[PUBLISHERS];
    int heard;
    int out_of_order;
    weivel_standard_event_subscription *subscription;
} listener_state;

typedef struct stress_run {
    weivel_standard_event_bus *bus;
    const weivel_standard_events *publishers[PUBLISHERS];
    const weivel_standard_events *steady;
    const weivel_standard_events *churning;
    const weivel_standard_events *resubscribing;
    listener_state steady_state;
    listener_state resubscribing_state;
    guarded_flag stop;
    int churn_failures;
} stress_run;

static stress_run run;

static void note(listener_state *state, const weivel_standard_event *event) {
    int publisher = event->publisher[1] - '0';
    if (publisher < 0 || publisher >= PUBLISHERS || event->payload.number <= state->last[publisher]) {
        state->out_of_order++;
        return;
    }
    state->last[publisher] = event->payload.number;
    state->heard++;
}

static weivel_status hear_steadily(void *context, const weivel_standard_event *event) {
    note(context, event);
    return WEIVEL_STATUS_OK;
}

static weivel_status hear_nothing(void *context, const weivel_standard_event *event) {
    (void)context;
    (void)event;
    return WEIVEL_STATUS_OK;
}

static weivel_status hear_and_resubscribe(void *context, const weivel_standard_event *event);

static weivel_standard_event_listener listener_of(void *context,
                                                  weivel_status (*hear)(void *, const weivel_standard_event *)) {
    weivel_standard_event_listener listener = WEIVEL_INIT(weivel_standard_event_listener);
    listener.context = context;
    listener.hear = hear;
    return listener;
}

/** Releases its own subscription from inside `hear` and subscribes afresh, which starts its order over. */
static weivel_status hear_and_resubscribe(void *context, const weivel_standard_event *event) {
    listener_state *state = context;
    note(state, event);
    if (state->heard % RESUBSCRIBE_EVERY == 0) {
        weivel_standard_event_listener listener = listener_of(state, hear_and_resubscribe);
        size_t at;
        run.resubscribing->release_subscription(run.resubscribing->context, state->subscription);
        if (run.resubscribing->subscribe(run.resubscribing->context, "t.a", &listener, &state->subscription, NULL) !=
            WEIVEL_STATUS_OK) {
            state->subscription = NULL;
        }
        for (at = 0; at < PUBLISHERS; at++) {
            state->last[at] = 0;
        }
    }
    return WEIVEL_STATUS_OK;
}

static void publish_all(void *argument) {
    size_t publisher = (size_t)argument;
    const weivel_standard_events *events = run.publishers[publisher];
    int at;
    for (at = 1; at <= EVENTS_EACH; at++) {
        weivel_standard_value value;
        memset(&value, 0, sizeof value);
        value.kind = WEIVEL_STANDARD_VALUE_NUMBER;
        value.number = at;
        events->publish(events->context, TOPICS[publisher], &value, NULL);
    }
}

static void deliver_until_stopped(void *argument) {
    (void)argument;
    while (!flag_read(&run.stop)) {
        weivel_standard_event_bus_deliver(run.bus);
    }
    weivel_standard_event_bus_deliver(run.bus);
}

static void churn_until_stopped(void *argument) {
    (void)argument;
    while (!flag_read(&run.stop)) {
        weivel_standard_event_listener listener = listener_of(NULL, hear_nothing);
        weivel_standard_event_subscription *subscription = NULL;
        if (run.churning->subscribe(run.churning->context, "t.b", &listener, &subscription, NULL) == WEIVEL_STATUS_OK) {
            run.churning->release_subscription(run.churning->context, subscription);
        } else {
            run.churn_failures++;
        }
    }
}

static const weivel_standard_events *open_plugin(const char *name, const char *const *publishes,
                                                 uint32_t publish_count, const char *const *subscribes,
                                                 uint32_t subscribe_count) {
    weivel_event_declarations declarations;
    const weivel_standard_events *events = NULL;
    declarations.publishes.items = publishes;
    declarations.publishes.count = publish_count;
    declarations.subscribes.items = subscribes;
    declarations.subscribes.count = subscribe_count;
    CHECK(weivel_standard_event_bus_open(run.bus, name, &declarations, &events) == WEIVEL_STATUS_OK);
    return events;
}

static void open_everyone(void) {
    weivel_standard_event_listener steady = listener_of(&run.steady_state, hear_steadily);
    weivel_standard_event_listener resubscribing = listener_of(&run.resubscribing_state, hear_and_resubscribe);
    weivel_standard_event_subscription *subscription = NULL;
    size_t at;
    for (at = 0; at < PUBLISHERS; at++) {
        run.publishers[at] = open_plugin(PUBLISHER_NAMES[at], &TOPICS[at], 1, NULL, 0);
    }
    run.steady = open_plugin("steady", NULL, 0, TOPICS, PUBLISHERS);
    run.churning = open_plugin("churning", NULL, 0, TOPICS, PUBLISHERS);
    run.resubscribing = open_plugin("resubscribing", NULL, 0, TOPICS, PUBLISHERS);
    for (at = 0; at < PUBLISHERS; at++) {
        CHECK(run.steady->subscribe(run.steady->context, TOPICS[at], &steady, &subscription, NULL) ==
              WEIVEL_STATUS_OK);
    }
    CHECK(run.resubscribing->subscribe(run.resubscribing->context, "t.a", &resubscribing,
                                       &run.resubscribing_state.subscription, NULL) == WEIVEL_STATUS_OK);
}

int main(void) {
    started_thread publishers[PUBLISHERS];
    started_thread deliverer;
    started_thread churner;
    size_t at;
    memset(&run, 0, sizeof run);
    flag_initialise(&run.stop);
    CHECK(weivel_standard_event_bus_create(NULL, &run.bus) == WEIVEL_STATUS_OK);
    open_everyone();
    CHECK(thread_start(&deliverer, deliver_until_stopped, NULL));
    CHECK(thread_start(&churner, churn_until_stopped, NULL));
    for (at = 0; at < PUBLISHERS; at++) {
        CHECK(thread_start(&publishers[at], publish_all, (void *)at));
    }
    for (at = 0; at < PUBLISHERS; at++) {
        thread_join(&publishers[at]);
        CHECK(weivel_standard_event_bus_close(run.bus, run.publishers[at]) == WEIVEL_STATUS_OK);
    }
    flag_set(&run.stop);
    thread_join(&churner);
    thread_join(&deliverer);
    CHECK(weivel_standard_event_bus_close(run.bus, run.steady) == WEIVEL_STATUS_OK);
    CHECK(weivel_standard_event_bus_close(run.bus, run.churning) == WEIVEL_STATUS_OK);
    CHECK(weivel_standard_event_bus_close(run.bus, run.resubscribing) == WEIVEL_STATUS_OK);
    CHECK(run.steady_state.out_of_order == 0);
    CHECK(run.resubscribing_state.out_of_order == 0);
    CHECK(run.steady_state.heard > 0);
    CHECK(run.churn_failures == 0);
    printf("steady heard %d, resubscribing heard %d\n", run.steady_state.heard, run.resubscribing_state.heard);
    weivel_standard_event_bus_destroy(run.bus);
    flag_destroy(&run.stop);
    return check_summary("event_bus_stress_test");
}
