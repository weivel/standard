/**
 * @file
 * What a connection does when the system fails it, with fcntl linked over by --wrap so a test can fail it.
 */

#define _GNU_SOURCE

#include "test_threads.h"

#include "case_deadline.h"
#include "check.h"
#include "wire/endpoints.h"

#include "weivel/wire_endpoint.h"

#include <errno.h>
#include <fcntl.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/socket.h>

#define CASE_DEADLINE 30000u
#define RUN_CASE(body) run_case(#body, body, CASE_DEADLINE)

static int REFUSES_NONBLOCKING;

int __real_fcntl(int descriptor, int command, ...);
int __wrap_fcntl(int descriptor, int command, ...);
int __wrap_fcntl64(int descriptor, int command, ...);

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
    RUN_CASE(a_socket_that_may_block_makes_no_connection);
    endpoints_end();
    return check_summary("wire_send_test");
}
