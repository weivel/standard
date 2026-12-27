/**
 * @file
 * The default transport: frames crossing whole and in order, a wrong secret and another version refused, the other
 * side's close read as the end of the stream, interrupts, many writers on one connection, and what keeps another user
 * out, as far as one machine can show it.
 */

#include "test_threads.h"

#include "case_deadline.h"
#include "check.h"
#include "wire/endpoints.h"
#include "wire/filled_listener.h"
#include "wire_endpoint_internal.h"

#include "weivel/wire.h"
#include "weivel/wire_endpoint.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if defined(_WIN32)
#include <aclapi.h>
#include <process.h>
#else
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#define CASE_DEADLINE 30000u
#define RUN_CASE(body) run_case(#body, body, CASE_DEADLINE)
#define WRITERS 4
#define FRAMES_PER_WRITER 40
/** Past what one send moves at once, so frames written without the connection's lock would interleave. */
#define LARGEST_WRITTEN_FRAME ((size_t)512 * 1024)
#define LARGE_PAYLOAD ((size_t)1024 * 1024)

static weivel_standard_wire_session SESSION;
static weivel_standard_wire_session WRONG_SESSION;

/** A frame of `kind` carrying `length` bytes, each the low byte of `seed` plus its index. */
static void build_frame(weivel_standard_wire_buffer *buffer, uint64_t call, size_t length, unsigned seed) {
    weivel_standard_wire_header header;
    size_t at;
    memset(&header, 0, sizeof header);
    header.size = (uint32_t)sizeof header;
    header.kind = WEIVEL_STANDARD_WIRE_CALL;
    header.call = call;
    buffer->length = 0;
    CHECK(weivel_standard_wire_frame_begin(buffer, &header) == WEIVEL_STATUS_OK);
    if (buffer->capacity < buffer->length + length) {
        uint8_t *grown = realloc(buffer->bytes, buffer->length + length);
        if (grown == NULL) {
            fprintf(stderr, "build_frame: out of memory\n");
            exit(2);
        }
        buffer->bytes = grown;
        buffer->capacity = buffer->length + length;
    }
    for (at = 0; at < length; at++) {
        buffer->bytes[buffer->length + at] = (uint8_t)(seed + at);
    }
    buffer->length += length;
    CHECK(weivel_standard_wire_frame_end(buffer, 0, NULL) == WEIVEL_STATUS_OK);
}

/** 1 when the frame holds what build_frame made for `seed`, its call id answered. */
static int frame_holds(const weivel_standard_wire_buffer *frame, unsigned seed, uint64_t *call) {
    weivel_standard_wire_header header;
    const uint8_t *payload = NULL;
    size_t length = 0;
    size_t at;
    memset(&header, 0, sizeof header);
    header.size = (uint32_t)sizeof header;
    if (weivel_standard_wire_frame_parse(frame->bytes, frame->length, &header, &payload, &length) !=
        WEIVEL_STATUS_OK) {
        return 0;
    }
    for (at = 0; at < length; at++) {
        if (payload[at] != (uint8_t)(seed + at)) {
            return 0;
        }
    }
    *call = header.call;
    return 1;
}

typedef struct echo_server {
    weivel_standard_wire_listener *listener;
    weivel_standard_wire_session session;
    weivel_standard_wire_outcome accepted;
    weivel_standard_wire_outcome last_read;
    size_t frames_echoed;
    weivel_standard_wire_connection *connection;
    guarded_flag connected;
} echo_server;

/** Accepts one connection and writes back every frame it reads until the stream ends. */
static void serve_echo(void *argument) {
    echo_server *server = argument;
    weivel_standard_wire_buffer frame = empty_buffer();
    server->accepted = weivel_standard_wire_accept(server->listener, &server->connection, NULL);
    if (server->accepted == WEIVEL_STANDARD_WIRE_DONE) {
        server->accepted = weivel_standard_wire_handshake(server->connection, &server->session, NULL);
    }
    if (server->accepted != WEIVEL_STANDARD_WIRE_DONE) {
        weivel_standard_wire_connection_close(server->connection);
        server->connection = NULL;
    }
    flag_set(&server->connected);
    if (server->accepted != WEIVEL_STANDARD_WIRE_DONE) {
        return;
    }
    for (;;) {
        server->last_read = weivel_standard_wire_read_frame(server->connection, NULL, &frame);
        if (server->last_read != WEIVEL_STANDARD_WIRE_DONE ||
            weivel_standard_wire_write_frame(server->connection, frame.bytes, frame.length) !=
                WEIVEL_STANDARD_WIRE_DONE) {
            break;
        }
        server->frames_echoed++;
    }
    weivel_standard_wire_buffer_release(&frame);
}

static void start_echo(echo_server *server, const char *endpoint, started_thread *thread) {
    memset(server, 0, sizeof *server);
    flag_initialise(&server->connected);
    server->listener = listen_at(endpoint);
    server->session = SESSION;
    CHECK(thread_start(thread, serve_echo, server));
}

static void stop_echo(echo_server *server, started_thread *thread) {
    thread_join(thread);
    weivel_standard_wire_connection_close(server->connection);
    weivel_standard_wire_listener_close(server->listener);
    flag_destroy(&server->connected);
}

static void echo_round_trip(weivel_standard_wire_connection *connection, size_t length, unsigned seed,
                            uint64_t call) {
    weivel_standard_wire_buffer sent = empty_buffer();
    weivel_standard_wire_buffer received = empty_buffer();
    uint64_t call_back = 0;
    build_frame(&sent, call, length, seed);
    CHECK(weivel_standard_wire_write_frame(connection, sent.bytes, sent.length) == WEIVEL_STANDARD_WIRE_DONE);
    CHECK(weivel_standard_wire_read_frame(connection, NULL, &received) == WEIVEL_STANDARD_WIRE_DONE);
    CHECK(received.length == sent.length && frame_holds(&received, seed, &call_back) && call_back == call);
    free(sent.bytes);
    weivel_standard_wire_buffer_release(&received);
}

static void frames_cross_whole_and_the_close_ends_the_stream(void) {
    char endpoint[600];
    echo_server server;
    started_thread thread;
    weivel_standard_wire_connection *connection = NULL;
    fresh_endpoint(endpoint, sizeof endpoint);
    start_echo(&server, endpoint, &thread);
    CHECK(weivel_standard_wire_connect(endpoint, &SESSION, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_DONE);
    echo_round_trip(connection, 64, 7, 1);
    echo_round_trip(connection, 0, 0, 2);
    echo_round_trip(connection, LARGE_PAYLOAD, 3, 3);
    echo_round_trip(connection, 64, 9, UINT64_MAX);
    weivel_standard_wire_connection_close(connection);
    stop_echo(&server, &thread);
    CHECK(server.accepted == WEIVEL_STANDARD_WIRE_DONE);
    CHECK(server.frames_echoed == 4);
    CHECK(server.last_read == WEIVEL_STANDARD_WIRE_END_OF_STREAM);
}

static void a_wrong_secret_or_version_is_refused_on_both_sides(void) {
    char endpoint[600];
    echo_server server;
    started_thread thread;
    weivel_standard_wire_connection *connection = NULL;
    weivel_standard_refusal refusal;
    memset(&refusal, 0, sizeof refusal);
    refusal.size = (uint32_t)sizeof refusal;
    fresh_endpoint(endpoint, sizeof endpoint);
    start_echo(&server, endpoint, &thread);
    CHECK(weivel_standard_wire_connect(endpoint, &WRONG_SESSION, &connection, &refusal) ==
          WEIVEL_STANDARD_WIRE_NOT_TRUSTED);
    CHECK(connection == NULL && refusal.detail != NULL);
    weivel_standard_refusal_release(&refusal);
    stop_echo(&server, &thread);
    CHECK(server.accepted == WEIVEL_STANDARD_WIRE_BROKEN && server.connection == NULL);
    fresh_endpoint(endpoint, sizeof endpoint);
    start_echo(&server, endpoint, &thread);
    CHECK(weivel_standard_wire_connect_speaking(endpoint, WEIVEL_STANDARD_WIRE_VERSION + 1, &SESSION,
                                                &connection, &refusal) == WEIVEL_STANDARD_WIRE_NOT_TRUSTED);
    CHECK(refusal.detail != NULL && strstr(refusal.detail, "version") != NULL);
    weivel_standard_refusal_release(&refusal);
    stop_echo(&server, &thread);
    CHECK(server.accepted == WEIVEL_STANDARD_WIRE_NOT_TRUSTED);
    fresh_endpoint(endpoint, sizeof endpoint);
    start_echo(&server, endpoint, &thread);
    {
        weivel_standard_wire_session short_session = session_of(TEST_SECRET, 31, 0);
        CHECK(weivel_standard_wire_connect(endpoint, &short_session, &connection, NULL) ==
              WEIVEL_STANDARD_WIRE_MALFORMED);
    }
    weivel_standard_wire_listener_interrupt(server.listener);
    stop_echo(&server, &thread);
    CHECK(server.accepted == WEIVEL_STANDARD_WIRE_END_OF_STREAM);
}

static void an_interrupt_ends_a_blocked_accept_and_a_blocked_read(void) {
    char endpoint[600];
    echo_server server;
    started_thread thread;
    weivel_standard_wire_connection *connection = NULL;
    weivel_standard_wire_buffer frame = empty_buffer();
    fresh_endpoint(endpoint, sizeof endpoint);
    start_echo(&server, endpoint, &thread);
    sleep_milliseconds(50);
    weivel_standard_wire_listener_interrupt(server.listener);
    CHECK(wait_for(&server.connected));
    stop_echo(&server, &thread);
    CHECK(server.accepted == WEIVEL_STANDARD_WIRE_END_OF_STREAM);
    fresh_endpoint(endpoint, sizeof endpoint);
    start_echo(&server, endpoint, &thread);
    CHECK(weivel_standard_wire_connect(endpoint, &SESSION, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_DONE);
    CHECK(wait_for(&server.connected));
    sleep_milliseconds(50);
    weivel_standard_wire_interrupt(server.connection);
    thread_join(&thread);
    CHECK(server.last_read == WEIVEL_STANDARD_WIRE_END_OF_STREAM);
    CHECK(weivel_standard_wire_read_frame(server.connection, NULL, &frame) == WEIVEL_STANDARD_WIRE_END_OF_STREAM);
    weivel_standard_wire_connection_close(connection);
    weivel_standard_wire_connection_close(server.connection);
    weivel_standard_wire_listener_close(server.listener);
    flag_destroy(&server.connected);
    weivel_standard_wire_buffer_release(&frame);
}

/** More than any system's transport buffers. */
#define PAST_ANY_BUFFER ((size_t)8 * 1024 * 1024)

/** Accepts one connection and then reads nothing. */
static void accept_and_read_nothing(void *argument) {
    echo_server *server = argument;
    server->accepted = weivel_standard_wire_accept(server->listener, &server->connection, NULL);
    if (server->accepted == WEIVEL_STANDARD_WIRE_DONE) {
        server->accepted = weivel_standard_wire_handshake(server->connection, &server->session, NULL);
    }
    flag_set(&server->connected);
}

/** One send on a thread of its own, so a test can tell one that sleeps from one that returned. */
typedef struct lone_send {
    weivel_standard_wire_connection *connection;
    int whole;
    size_t moved;
    weivel_standard_wire_outcome outcome;
    guarded_flag returned;
} lone_send;

static void send_alone(void *argument) {
    lone_send *self = argument;
    uint8_t *bytes = calloc(1, PAST_ANY_BUFFER);
    CHECK(bytes != NULL);
    if (bytes != NULL && self->whole) {
        self->outcome = weivel_standard_wire_send(self->connection, bytes, PAST_ANY_BUFFER);
    } else if (bytes != NULL) {
        self->moved = weivel_standard_wire_try_send(self->connection, bytes, PAST_ANY_BUFFER);
    }
    free(bytes);
    flag_set(&self->returned);
}

static void start_send_to_a_side_that_reads_nothing(lone_send *sending, echo_server *server, started_thread *accepting,
                                                    started_thread *thread, int whole) {
    char endpoint[600];
    memset(sending, 0, sizeof *sending);
    memset(server, 0, sizeof *server);
    flag_initialise(&sending->returned);
    flag_initialise(&server->connected);
    sending->whole = whole;
    fresh_endpoint(endpoint, sizeof endpoint);
    server->listener = listen_at(endpoint);
    server->session = SESSION;
    CHECK(thread_start(accepting, accept_and_read_nothing, server));
    CHECK(weivel_standard_wire_connect(endpoint, &SESSION, &sending->connection, NULL) == WEIVEL_STANDARD_WIRE_DONE);
    CHECK(wait_for(&server->connected));
    CHECK(thread_start(thread, send_alone, sending));
}

static void finish_send(lone_send *sending, echo_server *server, started_thread *accepting, started_thread *thread) {
    weivel_standard_wire_interrupt(sending->connection);
    thread_join(thread);
    weivel_standard_wire_connection_close(sending->connection);
    flag_destroy(&sending->returned);
    stop_echo(server, accepting);
}

static void a_send_of_what_fits_never_waits_for_the_other_side_to_read(void) {
    lone_send sending;
    echo_server server;
    started_thread accepting;
    started_thread thread;
    start_send_to_a_side_that_reads_nothing(&sending, &server, &accepting, &thread, 0);
    CHECK(wait_for(&sending.returned));
    finish_send(&sending, &server, &accepting, &thread);
    CHECK(sending.moved > 0 && sending.moved < PAST_ANY_BUFFER);
}

static void an_interrupt_ends_a_send_that_waits_for_room(void) {
    lone_send sending;
    echo_server server;
    started_thread accepting;
    started_thread thread;
    start_send_to_a_side_that_reads_nothing(&sending, &server, &accepting, &thread, 1);
    sleep_milliseconds(100);
    CHECK(!flag_read(&sending.returned));
    finish_send(&sending, &server, &accepting, &thread);
    CHECK(sending.outcome == WEIVEL_STANDARD_WIRE_END_OF_STREAM);
}

/** A close made on a thread of its own after a pause, so a test can tell an interrupt's effect from the close's. */
typedef struct late_closer {
    weivel_standard_wire_connection *connection;
    unsigned milliseconds;
} late_closer;

static void close_late(void *argument) {
    late_closer *closer = argument;
    sleep_milliseconds(closer->milliseconds);
    weivel_standard_wire_connection_close(closer->connection);
}

/** How long the accepted side holds its close back, and the bound well under it the other side hears the end in. */
#define CLOSE_HELD_MILLISECONDS 3000u
#define HEARD_MILLISECONDS 1500u

/**
 * An interrupt of an accepted connection ends it for the other side as a POSIX shutdown does, before its close: the
 * other side reads the frame written before the interrupt whole, then the end of the stream.
 */
static void an_interrupt_ends_an_accepted_connection_for_the_other_side(void) {
    char endpoint[600];
    echo_server server;
    started_thread thread;
    started_thread closing;
    late_closer closer;
    weivel_standard_wire_connection *connection = NULL;
    weivel_standard_wire_buffer sent = empty_buffer();
    weivel_standard_wire_buffer frame = empty_buffer();
    unsigned long long began;
    uint64_t call = 0;
    fresh_endpoint(endpoint, sizeof endpoint);
    start_echo(&server, endpoint, &thread);
    CHECK(weivel_standard_wire_connect(endpoint, &SESSION, &connection, NULL) == WEIVEL_STANDARD_WIRE_DONE);
    CHECK(wait_for(&server.connected));
    sleep_milliseconds(50);
    build_frame(&sent, 5, 30000, 11);
    CHECK(weivel_standard_wire_write_frame(server.connection, sent.bytes, sent.length) == WEIVEL_STANDARD_WIRE_DONE);
    free(sent.bytes);
    began = milliseconds_now();
    weivel_standard_wire_interrupt(server.connection);
    thread_join(&thread);
    closer.connection = server.connection;
    closer.milliseconds = CLOSE_HELD_MILLISECONDS;
    CHECK(thread_start(&closing, close_late, &closer));
    CHECK(weivel_standard_wire_read_frame(connection, NULL, &frame) == WEIVEL_STANDARD_WIRE_DONE &&
          frame_holds(&frame, 11, &call) && call == 5);
    weivel_standard_wire_buffer_release(&frame);
    frame = empty_buffer();
    CHECK(weivel_standard_wire_read_frame(connection, NULL, &frame) == WEIVEL_STANDARD_WIRE_END_OF_STREAM);
    CHECK(milliseconds_now() - began < HEARD_MILLISECONDS);
    thread_join(&closing);
    weivel_standard_wire_connection_close(connection);
    weivel_standard_wire_listener_close(server.listener);
    flag_destroy(&server.connected);
    weivel_standard_wire_buffer_release(&frame);
}

/**
 * An interrupted accepted connection whose listener closes before or after it still hands the other side what was
 * written and then the end, whichever of its interrupt's disconnect and its close comes first.
 */
static void a_listener_closing_under_an_interrupted_connection_still_ends_it_whole(void) {
    char endpoint[600];
    echo_server server;
    started_thread thread;
    weivel_standard_wire_connection *connection = NULL;
    weivel_standard_wire_buffer sent;
    weivel_standard_wire_buffer frame = empty_buffer();
    int round;
    for (round = 0; round < 20; round++) {
        fresh_endpoint(endpoint, sizeof endpoint);
        start_echo(&server, endpoint, &thread);
        CHECK(weivel_standard_wire_connect(endpoint, &SESSION, &connection, NULL) == WEIVEL_STANDARD_WIRE_DONE);
        CHECK(wait_for(&server.connected));
        sent = empty_buffer();
        build_frame(&sent, 9, 1000, 3);
        CHECK(weivel_standard_wire_write_frame(server.connection, sent.bytes, sent.length) ==
              WEIVEL_STANDARD_WIRE_DONE);
        free(sent.bytes);
        weivel_standard_wire_interrupt(server.connection);
        thread_join(&thread);
        if (round % 2 == 0) {
            weivel_standard_wire_listener_close(server.listener);
            weivel_standard_wire_connection_close(server.connection);
        } else {
            weivel_standard_wire_connection_close(server.connection);
            weivel_standard_wire_listener_close(server.listener);
        }
        CHECK(weivel_standard_wire_read_frame(connection, NULL, &frame) == WEIVEL_STANDARD_WIRE_DONE);
        weivel_standard_wire_buffer_release(&frame);
        frame = empty_buffer();
        CHECK(weivel_standard_wire_read_frame(connection, NULL, &frame) == WEIVEL_STANDARD_WIRE_END_OF_STREAM);
        weivel_standard_wire_connection_close(connection);
        flag_destroy(&server.connected);
    }
    weivel_standard_wire_buffer_release(&frame);
}

static uint64_t call_of(const weivel_standard_wire_buffer *frame) {
    weivel_standard_wire_header header;
    const uint8_t *payload = NULL;
    size_t length = 0;
    memset(&header, 0, sizeof header);
    header.size = (uint32_t)sizeof header;
    if (weivel_standard_wire_frame_parse(frame->bytes, frame->length, &header, &payload, &length) !=
        WEIVEL_STATUS_OK) {
        return 0;
    }
    return header.call;
}

typedef struct writer {
    weivel_standard_wire_connection *connection;
    unsigned identity;
    int failures;
} writer;

static void write_many(void *argument) {
    writer *self = argument;
    weivel_standard_wire_buffer frame = empty_buffer();
    unsigned at;
    for (at = 0; at < FRAMES_PER_WRITER; at++) {
        size_t length = 1 + (size_t)((self->identity * 7919u + at * 104729u) % LARGEST_WRITTEN_FRAME);
        build_frame(&frame, ((uint64_t)self->identity << 32) | at, length, self->identity * 31u + at);
        if (weivel_standard_wire_write_frame(self->connection, frame.bytes, frame.length) !=
            WEIVEL_STANDARD_WIRE_DONE) {
            self->failures++;
        }
    }
    free(frame.bytes);
}

static void many_writers_never_interleave_their_frames(void) {
    char endpoint[600];
    echo_server server;
    started_thread thread;
    started_thread threads[WRITERS];
    writer writers[WRITERS];
    weivel_standard_wire_connection *connection = NULL;
    weivel_standard_wire_buffer frame = empty_buffer();
    unsigned next[WRITERS] = {0};
    unsigned received;
    int intact = 1;
    unsigned at;
    fresh_endpoint(endpoint, sizeof endpoint);
    start_echo(&server, endpoint, &thread);
    CHECK(weivel_standard_wire_connect(endpoint, &SESSION, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_DONE);
    for (at = 0; at < WRITERS; at++) {
        writers[at].connection = connection;
        writers[at].identity = at + 1;
        writers[at].failures = 0;
        CHECK(thread_start(&threads[at], write_many, &writers[at]));
    }
    for (received = 0; received < WRITERS * FRAMES_PER_WRITER && intact; received++) {
        uint64_t call = 0;
        unsigned identity;
        unsigned sequence;
        if (weivel_standard_wire_read_frame(connection, NULL, &frame) != WEIVEL_STANDARD_WIRE_DONE) {
            intact = 0;
            break;
        }
        call = call_of(&frame);
        identity = (unsigned)(call >> 32);
        sequence = (unsigned)(call & 0xFFFFFFFFu);
        if (identity < 1 || identity > WRITERS || sequence != next[identity - 1] ||
            !frame_holds(&frame, identity * 31u + sequence, &call)) {
            intact = 0;
            break;
        }
        next[identity - 1]++;
    }
    for (at = 0; at < WRITERS; at++) {
        thread_join(&threads[at]);
        CHECK(writers[at].failures == 0);
    }
    CHECK(intact && received == WRITERS * FRAMES_PER_WRITER);
    weivel_standard_wire_connection_close(connection);
    stop_echo(&server, &thread);
    weivel_standard_wire_buffer_release(&frame);
}

/** Stands between a connect and a listener, and leaves in place of passing on what would be answered by the welcome. */
typedef struct leaving_relay {
    weivel_standard_wire_listener *front;
    const char *behind;
} leaving_relay;

static int pass_on(weivel_standard_wire_connection *from, weivel_standard_wire_connection *to) {
    uint8_t bytes[1024];
    size_t received = 0;
    return weivel_standard_wire_receive_some(from, bytes, sizeof bytes, &received) == WEIVEL_STANDARD_WIRE_DONE &&
           (to == NULL || weivel_standard_wire_send(to, bytes, received) == WEIVEL_STANDARD_WIRE_DONE);
}

static void relay_until_the_welcome(void *argument) {
    leaving_relay *relay = argument;
    weivel_standard_wire_connection *front = NULL;
    weivel_standard_wire_connection *behind = NULL;
    CHECK(weivel_standard_wire_accept(relay->front, &front, NULL) == WEIVEL_STANDARD_WIRE_DONE);
    CHECK(weivel_standard_wire_connect_unproven(relay->behind, 0, NULL, &behind, NULL) == WEIVEL_STANDARD_WIRE_DONE);
    CHECK(pass_on(front, behind) && pass_on(behind, front) && pass_on(front, NULL));
    weivel_standard_wire_connection_close(front);
    weivel_standard_wire_connection_close(behind);
}

/** It proved the secret before it left, so nothing speaks against trusting it. */
static void a_listener_that_leaves_before_its_welcome_is_broken(void) {
    char endpoint[600];
    char behind[600];
    echo_server server;
    leaving_relay relay;
    started_thread serving;
    started_thread relaying;
    weivel_standard_wire_connection *connection = NULL;
    fresh_endpoint(endpoint, sizeof endpoint);
    fresh_endpoint(behind, sizeof behind);
    start_echo(&server, behind, &serving);
    relay.front = listen_at(endpoint);
    relay.behind = behind;
    CHECK(thread_start(&relaying, relay_until_the_welcome, &relay));
    CHECK(weivel_standard_wire_connect(endpoint, &SESSION, &connection, NULL) == WEIVEL_STANDARD_WIRE_BROKEN);
    CHECK(connection == NULL);
    thread_join(&relaying);
    weivel_standard_wire_listener_close(relay.front);
    stop_echo(&server, &serving);
}

static void a_frame_past_the_readers_limit_is_refused(void) {
    char endpoint[600];
    echo_server server;
    started_thread thread;
    weivel_standard_wire_connection *connection = NULL;
    weivel_standard_wire_buffer sent = empty_buffer();
    weivel_standard_wire_buffer frame = empty_buffer();
    weivel_standard_wire_limits limits;
    memset(&limits, 0, sizeof limits);
    limits.size = (uint32_t)sizeof limits;
    limits.frame_bytes = 100;
    fresh_endpoint(endpoint, sizeof endpoint);
    start_echo(&server, endpoint, &thread);
    CHECK(weivel_standard_wire_connect(endpoint, &SESSION, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_DONE);
    build_frame(&sent, 1, 1000, 1);
    CHECK(weivel_standard_wire_write_frame(connection, sent.bytes, sent.length) == WEIVEL_STANDARD_WIRE_DONE);
    CHECK(weivel_standard_wire_read_frame(connection, &limits, &frame) == WEIVEL_STANDARD_WIRE_MALFORMED);
    CHECK(frame.capacity < 1000);
    CHECK(weivel_standard_wire_write_frame(connection, sent.bytes, sent.length - 1) == WEIVEL_STANDARD_WIRE_MALFORMED);
    weivel_standard_wire_connection_close(connection);
    stop_echo(&server, &thread);
    free(sent.bytes);
    weivel_standard_wire_buffer_release(&frame);
}

static void malformed_calls_are_refused(void) {
    weivel_standard_wire_listener *listener = NULL;
    weivel_standard_wire_connection *connection = NULL;
    weivel_standard_wire_buffer frame = empty_buffer();
    char long_endpoint[2048];
    memset(long_endpoint, 'x', sizeof long_endpoint - 1);
    long_endpoint[sizeof long_endpoint - 1] = '\0';
    CHECK(weivel_standard_wire_listen(NULL, &listener, NULL) == WEIVEL_STANDARD_WIRE_MALFORMED);
    CHECK(weivel_standard_wire_listen(long_endpoint, &listener, NULL) == WEIVEL_STANDARD_WIRE_MALFORMED);
    CHECK(weivel_standard_wire_connect(long_endpoint, &SESSION, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_MALFORMED);
    CHECK(weivel_standard_wire_connect("x", NULL, &connection, NULL) == WEIVEL_STANDARD_WIRE_MALFORMED);
    CHECK(weivel_standard_wire_accept(NULL, &connection, NULL) == WEIVEL_STANDARD_WIRE_MALFORMED);
    CHECK(weivel_standard_wire_handshake(NULL, &SESSION, NULL) == WEIVEL_STANDARD_WIRE_MALFORMED);
    weivel_standard_wire_connection_retain(NULL);
    weivel_standard_wire_listener_retain(NULL);
    CHECK(weivel_standard_wire_read_frame(NULL, NULL, &frame) == WEIVEL_STANDARD_WIRE_MALFORMED);
    CHECK(weivel_standard_wire_write_frame(NULL, frame.bytes, 0) == WEIVEL_STANDARD_WIRE_MALFORMED);
    CHECK(listener == NULL && connection == NULL);
    weivel_standard_wire_interrupt(NULL);
    weivel_standard_wire_listener_interrupt(NULL);
    weivel_standard_wire_connection_close(NULL);
    weivel_standard_wire_listener_close(NULL);
}

static void something_already_at_the_endpoint_is_refused(void) {
    char endpoint[600];
    weivel_standard_wire_listener *first;
    weivel_standard_wire_listener *second = NULL;
    fresh_endpoint(endpoint, sizeof endpoint);
    first = listen_at(endpoint);
    CHECK(weivel_standard_wire_listen(endpoint, &second, NULL) == WEIVEL_STANDARD_WIRE_NO_ENDPOINT);
    CHECK(second == NULL);
    weivel_standard_wire_listener_close(first);
}

#if defined(_WIN32)

static void only_a_local_pipe_name_is_an_endpoint(void) {
    weivel_standard_wire_connection *connection = NULL;
    weivel_standard_wire_listener *listener = NULL;
    CHECK(weivel_standard_wire_connect("\\\\server\\pipe\\weivel", &SESSION, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_MALFORMED);
    CHECK(weivel_standard_wire_listen("C:\\weivel", &listener, NULL) == WEIVEL_STANDARD_WIRE_MALFORMED);
    CHECK(weivel_standard_wire_listen("\\\\.\\pipe\\a\\b", &listener, NULL) == WEIVEL_STANDARD_WIRE_MALFORMED);
    CHECK(weivel_standard_wire_connect("\\\\.\\pipe\\weivel-nothing-listens-here", &SESSION,
                                       &connection, NULL) == WEIVEL_STANDARD_WIRE_NO_ENDPOINT);
}

static PSID token_user(void) {
    static BYTE buffer[256];
    HANDLE token;
    DWORD needed = 0;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) {
        return NULL;
    }
    if (!GetTokenInformation(token, TokenUser, buffer, sizeof buffer, &needed)) {
        CloseHandle(token);
        return NULL;
    }
    CloseHandle(token);
    return ((TOKEN_USER *)buffer)->User.Sid;
}

/** An elevated process makes its pipes the administrators' unless told otherwise. */
static int give_to_this_user(HANDLE pipe) {
    HANDLE changing = ReOpenFile(pipe, WRITE_OWNER, FILE_SHARE_READ | FILE_SHARE_WRITE, 0);
    PSID user = token_user();
    int given = changing != INVALID_HANDLE_VALUE && user != NULL &&
                SetSecurityInfo(changing, SE_KERNEL_OBJECT, OWNER_SECURITY_INFORMATION, user, NULL, NULL, NULL) ==
                    ERROR_SUCCESS;
    if (changing != INVALID_HANDLE_VALUE) {
        CloseHandle(changing);
    }
    return given;
}

static void the_pipe_grants_its_user_alone(void) {
    char endpoint[600];
    wchar_t wide[600];
    weivel_standard_wire_listener *listener;
    PSID owner = NULL;
    PACL access = NULL;
    PSECURITY_DESCRIPTOR descriptor = NULL;
    ACCESS_ALLOWED_ACE *entry = NULL;
    PSID user = token_user();
    fresh_endpoint(endpoint, sizeof endpoint);
    listener = listen_at(endpoint);
    MultiByteToWideChar(CP_UTF8, 0, endpoint, -1, wide, 600);
    {
        HANDLE opened = CreateFileW(wide, READ_CONTROL, 0, NULL, OPEN_EXISTING, 0, NULL);
        DWORD looked = opened == INVALID_HANDLE_VALUE
                           ? GetLastError()
                           : GetSecurityInfo(opened, SE_KERNEL_OBJECT,
                                             OWNER_SECURITY_INFORMATION | DACL_SECURITY_INFORMATION, &owner, NULL,
                                             &access, NULL, &descriptor);
        if (looked != ERROR_SUCCESS) {
            fprintf(stderr, "the pipe's security: %lu\n", (unsigned long)looked);
        }
        CHECK(looked == ERROR_SUCCESS);
        if (opened != INVALID_HANDLE_VALUE) {
            CloseHandle(opened);
        }
    }
    CHECK(user != NULL && owner != NULL && EqualSid(owner, user));
    CHECK(access != NULL && access->AceCount == 2);
    CHECK(access != NULL && GetAce(access, 0, (void **)&entry) && entry->Header.AceType == ACCESS_ALLOWED_ACE_TYPE &&
          EqualSid((PSID)&entry->SidStart, user) && (entry->Mask & FILE_CREATE_PIPE_INSTANCE) == 0 &&
          (entry->Mask & (WRITE_DAC | WRITE_OWNER)) == 0);
    CHECK(access != NULL && GetAce(access, 1, (void **)&entry) && entry->Header.AceType == ACCESS_ALLOWED_ACE_TYPE &&
          (entry->Mask & (FILE_CREATE_PIPE_INSTANCE | WRITE_DAC | WRITE_OWNER)) == 0);
    if (descriptor != NULL) {
        LocalFree(descriptor);
    }
    weivel_standard_wire_listener_close(listener);
}

/** The same user stands no instance of its own beside the listener's, and cannot take back the right to. */
static void no_process_stands_an_instance_beside_the_listeners(void) {
    char endpoint[600];
    wchar_t wide[600];
    weivel_standard_wire_listener *listener;
    HANDLE squatter;
    HANDLE rewriter;
    fresh_endpoint(endpoint, sizeof endpoint);
    listener = listen_at(endpoint);
    MultiByteToWideChar(CP_UTF8, 0, endpoint, -1, wide, 600);
    squatter = CreateNamedPipeW(wide, PIPE_ACCESS_DUPLEX, PIPE_TYPE_BYTE | PIPE_READMODE_BYTE | PIPE_WAIT,
                                PIPE_UNLIMITED_INSTANCES, 4096, 4096, 0, NULL);
    CHECK(squatter == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED);
    if (squatter != INVALID_HANDLE_VALUE) {
        CloseHandle(squatter);
    }
    rewriter = CreateFileW(wide, GENERIC_READ | WRITE_DAC, 0, NULL, OPEN_EXISTING, 0, NULL);
    CHECK(rewriter == INVALID_HANDLE_VALUE && GetLastError() == ERROR_ACCESS_DENIED);
    if (rewriter != INVALID_HANDLE_VALUE) {
        CloseHandle(rewriter);
    }
    weivel_standard_wire_listener_close(listener);
}

/** Everyone may open it, and it is owned by a service's user on every Windows. */
static const char FOREIGN_PIPE[] = "\\\\.\\pipe\\eventlog";

static void another_users_pipe_is_not_trusted_and_ones_own_is_taken(void) {
    char endpoint[600];
    wchar_t wide[600];
    HANDLE own;
    weivel_standard_wire_listener *listener = NULL;
    weivel_standard_wire_connection *connection = NULL;
    CHECK(weivel_standard_wire_listen(FOREIGN_PIPE, &listener, NULL) == WEIVEL_STANDARD_WIRE_NOT_TRUSTED);
    CHECK(weivel_standard_wire_connect_unproven(FOREIGN_PIPE, 0, NULL, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_NOT_TRUSTED);
    fresh_endpoint(endpoint, sizeof endpoint);
    MultiByteToWideChar(CP_UTF8, 0, endpoint, -1, wide, 600);
    own = CreateNamedPipeW(wide, PIPE_ACCESS_INBOUND, PIPE_TYPE_BYTE | PIPE_WAIT, 2, 4096, 4096, 0, NULL);
    CHECK(own != INVALID_HANDLE_VALUE);
    if (give_to_this_user(own)) {
        CHECK(weivel_standard_wire_connect_unproven(endpoint, 0, NULL, &connection, NULL) ==
              WEIVEL_STANDARD_WIRE_NO_ENDPOINT);
    } else {
        CHECK(!"the pipe could not be made this user's");
    }
    CloseHandle(own);
}

/** What a closed listener leaves is an instance nobody listens at, which Windows calls busy as it does a full pipe. */
static void a_closed_listener_whose_connection_is_open_is_no_endpoint_at_once(void) {
    char endpoint[600];
    weivel_standard_wire_connection *dialled = NULL;
    weivel_standard_wire_connection *accepted = NULL;
    weivel_standard_wire_connection *connection = NULL;
    weivel_standard_wire_listener *listener;
    unsigned long long began;
    fresh_endpoint(endpoint, sizeof endpoint);
    listener = listen_at(endpoint);
    CHECK(weivel_standard_wire_connect_unproven(endpoint, 0, NULL, &dialled, NULL) == WEIVEL_STANDARD_WIRE_DONE);
    CHECK(weivel_standard_wire_accept(listener, &accepted, NULL) == WEIVEL_STANDARD_WIRE_DONE);
    weivel_standard_wire_listener_close(listener);
    began = milliseconds_now();
    CHECK(weivel_standard_wire_connect_unproven(endpoint, 0, NULL, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_NO_ENDPOINT);
    CHECK(milliseconds_now() - began < HEARD_MILLISECONDS);
    weivel_standard_wire_connection_close(accepted);
    weivel_standard_wire_connection_close(dialled);
}

#define SQUAT_TRIALS 100

typedef struct squatter {
    wchar_t name[128];
    volatile LONG going;
    volatile LONG done;
    volatile LONG won;
    HANDLE instance;
} squatter;

/** Spins making an instance of the name, as a process racing the listener's listen would. */
static void squat(void *argument) {
    squatter *racing = argument;
    while (!racing->going) {
    }
    while (!racing->done) {
        HANDLE made = CreateNamedPipeW(racing->name, PIPE_ACCESS_DUPLEX | FILE_FLAG_OVERLAPPED,
                                       PIPE_TYPE_BYTE | PIPE_WAIT, PIPE_UNLIMITED_INSTANCES, 4096, 4096, 0, NULL);
        if (made != INVALID_HANDLE_VALUE) {
            racing->instance = made;
            InterlockedExchange(&racing->won, 1);
            return;
        }
    }
}

/** However the race falls, listen never succeeds beside an instance another process made. */
static void a_listener_never_stands_beside_a_foreign_instance(void) {
    int trial;
    int beside = 0;
    for (trial = 0; trial < SQUAT_TRIALS; trial++) {
        char endpoint[600];
        squatter racing;
        started_thread thread;
        weivel_standard_wire_listener *listener = NULL;
        weivel_standard_wire_outcome outcome;
        memset(&racing, 0, sizeof racing);
        fresh_endpoint(endpoint, sizeof endpoint);
        MultiByteToWideChar(CP_UTF8, 0, endpoint, -1, racing.name, 128);
        CHECK(thread_start(&thread, squat, &racing));
        InterlockedExchange(&racing.going, 1);
        outcome = weivel_standard_wire_listen(endpoint, &listener, NULL);
        Sleep(2);
        InterlockedExchange(&racing.done, 1);
        thread_join(&thread);
        if (outcome == WEIVEL_STANDARD_WIRE_DONE && racing.won) {
            beside++;
        }
        if (racing.instance != NULL) {
            CloseHandle(racing.instance);
        }
        weivel_standard_wire_listener_close(listener);
    }
    if (beside > 0) {
        fprintf(stderr, "listen succeeded beside a foreign instance in %d of %d trials\n", beside, SQUAT_TRIALS);
    }
    CHECK(beside == 0);
}

static void keep_another_user_out(void) {
    RUN_CASE(a_listener_never_stands_beside_a_foreign_instance);
    RUN_CASE(only_a_local_pipe_name_is_an_endpoint);
    RUN_CASE(the_pipe_grants_its_user_alone);
    RUN_CASE(another_users_pipe_is_not_trusted_and_ones_own_is_taken);
    RUN_CASE(a_closed_listener_whose_connection_is_open_is_no_endpoint_at_once);
    RUN_CASE(no_process_stands_an_instance_beside_the_listeners);
}

#else

static void the_socket_is_made_for_its_user_alone(void) {
    char endpoint[600];
    weivel_standard_wire_listener *listener;
    struct stat status;
    fresh_endpoint(endpoint, sizeof endpoint);
    listener = listen_at(endpoint);
    CHECK(lstat(endpoint, &status) == 0 && S_ISSOCK(status.st_mode) && (status.st_mode & 0777) == 0600 &&
          status.st_uid == geteuid());
    weivel_standard_wire_listener_close(listener);
    CHECK(lstat(endpoint, &status) != 0);
}

static void a_directory_others_reach_is_refused(void) {
    char directory[600];
    char endpoint[700];
    weivel_standard_wire_listener *listener = NULL;
    weivel_standard_wire_connection *connection = NULL;
    snprintf(directory, sizeof directory, "%s/open", endpoints_directory());
    CHECK(mkdir(directory, 0700) == 0 && chmod(directory, 0755) == 0);
    snprintf(endpoint, sizeof endpoint, "%s/e", directory);
    CHECK(weivel_standard_wire_listen(endpoint, &listener, NULL) == WEIVEL_STANDARD_WIRE_NOT_TRUSTED);
    CHECK(weivel_standard_wire_connect(endpoint, &SESSION, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_NOT_TRUSTED);
    CHECK(listener == NULL && connection == NULL);
    rmdir(directory);
}

static void something_not_a_socket_is_refused(void) {
    char endpoint[600];
    weivel_standard_wire_connection *connection = NULL;
    FILE *file;
    snprintf(endpoint, sizeof endpoint, "%s/plain", endpoints_directory());
    file = fopen(endpoint, "w");
    CHECK(file != NULL);
    if (file != NULL) {
        fclose(file);
    }
    CHECK(weivel_standard_wire_connect(endpoint, &SESSION, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_NO_ENDPOINT);
    remove(endpoint);
}

/** Run as root, as in a container, a child dropping to another user must not get through. */
static void another_user_is_refused(void) {
    char endpoint[600];
    weivel_standard_wire_listener *listener;
    pid_t child;
    int status = 0;
    if (geteuid() != 0) {
        printf("wire_endpoint_test: not root, so no second user to try\n");
        return;
    }
    fresh_endpoint(endpoint, sizeof endpoint);
    listener = listen_at(endpoint);
    child = fork();
    if (child == 0) {
        weivel_standard_wire_connection *connection = NULL;
        if (setgid(65534) != 0 || setuid(65534) != 0) {
            _exit(3);
        }
        _exit(weivel_standard_wire_connect(endpoint, &SESSION, &connection, NULL) ==
                      WEIVEL_STANDARD_WIRE_DONE
                  ? 1
                  : 0);
    }
    CHECK(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    weivel_standard_wire_listener_close(listener);
}

/** In a child dropped to another user: listens in a directory of its own and exits 0 when its accept refuses. */
static void listen_as_another_user(int report) {
    char directory[] = "/tmp/weivel-wire-other-XXXXXX";
    char endpoint[64];
    weivel_standard_wire_listener *listener = NULL;
    weivel_standard_wire_connection *connection = NULL;
    weivel_standard_wire_outcome accepted;
    if (setgid(65534) != 0 || setuid(65534) != 0 || mkdtemp(directory) == NULL) {
        _exit(3);
    }
    snprintf(endpoint, sizeof endpoint, "%s/e", directory);
    if (weivel_standard_wire_listen(endpoint, &listener, NULL) != WEIVEL_STANDARD_WIRE_DONE ||
        write(report, endpoint, sizeof endpoint) != (ssize_t)sizeof endpoint) {
        _exit(4);
    }
    accepted = weivel_standard_wire_accept(listener, &connection, NULL);
    weivel_standard_wire_listener_close(listener);
    rmdir(directory);
    _exit(accepted == WEIVEL_STANDARD_WIRE_NOT_TRUSTED ? 0 : 5);
}

/** Root reaches any directory, so only the listener's own check of who connected keeps root's connection out. */
static void a_listener_refuses_a_connection_from_another_user(void) {
    int ends[2];
    char endpoint[64];
    struct sockaddr_un address;
    weivel_standard_wire_connection *connection = NULL;
    int raw;
    int status = 0;
    pid_t child;
    if (geteuid() != 0 || pipe(ends) != 0) {
        return;
    }
    child = fork();
    if (child == 0) {
        close(ends[0]);
        listen_as_another_user(ends[1]);
    }
    close(ends[1]);
    CHECK(read(ends[0], endpoint, sizeof endpoint) == (ssize_t)sizeof endpoint);
    close(ends[0]);
    CHECK(weivel_standard_wire_connect(endpoint, &SESSION, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_NOT_TRUSTED);
    memset(&address, 0, sizeof address);
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path, endpoint, strlen(endpoint) + 1);
    raw = socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK(raw >= 0 && connect(raw, (const struct sockaddr *)&address, sizeof address) == 0);
    CHECK(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    close(raw);
}

static void keep_another_user_out(void) {
    RUN_CASE(a_listener_refuses_a_connection_from_another_user);
    RUN_CASE(the_socket_is_made_for_its_user_alone);
    RUN_CASE(a_directory_others_reach_is_refused);
    RUN_CASE(something_not_a_socket_is_refused);
    RUN_CASE(another_user_is_refused);
}

#endif

/** Busy is told apart from nobody listening, which is NO_ENDPOINT, since only the first is worth waiting for. */
static void a_listener_that_stays_busy_is_refused_and_a_dead_one_is_no_endpoint(void) {
    char endpoint[600];
    filled_listener filled;
    weivel_standard_wire_connection *connection = NULL;
    fresh_endpoint(endpoint, sizeof endpoint);
    fill_listener_at(endpoint, &filled);
    CHECK(filled.count > 0 && filled.count < FILLING_MOST);
    CHECK(filled.refused_as == WEIVEL_STANDARD_WIRE_REFUSED);
    empty_listener(&filled);
    CHECK(weivel_standard_wire_connect(endpoint, &SESSION, &connection, NULL) == WEIVEL_STANDARD_WIRE_NO_ENDPOINT);
}

typedef struct waiting_connect {
    const char *endpoint;
    weivel_standard_wire_connection *connection;
    weivel_standard_wire_outcome outcome;
} waiting_connect;

static void connect_unproven(void *argument) {
    waiting_connect *waiting = argument;
    waiting->outcome = weivel_standard_wire_connect_unproven(waiting->endpoint, WEIVEL_STANDARD_WIRE_HANDSHAKE_DEADLINE,
                                                             NULL, &waiting->connection, NULL);
}

/** A connect waiting at a busy endpoint is let in, and accepted, once the listener takes the ones before it. */
static void a_busy_endpoint_that_is_freed_is_connected_to(void) {
    char endpoint[600];
    filled_listener filled;
    waiting_connect waiting;
    started_thread thread;
    size_t left;
    fresh_endpoint(endpoint, sizeof endpoint);
    fill_listener_at(endpoint, &filled);
    memset(&waiting, 0, sizeof waiting);
    waiting.endpoint = endpoint;
    waiting.outcome = (weivel_standard_wire_outcome)-1;
    CHECK(thread_start(&thread, connect_unproven, &waiting));
    sleep_milliseconds(100);
    for (left = filled.count + 1; left > 0; left--) {
        weivel_standard_wire_connection *accepted = NULL;
        CHECK(weivel_standard_wire_accept(filled.listener, &accepted, NULL) == WEIVEL_STANDARD_WIRE_DONE);
        weivel_standard_wire_connection_close(accepted);
    }
    thread_join(&thread);
    CHECK(waiting.outcome == WEIVEL_STANDARD_WIRE_DONE && waiting.connection != NULL);
    weivel_standard_wire_connection_close(waiting.connection);
    empty_listener(&filled);
}

static void an_endpoint_that_is_another_users_or_open_to_one_is_not_trusted(void) {
    untrusted_endpoint untrusted;
    weivel_standard_wire_connection *connection = NULL;
    CHECK(make_untrusted_endpoint(&untrusted));
    CHECK(weivel_standard_wire_connect(untrusted.endpoint, &SESSION, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_NOT_TRUSTED);
    remove_untrusted_endpoint(&untrusted);
}

/** Whether the system no longer says who listened once that side hung up; darwin_sockets.c shows macOS on Linux. */
#if defined(_WIN32) || defined(__APPLE__) || defined(WIRE_TEST_DARWIN_SOCKETS)
#define LEAVING_HIDES_THE_USER 1
#else
#define LEAVING_HIDES_THE_USER 0
#endif

static weivel_standard_wire_listener *LEAVING;

/** Takes the connection and closes it and the listener; Windows ends it for the other side a moment later. */
static void leave_in_the_window(int point) {
    weivel_standard_wire_connection *accepted = NULL;
    if (point == WIRE_STREAM_PAUSE_OPENED) {
        CHECK(weivel_standard_wire_accept(LEAVING, &accepted, NULL) == WEIVEL_STANDARD_WIRE_DONE);
        weivel_standard_wire_connection_close(accepted);
        weivel_standard_wire_listener_close(LEAVING);
        LEAVING = NULL;
        sleep_milliseconds(200);
    }
}

/**
 * A listener that leaves once a connect opened its endpoint, before its user was read, is no other user's: Linux still
 * says who it was, and elsewhere the connect looks again and finds nobody.
 */
static void a_listener_that_leaves_before_its_user_is_read_is_not_foreign(void) {
    char endpoint[600];
    weivel_standard_wire_connection *connection = NULL;
    weivel_standard_wire_outcome outcome;
    fresh_endpoint(endpoint, sizeof endpoint);
    LEAVING = listen_at(endpoint);
    wire_stream_pause_at = leave_in_the_window;
    outcome = weivel_standard_wire_connect_unproven(endpoint, 0, NULL, &connection, NULL);
    wire_stream_pause_at = NULL;
    CHECK(LEAVING == NULL);
    CHECK(outcome == (LEAVING_HIDES_THE_USER ? WEIVEL_STANDARD_WIRE_NO_ENDPOINT : WEIVEL_STANDARD_WIRE_DONE));
    weivel_standard_wire_connection_close(connection);
}

#if LEAVING_HIDES_THE_USER
#define HUNG_UP_FOR_MILLISECONDS 400u
/** How far the system's tick count may lag behind the clock a test reads. */
#define CLOCK_STEP_MILLISECONDS 16u

/** A listener that holds all the connections it takes, so it hangs up on each further one it accepts. */
typedef struct full_listener {
    weivel_standard_wire_listener *listener;
    weivel_standard_wire_connection *dialled[WEIVEL_STANDARD_WIRE_PENDING_LIMIT];
    weivel_standard_wire_connection *held[WEIVEL_STANDARD_WIRE_PENDING_LIMIT];
    uint32_t hung_up;
    /** After so many it lets one go and is full no longer; 0 for never. */
    uint32_t frees_after;
} full_listener;

static full_listener FULL;

/** Hangs up before the connecting side reads whose endpoint it is; Windows ends it for that side a moment later. */
static void hang_up_in_the_window(int point) {
    weivel_standard_wire_connection *accepted = NULL;
    if (point != WIRE_STREAM_PAUSE_OPENED || (FULL.frees_after != 0 && FULL.hung_up == FULL.frees_after)) {
        return;
    }
    CHECK(weivel_standard_wire_accept(FULL.listener, &accepted, NULL) == WEIVEL_STANDARD_WIRE_REFUSED);
    FULL.hung_up++;
    sleep_milliseconds(50);
    if (FULL.hung_up == FULL.frees_after) {
        weivel_standard_wire_connection_close(FULL.held[0]);
        FULL.held[0] = NULL;
    }
}

static void begin_full_listener(const char *endpoint, uint32_t frees_after) {
    size_t at;
    memset(&FULL, 0, sizeof FULL);
    FULL.frees_after = frees_after;
    FULL.listener = listen_at(endpoint);
    for (at = 0; at < WEIVEL_STANDARD_WIRE_PENDING_LIMIT; at++) {
        CHECK(weivel_standard_wire_connect_unproven(endpoint, 0, NULL, &FULL.dialled[at], NULL) ==
              WEIVEL_STANDARD_WIRE_DONE);
        CHECK(weivel_standard_wire_accept(FULL.listener, &FULL.held[at], NULL) == WEIVEL_STANDARD_WIRE_DONE);
    }
    wire_stream_pause_at = hang_up_in_the_window;
}

static void end_full_listener(void) {
    size_t at;
    wire_stream_pause_at = NULL;
    for (at = 0; at < WEIVEL_STANDARD_WIRE_PENDING_LIMIT; at++) {
        weivel_standard_wire_connection_close(FULL.dialled[at]);
        weivel_standard_wire_connection_close(FULL.held[at]);
    }
    weivel_standard_wire_listener_close(FULL.listener);
}

/** Somebody listens, so it is no endpoint without a listener, however early the listener hangs up. */
static void a_full_listener_that_hangs_up_at_once_is_refused_at_the_deadline(void) {
    char endpoint[600];
    weivel_standard_wire_connection *connection = NULL;
    unsigned long long began;
    fresh_endpoint(endpoint, sizeof endpoint);
    begin_full_listener(endpoint, 0);
    began = milliseconds_now();
    CHECK(weivel_standard_wire_connect_unproven(endpoint, HUNG_UP_FOR_MILLISECONDS, NULL, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_REFUSED);
    CHECK(milliseconds_now() - began >= HUNG_UP_FOR_MILLISECONDS - CLOCK_STEP_MILLISECONDS);
    CHECK(connection == NULL && FULL.hung_up > 1);
    end_full_listener();
}

static void a_full_listener_that_hung_up_is_connected_to_once_it_is_freed(void) {
    char endpoint[600];
    weivel_standard_wire_connection *connection = NULL;
    fresh_endpoint(endpoint, sizeof endpoint);
    begin_full_listener(endpoint, 2);
    CHECK(weivel_standard_wire_connect_unproven(endpoint, 0, NULL, &connection, NULL) == WEIVEL_STANDARD_WIRE_DONE);
    CHECK(connection != NULL && FULL.hung_up == 2);
    weivel_standard_wire_connection_close(connection);
    end_full_listener();
}

static int asked_after_two(void *context) {
    (void)context;
    return FULL.hung_up >= 2;
}

static void a_connect_that_is_hung_up_on_stops_when_asked(void) {
    char endpoint[600];
    weivel_standard_wire_connection *connection = NULL;
    wire_stream_stop stop = {asked_after_two, NULL};
    fresh_endpoint(endpoint, sizeof endpoint);
    begin_full_listener(endpoint, 0);
    CHECK(weivel_standard_wire_connect_unproven(endpoint, 0, &stop, &connection, NULL) ==
          WEIVEL_STANDARD_WIRE_END_OF_STREAM);
    CHECK(connection == NULL && FULL.hung_up == 2);
    end_full_listener();
}
#endif

#if !defined(_WIN32)
/** The socket and the lock file a listener that died leaves behind. */
static void a_socket_left_by_a_dead_listener_is_no_endpoint_at_once(void) {
    char endpoint[600];
    weivel_standard_wire_connection *connection = NULL;
    unsigned long long began;
    int status = 0;
    pid_t child;
    fresh_endpoint(endpoint, sizeof endpoint);
    child = fork();
    if (child == 0) {
        listen_at(endpoint);
        _exit(0);
    }
    CHECK(child > 0 && waitpid(child, &status, 0) == child);
    began = milliseconds_now();
    CHECK(weivel_standard_wire_connect(endpoint, &SESSION, &connection, NULL) == WEIVEL_STANDARD_WIRE_NO_ENDPOINT);
    CHECK(milliseconds_now() - began < WEIVEL_STANDARD_WIRE_HANDSHAKE_DEADLINE);
    weivel_standard_wire_listener_close(listen_at(endpoint));
}
#endif

/**
 * Writes that find the other side gone leave what it sent before to be read. The accepted side writes, since a Windows
 * pipe takes writes until the listening side's drain is over.
 */
static void an_answer_is_still_read_after_writes_found_the_other_side_gone(void) {
    char endpoint[600];
    echo_server server;
    started_thread accepting;
    weivel_standard_wire_connection *connection = NULL;
    weivel_standard_wire_buffer sent = empty_buffer();
    weivel_standard_wire_buffer frame = empty_buffer();
    uint64_t call = 0;
    int writes;
    memset(&server, 0, sizeof server);
    flag_initialise(&server.connected);
    fresh_endpoint(endpoint, sizeof endpoint);
    server.listener = listen_at(endpoint);
    server.session = SESSION;
    CHECK(thread_start(&accepting, accept_and_read_nothing, &server));
    CHECK(weivel_standard_wire_connect(endpoint, &SESSION, &connection, NULL) == WEIVEL_STANDARD_WIRE_DONE);
    CHECK(wait_for(&server.connected));
    build_frame(&sent, 7, 1000, 5);
    CHECK(weivel_standard_wire_write_frame(connection, sent.bytes, sent.length) == WEIVEL_STANDARD_WIRE_DONE);
    weivel_standard_wire_connection_close(connection);
    for (writes = 0; writes < 2; writes++) {
        CHECK(weivel_standard_wire_write_frame(server.connection, sent.bytes, sent.length) ==
              WEIVEL_STANDARD_WIRE_END_OF_STREAM);
    }
    sleep_milliseconds(50);
    CHECK(weivel_standard_wire_read_frame(server.connection, NULL, &frame) == WEIVEL_STANDARD_WIRE_DONE &&
          frame_holds(&frame, 5, &call) && call == 7);
    CHECK(weivel_standard_wire_read_frame(server.connection, NULL, &frame) == WEIVEL_STANDARD_WIRE_END_OF_STREAM);
    free(sent.bytes);
    weivel_standard_wire_buffer_release(&frame);
    stop_echo(&server, &accepting);
}

int main(void) {
    SESSION = session_of(TEST_SECRET, sizeof TEST_SECRET - 1, 0);
    WRONG_SESSION = session_of(TEST_WRONG_SECRET, sizeof TEST_WRONG_SECRET - 1, 0);
    if (!endpoints_begin()) {
        fprintf(stderr, "wire_endpoint_test: no directory for the endpoints\n");
        return 2;
    }
    RUN_CASE(frames_cross_whole_and_the_close_ends_the_stream);
    RUN_CASE(a_wrong_secret_or_version_is_refused_on_both_sides);
    RUN_CASE(an_interrupt_ends_a_blocked_accept_and_a_blocked_read);
    RUN_CASE(an_interrupt_ends_an_accepted_connection_for_the_other_side);
    RUN_CASE(a_listener_closing_under_an_interrupted_connection_still_ends_it_whole);
    RUN_CASE(a_send_of_what_fits_never_waits_for_the_other_side_to_read);
    RUN_CASE(an_interrupt_ends_a_send_that_waits_for_room);
    RUN_CASE(an_answer_is_still_read_after_writes_found_the_other_side_gone);
    RUN_CASE(many_writers_never_interleave_their_frames);
    RUN_CASE(a_listener_that_leaves_before_its_welcome_is_broken);
    RUN_CASE(a_frame_past_the_readers_limit_is_refused);
    RUN_CASE(malformed_calls_are_refused);
    RUN_CASE(something_already_at_the_endpoint_is_refused);
    RUN_CASE(a_listener_that_stays_busy_is_refused_and_a_dead_one_is_no_endpoint);
    RUN_CASE(a_busy_endpoint_that_is_freed_is_connected_to);
    RUN_CASE(an_endpoint_that_is_another_users_or_open_to_one_is_not_trusted);
    RUN_CASE(a_listener_that_leaves_before_its_user_is_read_is_not_foreign);
#if LEAVING_HIDES_THE_USER
    RUN_CASE(a_full_listener_that_hangs_up_at_once_is_refused_at_the_deadline);
    RUN_CASE(a_full_listener_that_hung_up_is_connected_to_once_it_is_freed);
    RUN_CASE(a_connect_that_is_hung_up_on_stops_when_asked);
#endif
#if !defined(_WIN32)
    RUN_CASE(a_socket_left_by_a_dead_listener_is_no_endpoint_at_once);
#endif
    keep_another_user_out();
    endpoints_end();
    return check_summary("wire_endpoint_test");
}
