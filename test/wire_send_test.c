/**
 * @file
 * What a connection does when the system fails it, with send, shutdown and fcntl linked over by
 * --wrap so a test can fail or delay them.
 */

#define _GNU_SOURCE

#include "test_threads.h"

#include "case_deadline.h"
#include "check.h"
#include "wire/endpoints.h"

#include "weivel/wire.h"
#include "weivel/wire_endpoint.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/types.h>

#define CASE_DEADLINE 30000u
#define RUN_CASE(body) run_case(#body, body, CASE_DEADLINE)
#define PAYLOAD 1000u
#define LET_THE_SECOND_WAIT 100u

typedef enum send_failure {
    SENDS_WORK = 0,
    NEXT_SENDS_HALF = 1,
    NEXT_FAILS = 2
} send_failure;

/** A second writer, started while the first one's send fails, so it waits for that one to let go. */
typedef struct second_writer {
    weivel_standard_wire_connection *connection;
    const uint8_t *frame;
    size_t length;
    weivel_standard_wire_outcome outcome;
    started_thread thread;
} second_writer;

static send_failure FAILING;
static second_writer *SECOND;
static int REFUSES_NONBLOCKING;

ssize_t __real_send(int descriptor, const void *bytes, size_t length, int flags);
ssize_t __wrap_send(int descriptor, const void *bytes, size_t length, int flags);
int __real_shutdown(int descriptor, int how);
int __wrap_shutdown(int descriptor, int how);
int __real_fcntl(int descriptor, int command, ...);
int __wrap_fcntl(int descriptor, int command, ...);
int __wrap_fcntl64(int descriptor, int command, ...);

static void write_second(void *argument) {
    second_writer *second = argument;
    second->outcome = weivel_standard_wire_write_frame(second->connection, second->frame, second->length);
}

ssize_t __wrap_send(int descriptor, const void *bytes, size_t length, int flags) {
    if (FAILING == NEXT_SENDS_HALF) {
        FAILING = NEXT_FAILS;
        return __real_send(descriptor, bytes, length / 2, flags);
    }
    if (FAILING == NEXT_FAILS) {
        FAILING = SENDS_WORK;
        if (SECOND != NULL) {
            CHECK(thread_start(&SECOND->thread, write_second, SECOND));
            sleep_milliseconds(LET_THE_SECOND_WAIT);
        }
        errno = ENOBUFS;
        return -1;
    }
    return __real_send(descriptor, bytes, length, flags);
}

/** Late, so a writer let in before the interrupt would have written by then. */
int __wrap_shutdown(int descriptor, int how) {
    if (SECOND != NULL) {
        sleep_milliseconds(LET_THE_SECOND_WAIT);
    }
    return __real_shutdown(descriptor, how);
}

static int is_connected(int descriptor) {
    struct sockaddr_storage address;
    socklen_t length = sizeof address;
    return getpeername(descriptor, (struct sockaddr *)&address, &length) == 0;
}

static int fcntl_unless_refused(int descriptor, int command, int argument) {
    if (REFUSES_NONBLOCKING && command == F_SETFL && (argument & O_NONBLOCK) != 0 && is_connected(descriptor)) {
        errno = EINVAL;
        return -1;
    }
    return __real_fcntl(descriptor, command, argument);
}

int __wrap_fcntl(int descriptor, int command, ...) {
    va_list rest;
    int argument;
    va_start(rest, command);
    argument = va_arg(rest, int);
    va_end(rest);
    return fcntl_unless_refused(descriptor, command, argument);
}

int __wrap_fcntl64(int descriptor, int command, ...) {
    va_list rest;
    int argument;
    va_start(rest, command);
    argument = va_arg(rest, int);
    va_end(rest);
    return fcntl_unless_refused(descriptor, command, argument);
}

typedef struct accepting_side {
    weivel_standard_wire_listener *listener;
    weivel_standard_wire_session session;
    weivel_standard_wire_connection *connection;
    weivel_standard_wire_outcome accepted;
} accepting_side;

static void accept_one(void *argument) {
    accepting_side *side = argument;
    side->accepted = weivel_standard_wire_accept(side->listener, &side->connection, NULL);
    if (side->accepted == WEIVEL_STANDARD_WIRE_DONE) {
        side->accepted = weivel_standard_wire_handshake(side->connection, &side->session, NULL);
    }
}

static weivel_standard_wire_outcome connect_to(accepting_side *side, weivel_standard_wire_connection **connection) {
    char endpoint[600];
    started_thread accepting;
    weivel_standard_wire_outcome outcome;
    memset(side, 0, sizeof *side);
    fresh_endpoint(endpoint, sizeof endpoint);
    side->session = session_of(TEST_SECRET, sizeof TEST_SECRET - 1, 0);
    side->listener = listen_at(endpoint);
    CHECK(thread_start(&accepting, accept_one, side));
    outcome = weivel_standard_wire_connect(endpoint, &side->session, connection, NULL);
    thread_join(&accepting);
    return outcome;
}

static void leave(accepting_side *side, weivel_standard_wire_connection *connection) {
    weivel_standard_wire_connection_close(connection);
    weivel_standard_wire_connection_close(side->connection);
    weivel_standard_wire_listener_close(side->listener);
}

static size_t build_frame(uint8_t *frame) {
    size_t length = WEIVEL_STANDARD_WIRE_HEADER_SIZE + PAYLOAD;
    weivel_standard_wire_buffer buffer = empty_buffer();
    weivel_standard_wire_header header;
    memset(&header, 0, sizeof header);
    header.size = (uint32_t)sizeof header;
    header.kind = WEIVEL_STANDARD_WIRE_CALL;
    header.call = 1;
    CHECK(weivel_standard_wire_frame_begin(&buffer, &header) == WEIVEL_STATUS_OK);
    memset(frame, 0, length);
    memcpy(frame, buffer.bytes, buffer.length);
    frame[0] = (uint8_t)((length - 4) & 0xFF);
    frame[1] = (uint8_t)((length - 4) >> 8);
    weivel_standard_wire_buffer_release(&buffer);
    return length;
}

/** A frame written after half of another would be read as the rest of it. */
static void a_frame_sent_in_part_ends_the_connection(void) {
    accepting_side side;
    weivel_standard_wire_connection *connection = NULL;
    weivel_standard_wire_buffer read = empty_buffer();
    uint8_t frame[WEIVEL_STANDARD_WIRE_HEADER_SIZE + PAYLOAD];
    size_t length = build_frame(frame);
    CHECK(connect_to(&side, &connection) == WEIVEL_STANDARD_WIRE_DONE);
    CHECK(side.accepted == WEIVEL_STANDARD_WIRE_DONE);
    FAILING = NEXT_SENDS_HALF;
    CHECK(weivel_standard_wire_write_frame(connection, frame, length) == WEIVEL_STANDARD_WIRE_BROKEN);
    CHECK(FAILING == SENDS_WORK);
    CHECK(weivel_standard_wire_write_frame(connection, frame, length) == WEIVEL_STANDARD_WIRE_END_OF_STREAM);
    CHECK(weivel_standard_wire_read_frame(side.connection, NULL, &read) == WEIVEL_STANDARD_WIRE_BROKEN);
    weivel_standard_wire_buffer_release(&read);
    leave(&side, connection);
}

static void a_writer_waiting_behind_a_failed_send_writes_nothing(void) {
    accepting_side side;
    second_writer second;
    weivel_standard_wire_connection *connection = NULL;
    weivel_standard_wire_buffer read = empty_buffer();
    uint8_t frame[WEIVEL_STANDARD_WIRE_HEADER_SIZE + PAYLOAD];
    size_t length = build_frame(frame);
    CHECK(connect_to(&side, &connection) == WEIVEL_STANDARD_WIRE_DONE);
    memset(&second, 0, sizeof second);
    second.connection = connection;
    second.frame = frame;
    second.length = length;
    SECOND = &second;
    FAILING = NEXT_SENDS_HALF;
    CHECK(weivel_standard_wire_write_frame(connection, frame, length) == WEIVEL_STANDARD_WIRE_BROKEN);
    thread_join(&second.thread);
    SECOND = NULL;
    CHECK(second.outcome == WEIVEL_STANDARD_WIRE_END_OF_STREAM);
    CHECK(weivel_standard_wire_read_frame(side.connection, NULL, &read) == WEIVEL_STANDARD_WIRE_BROKEN);
    weivel_standard_wire_buffer_release(&read);
    leave(&side, connection);
}

static void a_socket_that_may_block_makes_no_connection(void) {
    accepting_side side;
    weivel_standard_wire_connection *connection = NULL;
    REFUSES_NONBLOCKING = 1;
    CHECK(connect_to(&side, &connection) == WEIVEL_STANDARD_WIRE_BROKEN);
    CHECK(connection == NULL);
    CHECK(side.accepted == WEIVEL_STANDARD_WIRE_BROKEN && side.connection == NULL);
    REFUSES_NONBLOCKING = 0;
    leave(&side, connection);
}

int main(void) {
    if (!endpoints_begin()) {
        fprintf(stderr, "wire_send_test: no directory for the endpoints\n");
        return 2;
    }
    RUN_CASE(a_frame_sent_in_part_ends_the_connection);
    RUN_CASE(a_writer_waiting_behind_a_failed_send_writes_nothing);
    RUN_CASE(a_socket_that_may_block_makes_no_connection);
    endpoints_end();
    return check_summary("wire_send_test");
}
