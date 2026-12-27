/**
 * @file
 * The handshake and the lifetime of a connection: a process standing in for the listener learns nothing it could use
 * and is refused, contracts that differ are named, a silent or departing peer is refused within its deadline and
 * never read as an interrupt, the listener's limits hold, a socket a dead listener left is replaced, and an interrupt
 * racing a close on other threads touches nothing freed.
 */

#include "test_threads.h"

#include "case_deadline.h"
#include "check.h"
#include "wire/endpoints.h"
#include "wire_bytes.h"
#include "wire_stream.h"

#include "weivel/wire.h"
#include "weivel/wire_endpoint.h"

#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#if !defined(_WIN32)
#include <fcntl.h>
#include <sys/file.h>
#include <sys/socket.h>
#include <sys/stat.h>
#include <sys/un.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

#define SHORT_DEADLINE 300u
#define RACES 40
#define CASE_DEADLINE 30000u
#define RUN_CASE(body) run_case(#body, body, CASE_DEADLINE)

static weivel_standard_wire_session SESSION;

/** Accepts one connection and runs its handshake, keeping the connection for the test to end. */
typedef struct handshaking_listener {
    weivel_standard_wire_listener *listener;
    weivel_standard_wire_session session;
    weivel_standard_wire_outcome accepted;
    weivel_standard_wire_outcome handshaken;
    weivel_standard_wire_connection *connection;
    int skip_handshake;
} handshaking_listener;

static void accept_and_handshake(void *argument) {
    handshaking_listener *serving = argument;
    serving->accepted = weivel_standard_wire_accept(serving->listener, &serving->connection, NULL);
    if (serving->accepted == WEIVEL_STANDARD_WIRE_DONE && !serving->skip_handshake) {
        serving->handshaken = weivel_standard_wire_handshake(serving->connection, &serving->session, NULL);
    }
}

static void serve_once(handshaking_listener *serving, const char *endpoint, started_thread *thread) {
    memset(serving, 0, sizeof *serving);
    serving->listener = listen_at(endpoint);
    serving->session = SESSION;
    serving->handshaken = (weivel_standard_wire_outcome)-1;
    CHECK(thread_start(thread, accept_and_handshake, serving));
}

static void finish_serving(handshaking_listener *serving, started_thread *thread) {
    thread_join(thread);
    weivel_standard_wire_connection_close(serving->connection);
    weivel_standard_wire_listener_close(serving->listener);
}

static int holds_bytes(const uint8_t *haystack, size_t length, const uint8_t *needle, size_t needle_length) {
    size_t at;
    for (at = 0; at + needle_length <= length; at++) {
        if (memcmp(haystack + at, needle, needle_length) == 0) {
            return 1;
        }
    }
    return 0;
}

static void contracts_that_differ_are_refused_by_name(void) {
    char endpoint[600];
    handshaking_listener serving;
    started_thread thread;
    weivel_standard_wire_connection *connection = NULL;
    weivel_standard_wire_session other = SESSION;
    weivel_standard_refusal refusal;
    static const uint8_t ANOTHER[WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES] = {1};
    memset(&refusal, 0, sizeof refusal);
    refusal.size = (uint32_t)sizeof refusal;
    other.fingerprint = ANOTHER;
    fresh_endpoint(endpoint, sizeof endpoint);
    serve_once(&serving, endpoint, &thread);
    CHECK(weivel_standard_wire_connect(endpoint, &other, &connection, &refusal) == WEIVEL_STANDARD_WIRE_NOT_TRUSTED);
    CHECK(refusal.detail != NULL && strstr(refusal.detail, "contracts") != NULL);
    weivel_standard_refusal_release(&refusal);
    finish_serving(&serving, &thread);
    CHECK(serving.handshaken == WEIVEL_STANDARD_WIRE_NOT_TRUSTED);
}

/** The listener's proof step, its nonce and HMAC both made up. */
static void write_forged_proof(raw_connection *raw) {
    uint8_t frame[WEIVEL_STANDARD_WIRE_HEADER_SIZE + 4 + 64];
    memset(frame, 0x41, sizeof frame);
    memset(frame, 0, WEIVEL_STANDARD_WIRE_HEADER_SIZE);
    wire_put_u32(frame, (uint32_t)(sizeof frame - 4));
    wire_put_u32(frame + 4, WEIVEL_STANDARD_WIRE_HELLO);
    wire_put_u32(frame + WEIVEL_STANDARD_WIRE_HEADER_SIZE, 2);
    raw_write(raw, frame, sizeof frame);
}

#if !defined(_WIN32)

typedef struct connecting_side {
    const char *endpoint;
    weivel_standard_wire_outcome outcome;
    char detail[256];
} connecting_side;

static void connect_once(void *argument) {
    connecting_side *side = argument;
    weivel_standard_wire_connection *connection = NULL;
    weivel_standard_refusal refusal;
    memset(&refusal, 0, sizeof refusal);
    refusal.size = (uint32_t)sizeof refusal;
    side->outcome = weivel_standard_wire_connect(side->endpoint, &SESSION, &connection, &refusal);
    snprintf(side->detail, sizeof side->detail, "%s", refusal.detail == NULL ? "" : refusal.detail);
    weivel_standard_refusal_release(&refusal);
    weivel_standard_wire_connection_close(connection);
}

/**
 * A process of the same user unlinks the listener's socket and binds its own at the path, as the review proved it
 * could: the connecting side sends it a nonce and nothing of the secret, and refuses its made-up proof.
 */
static void a_process_standing_in_for_the_listener_learns_nothing_and_is_refused(void) {
    char endpoint[600];
    weivel_standard_wire_listener *real;
    struct sockaddr_un address;
    int squatter;
    raw_connection accepted;
    connecting_side side;
    started_thread thread;
    uint8_t heard[512];
    size_t heard_length;
    fresh_endpoint(endpoint, sizeof endpoint);
    real = listen_at(endpoint);
    memset(&address, 0, sizeof address);
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path, endpoint, strlen(endpoint) + 1);
    unlink(endpoint);
    squatter = socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK(squatter >= 0 && bind(squatter, (const struct sockaddr *)&address, sizeof address) == 0 &&
          listen(squatter, 4) == 0);
    memset(&side, 0, sizeof side);
    side.endpoint = endpoint;
    CHECK(thread_start(&thread, connect_once, &side));
    accepted.socket = accept(squatter, NULL, NULL);
    CHECK(accepted.socket >= 0);
    heard_length = raw_read(&accepted, heard, sizeof heard, 500);
    CHECK(heard_length > 0 && !holds_bytes(heard, heard_length, TEST_SECRET, sizeof TEST_SECRET - 1));
    CHECK(!holds_bytes(heard, heard_length, TEST_SECRET, 8));
    write_forged_proof(&accepted);
    thread_join(&thread);
    CHECK(side.outcome == WEIVEL_STANDARD_WIRE_NOT_TRUSTED && strstr(side.detail, "could not prove") != NULL);
    CHECK(raw_read(&accepted, heard, sizeof heard, 200) == 0);
    raw_close(&accepted);
    close(squatter);
    unlink(endpoint);
    weivel_standard_wire_listener_close(real);
}

/** A socket with no lock file beside it, as a listener from before the lock left it, is replaced. */
static void a_socket_a_dead_listener_left_is_replaced(void) {
    char endpoint[600];
    struct sockaddr_un address;
    weivel_standard_wire_listener *listener = NULL;
    int abandoned;
    fresh_endpoint(endpoint, sizeof endpoint);
    memset(&address, 0, sizeof address);
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path, endpoint, strlen(endpoint) + 1);
    abandoned = socket(AF_UNIX, SOCK_STREAM, 0);
    CHECK(abandoned >= 0 && bind(abandoned, (const struct sockaddr *)&address, sizeof address) == 0);
    close(abandoned);
    CHECK(weivel_standard_wire_listen(endpoint, &listener, NULL) == WEIVEL_STANDARD_WIRE_DONE);
    weivel_standard_wire_listener_close(listener);
}

#define FILLERS 64

/** Connects without waiting until the listener's backlog is full, none of the connections ever accepted. */
static void fill_backlog(const char *endpoint, int fillers[FILLERS]) {
    struct sockaddr_un address;
    size_t at;
    memset(&address, 0, sizeof address);
    address.sun_family = AF_UNIX;
    memcpy(address.sun_path, endpoint, strlen(endpoint) + 1);
    for (at = 0; at < FILLERS; at++) {
        fillers[at] = socket(AF_UNIX, SOCK_STREAM, 0);
        fcntl(fillers[at], F_SETFL, fcntl(fillers[at], F_GETFL) | O_NONBLOCK);
        connect(fillers[at], (const struct sockaddr *)&address, sizeof address);
    }
}

static void close_fillers(int fillers[FILLERS]) {
    size_t at;
    for (at = 0; at < FILLERS; at++) {
        close(fillers[at]);
    }
}

/** A listener that accepts nothing, its backlog full: connecting gives up at the deadline rather than wait for ever. */
static void connecting_to_a_full_backlog_ends_at_the_deadline(void) {
    char endpoint[600];
    weivel_standard_wire_listener *listener;
    weivel_standard_wire_connection *connection = NULL;
    weivel_standard_wire_session hurried = session_of(TEST_SECRET, sizeof TEST_SECRET - 1, SHORT_DEADLINE);
    int fillers[FILLERS];
    uint64_t began;
    fresh_endpoint(endpoint, sizeof endpoint);
    listener = listen_at(endpoint);
    fill_backlog(endpoint, fillers);
    began = weivel_standard_wire_stream_now();
    CHECK(weivel_standard_wire_connect(endpoint, &hurried, &connection, NULL) == WEIVEL_STANDARD_WIRE_REFUSED);
    CHECK(weivel_standard_wire_stream_now() - began < 3000);
    close_fillers(fillers);
    weivel_standard_wire_listener_close(listener);
}

/**
 * A second listen at the path of a listener that is alive but takes nothing, its backlog full, is refused at once:
 * whether a listener lives is its lock's to say, never a connect's, which macOS refuses alike for a full backlog and a
 * dead socket.
 */
static void a_listen_beside_a_listener_with_a_full_backlog_ends_at_once(void) {
    char endpoint[600];
    weivel_standard_wire_listener *listener;
    weivel_standard_wire_listener *second = NULL;
    weivel_standard_wire_outcome outcome;
    int fillers[FILLERS];
    uint64_t began;
    fresh_endpoint(endpoint, sizeof endpoint);
    listener = listen_at(endpoint);
    fill_backlog(endpoint, fillers);
    began = weivel_standard_wire_stream_now();
    outcome = weivel_standard_wire_listen(endpoint, &second, NULL);
    CHECK(weivel_standard_wire_stream_now() - began < 3000);
    CHECK(outcome == WEIVEL_STANDARD_WIRE_NO_ENDPOINT);
    if (outcome == WEIVEL_STANDARD_WIRE_DONE) {
        weivel_standard_wire_listener_close(second);
    }
    close_fillers(fillers);
    weivel_standard_wire_listener_close(listener);
}

static void lock_path_of(const char *endpoint, char *lock_path, size_t capacity) {
    snprintf(lock_path, capacity, "%s.lock", endpoint);
}

/** A listener whose process died holding its lock leaves its socket and its lock file; the next listen replaces both. */
static void a_dead_listeners_socket_is_replaced(void) {
    char endpoint[600];
    weivel_standard_wire_listener *listener = NULL;
    pid_t child;
    int status = 0;
    fresh_endpoint(endpoint, sizeof endpoint);
    child = fork();
    if (child == 0) {
        _exit(weivel_standard_wire_listen(endpoint, &listener, NULL) == WEIVEL_STANDARD_WIRE_DONE ? 0 : 1);
    }
    CHECK(child > 0 && waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) == 0);
    CHECK(weivel_standard_wire_listen(endpoint, &listener, NULL) == WEIVEL_STANDARD_WIRE_DONE);
    weivel_standard_wire_listener_close(listener);
}

/** A lock held with no socket at the path is a listener that is alive: the listen is refused and makes no socket. */
static void a_held_lock_with_no_socket_is_refused(void) {
    char endpoint[600];
    char lock_path[620];
    weivel_standard_wire_listener *listener = NULL;
    struct stat status;
    int held;
    fresh_endpoint(endpoint, sizeof endpoint);
    lock_path_of(endpoint, lock_path, sizeof lock_path);
    held = open(lock_path, O_RDWR | O_CREAT, S_IRUSR | S_IWUSR);
    CHECK(held >= 0 && flock(held, LOCK_EX | LOCK_NB) == 0);
    CHECK(weivel_standard_wire_listen(endpoint, &listener, NULL) == WEIVEL_STANDARD_WIRE_NO_ENDPOINT);
    CHECK(lstat(endpoint, &status) != 0);
    close(held);
    unlink(lock_path);
}

/** A lock file that is a link is refused rather than followed. */
static void a_lock_file_that_is_a_link_is_refused(void) {
    char endpoint[600];
    char lock_path[620];
    char target[620];
    weivel_standard_wire_listener *listener = NULL;
    struct stat status;
    fresh_endpoint(endpoint, sizeof endpoint);
    lock_path_of(endpoint, lock_path, sizeof lock_path);
    snprintf(target, sizeof target, "%s.target", endpoint);
    CHECK(symlink(target, lock_path) == 0);
    CHECK(weivel_standard_wire_listen(endpoint, &listener, NULL) == WEIVEL_STANDARD_WIRE_NOT_TRUSTED);
    CHECK(lstat(target, &status) != 0);
    unlink(lock_path);
}

/** Makes a file at `path` with exactly `mode`, whatever the umask. */
static void make_file(const char *path, mode_t mode) {
    int made = open(path, O_RDWR | O_CREAT | O_EXCL, S_IRUSR | S_IWUSR);
    CHECK(made >= 0 && fchmod(made, mode) == 0);
    close(made);
}

/** A lock file others may read is not one of this user's alone, and the listen is refused. */
static void a_lock_file_open_to_others_is_refused(void) {
    char endpoint[600];
    char lock_path[620];
    weivel_standard_wire_listener *listener = NULL;
    fresh_endpoint(endpoint, sizeof endpoint);
    lock_path_of(endpoint, lock_path, sizeof lock_path);
    make_file(lock_path, S_IRUSR | S_IWUSR | S_IRGRP | S_IROTH);
    CHECK(weivel_standard_wire_listen(endpoint, &listener, NULL) == WEIVEL_STANDARD_WIRE_NOT_TRUSTED);
    unlink(lock_path);
}

/** A lock file with a second name could be locked through the other one, and the listen is refused. */
static void a_lock_file_with_a_second_name_is_refused(void) {
    char endpoint[600];
    char lock_path[620];
    char other[620];
    weivel_standard_wire_listener *listener = NULL;
    fresh_endpoint(endpoint, sizeof endpoint);
    lock_path_of(endpoint, lock_path, sizeof lock_path);
    snprintf(other, sizeof other, "%s.other", endpoint);
    make_file(other, S_IRUSR | S_IWUSR);
    CHECK(link(other, lock_path) == 0);
    CHECK(weivel_standard_wire_listen(endpoint, &listener, NULL) == WEIVEL_STANDARD_WIRE_NOT_TRUSTED);
    unlink(lock_path);
    unlink(other);
}

/** A listener that closes takes its socket and its lock file with it. */
static void a_closed_listener_leaves_nothing_at_the_endpoint(void) {
    char endpoint[600];
    char lock_path[620];
    struct stat status;
    fresh_endpoint(endpoint, sizeof endpoint);
    lock_path_of(endpoint, lock_path, sizeof lock_path);
    weivel_standard_wire_listener_close(listen_at(endpoint));
    CHECK(lstat(endpoint, &status) != 0);
    CHECK(lstat(lock_path, &status) != 0);
}

/**
 * Something outside the listeners replaces the lock file of a listener that lives, so a second listener takes the
 * endpoint: the first one's close then leaves the second's socket and lock alone.
 */
static void a_displaced_listener_leaves_its_successor_alone(void) {
    char endpoint[600];
    char lock_path[620];
    char replacement[620];
    weivel_standard_wire_listener *first;
    weivel_standard_wire_listener *second = NULL;
    weivel_standard_wire_connection *accepted = NULL;
    raw_connection raw;
    int probe;
    int connected;
    fresh_endpoint(endpoint, sizeof endpoint);
    lock_path_of(endpoint, lock_path, sizeof lock_path);
    snprintf(replacement, sizeof replacement, "%s.replacement", endpoint);
    first = listen_at(endpoint);
    make_file(replacement, S_IRUSR | S_IWUSR);
    CHECK(rename(replacement, lock_path) == 0);
    CHECK(weivel_standard_wire_listen(endpoint, &second, NULL) == WEIVEL_STANDARD_WIRE_DONE);
    weivel_standard_wire_listener_close(first);
    probe = open(lock_path, O_RDONLY);
    CHECK(probe >= 0 && flock(probe, LOCK_EX | LOCK_NB) != 0);
    close(probe);
    connected = raw_connect(endpoint, &raw);
    CHECK(connected);
    if (connected) {
        CHECK(weivel_standard_wire_accept(second, &accepted, NULL) == WEIVEL_STANDARD_WIRE_DONE);
        weivel_standard_wire_connection_close(accepted);
    }
    raw_close(&raw);
    weivel_standard_wire_listener_close(second);
}

static void keep_impostors_out(void) {
    RUN_CASE(connecting_to_a_full_backlog_ends_at_the_deadline);
    RUN_CASE(a_listen_beside_a_listener_with_a_full_backlog_ends_at_once);
    RUN_CASE(a_process_standing_in_for_the_listener_learns_nothing_and_is_refused);
    RUN_CASE(a_socket_a_dead_listener_left_is_replaced);
    RUN_CASE(a_dead_listeners_socket_is_replaced);
    RUN_CASE(a_held_lock_with_no_socket_is_refused);
    RUN_CASE(a_lock_file_that_is_a_link_is_refused);
    RUN_CASE(a_lock_file_open_to_others_is_refused);
    RUN_CASE(a_lock_file_with_a_second_name_is_refused);
    RUN_CASE(a_closed_listener_leaves_nothing_at_the_endpoint);
    RUN_CASE(a_displaced_listener_leaves_its_successor_alone);
}

#else

/** On Windows no process can stand an instance beside the listener's, which wire_endpoint_test proves. */
static void keep_impostors_out(void) {
}

#endif

/** A connecting process without the secret: it sends a challenge, reads the listener's proof, and makes up its own. */
static void a_connector_without_the_secret_is_refused(void) {
    char endpoint[600];
    handshaking_listener serving;
    started_thread thread;
    raw_connection raw;
    uint8_t challenge[WEIVEL_STANDARD_WIRE_HEADER_SIZE + 4 + 4 + WEIVEL_STANDARD_WIRE_FINGERPRINT_BYTES + 32];
    uint8_t forged[WEIVEL_STANDARD_WIRE_HEADER_SIZE + 4 + 32];
    uint8_t heard[256];
    memset(challenge, 0, sizeof challenge);
    wire_put_u32(challenge, (uint32_t)(sizeof challenge - 4));
    wire_put_u32(challenge + 4, WEIVEL_STANDARD_WIRE_HELLO);
    wire_put_u32(challenge + WEIVEL_STANDARD_WIRE_HEADER_SIZE, 1);
    wire_put_u32(challenge + WEIVEL_STANDARD_WIRE_HEADER_SIZE + 4, WEIVEL_STANDARD_WIRE_VERSION);
    memset(forged, 0x42, sizeof forged);
    memset(forged, 0, WEIVEL_STANDARD_WIRE_HEADER_SIZE);
    wire_put_u32(forged, (uint32_t)(sizeof forged - 4));
    wire_put_u32(forged + 4, WEIVEL_STANDARD_WIRE_HELLO);
    wire_put_u32(forged + WEIVEL_STANDARD_WIRE_HEADER_SIZE, 3);
    fresh_endpoint(endpoint, sizeof endpoint);
    serve_once(&serving, endpoint, &thread);
    CHECK(raw_connect(endpoint, &raw));
    CHECK(raw_write(&raw, challenge, sizeof challenge));
    CHECK(raw_read(&raw, heard, WEIVEL_STANDARD_WIRE_HEADER_SIZE + 4 + 64, 2000) ==
          WEIVEL_STANDARD_WIRE_HEADER_SIZE + 4 + 64);
    CHECK(raw_write(&raw, forged, sizeof forged));
    thread_join(&thread);
    CHECK(serving.handshaken == WEIVEL_STANDARD_WIRE_NOT_TRUSTED);
    raw_close(&raw);
    weivel_standard_wire_connection_close(serving.connection);
    weivel_standard_wire_listener_close(serving.listener);
}

static void a_silent_peer_is_refused_at_its_deadline_without_holding_up_the_next(void) {
    char endpoint[600];
    weivel_standard_wire_listener *listener;
    weivel_standard_wire_connection *silent = NULL;
    weivel_standard_wire_session hurried = session_of(TEST_SECRET, sizeof TEST_SECRET - 1, SHORT_DEADLINE);
    raw_connection raw;
    uint64_t began;
    uint64_t took;
    fresh_endpoint(endpoint, sizeof endpoint);
    listener = listen_at(endpoint);
    CHECK(raw_connect(endpoint, &raw));
    CHECK(weivel_standard_wire_accept(listener, &silent, NULL) == WEIVEL_STANDARD_WIRE_DONE);
    began = weivel_standard_wire_stream_now();
    CHECK(weivel_standard_wire_handshake(silent, &hurried, NULL) == WEIVEL_STANDARD_WIRE_REFUSED);
    took = weivel_standard_wire_stream_now() - began;
    CHECK(took + 50 >= SHORT_DEADLINE && took < 5000);
    weivel_standard_wire_connection_close(silent);
    raw_close(&raw);
    weivel_standard_wire_listener_close(listener);
}

typedef struct real_client {
    const char *endpoint;
    weivel_standard_wire_outcome outcome;
} real_client;

static void connect_and_close(void *argument) {
    real_client *client = argument;
    weivel_standard_wire_connection *connection = NULL;
    client->outcome = weivel_standard_wire_connect(client->endpoint, &SESSION, &connection, NULL);
    weivel_standard_wire_connection_close(connection);
}

/**
 * A peer that connects and leaves is broken at its handshake, or never surfaces at all where the platform drops it
 * first, and is never read as the listener's own interrupt: the real client behind it still gets through.
 */
static void a_peer_that_leaves_is_broken_not_an_end_of_stream(void) {
    char endpoint[600];
    weivel_standard_wire_listener *listener;
    raw_connection raw;
    real_client client;
    started_thread thread;
    int attempt;
    int welcomed = 0;
    fresh_endpoint(endpoint, sizeof endpoint);
    listener = listen_at(endpoint);
    CHECK(raw_connect(endpoint, &raw));
    raw_close(&raw);
    client.endpoint = endpoint;
    client.outcome = (weivel_standard_wire_outcome)-1;
    CHECK(thread_start(&thread, connect_and_close, &client));
    for (attempt = 0; attempt < 2 && !welcomed; attempt++) {
        weivel_standard_wire_connection *connection = NULL;
        weivel_standard_wire_outcome outcome = weivel_standard_wire_accept(listener, &connection, NULL);
        CHECK(outcome == WEIVEL_STANDARD_WIRE_DONE);
        if (outcome == WEIVEL_STANDARD_WIRE_DONE) {
            outcome = weivel_standard_wire_handshake(connection, &SESSION, NULL);
            CHECK(outcome == WEIVEL_STANDARD_WIRE_DONE || outcome == WEIVEL_STANDARD_WIRE_BROKEN);
            welcomed = outcome == WEIVEL_STANDARD_WIRE_DONE;
        }
        if (welcomed) {
            thread_join(&thread);
        }
        weivel_standard_wire_connection_close(connection);
    }
    if (!welcomed) {
        thread_join(&thread);
    }
    if (!welcomed || client.outcome != WEIVEL_STANDARD_WIRE_DONE) {
        fprintf(stderr, "a peer that leaves: welcomed %d, client %d\n", welcomed, (int)client.outcome);
    }
    CHECK(welcomed && client.outcome == WEIVEL_STANDARD_WIRE_DONE);
    weivel_standard_wire_listener_close(listener);
}

static void the_listener_refuses_past_its_pending_limit(void) {
    char endpoint[600];
    weivel_standard_wire_listener *listener;
    raw_connection raws[WEIVEL_STANDARD_WIRE_PENDING_LIMIT + 2];
    weivel_standard_wire_connection *pending[WEIVEL_STANDARD_WIRE_PENDING_LIMIT + 1];
    weivel_standard_wire_connection *refused = NULL;
    size_t at;
    fresh_endpoint(endpoint, sizeof endpoint);
    listener = listen_at(endpoint);
    for (at = 0; at < WEIVEL_STANDARD_WIRE_PENDING_LIMIT; at++) {
        CHECK(raw_connect(endpoint, &raws[at]));
        CHECK(weivel_standard_wire_accept(listener, &pending[at], NULL) == WEIVEL_STANDARD_WIRE_DONE);
    }
    CHECK(raw_connect(endpoint, &raws[at]));
    CHECK(weivel_standard_wire_accept(listener, &refused, NULL) == WEIVEL_STANDARD_WIRE_REFUSED);
    CHECK(refused == NULL);
    weivel_standard_wire_connection_close(pending[0]);
    CHECK(raw_connect(endpoint, &raws[at + 1]));
    CHECK(weivel_standard_wire_accept(listener, &pending[0], NULL) == WEIVEL_STANDARD_WIRE_DONE);
    for (at = 0; at < WEIVEL_STANDARD_WIRE_PENDING_LIMIT; at++) {
        weivel_standard_wire_connection_close(pending[at]);
    }
    for (at = 0; at < WEIVEL_STANDARD_WIRE_PENDING_LIMIT + 2; at++) {
        raw_close(&raws[at]);
    }
    weivel_standard_wire_listener_close(listener);
}

static void a_listener_that_never_answers_is_refused_at_the_deadline(void) {
    char endpoint[600];
    handshaking_listener serving;
    started_thread thread;
    weivel_standard_wire_connection *connection = NULL;
    weivel_standard_wire_session hurried = session_of(TEST_SECRET, sizeof TEST_SECRET - 1, SHORT_DEADLINE);
    uint64_t began;
    fresh_endpoint(endpoint, sizeof endpoint);
    serve_once(&serving, endpoint, &thread);
    serving.skip_handshake = 1;
    began = weivel_standard_wire_stream_now();
    CHECK(weivel_standard_wire_connect(endpoint, &hurried, &connection, NULL) == WEIVEL_STANDARD_WIRE_REFUSED);
    CHECK(weivel_standard_wire_stream_now() - began < 5000);
    finish_serving(&serving, &thread);
}

/** A connection both sides of which have shaken hands, the listener's end kept open by the test. */
static weivel_standard_wire_connection *connected_pair(const char *endpoint, handshaking_listener *serving,
                                                       started_thread *thread) {
    weivel_standard_wire_connection *connection = NULL;
    serve_once(serving, endpoint, thread);
    CHECK(weivel_standard_wire_connect(endpoint, &SESSION, &connection, NULL) == WEIVEL_STANDARD_WIRE_DONE);
    thread_join(thread);
    return connection;
}

typedef struct blocked_reader {
    weivel_standard_wire_connection *connection;
    weivel_standard_wire_outcome outcome;
} blocked_reader;

static void read_until_ended(void *argument) {
    blocked_reader *reader = argument;
    weivel_standard_wire_buffer frame = empty_buffer();
    reader->outcome = weivel_standard_wire_read_frame(reader->connection, NULL, &frame);
    weivel_standard_wire_buffer_release(&frame);
    weivel_standard_wire_connection_close(reader->connection);
}

static void interrupt_repeatedly(void *argument) {
    weivel_standard_wire_connection *connection = argument;
    int at;
    for (at = 0; at < 100; at++) {
        weivel_standard_wire_interrupt(connection);
    }
    weivel_standard_wire_connection_close(connection);
}

/** Each thread holds its own reference, so the interrupts and the closes race without touching anything freed. */
static void an_interrupt_racing_a_close_touches_nothing_freed(void) {
    int race;
    int every_read_ended = 1;
    for (race = 0; race < RACES; race++) {
        char endpoint[600];
        handshaking_listener serving;
        started_thread serving_thread;
        started_thread reading;
        started_thread interrupting;
        blocked_reader reader;
        weivel_standard_wire_connection *connection;
        fresh_endpoint(endpoint, sizeof endpoint);
        connection = connected_pair(endpoint, &serving, &serving_thread);
        reader.connection = connection;
        reader.outcome = WEIVEL_STANDARD_WIRE_DONE;
        weivel_standard_wire_connection_retain(connection);
        weivel_standard_wire_connection_retain(connection);
        CHECK(thread_start(&reading, read_until_ended, &reader));
        CHECK(thread_start(&interrupting, interrupt_repeatedly, connection));
        weivel_standard_wire_interrupt(connection);
        weivel_standard_wire_connection_close(connection);
        thread_join(&reading);
        thread_join(&interrupting);
        if (reader.outcome != WEIVEL_STANDARD_WIRE_END_OF_STREAM) {
            every_read_ended = 0;
        }
        weivel_standard_wire_connection_close(serving.connection);
        weivel_standard_wire_listener_close(serving.listener);
    }
    CHECK(every_read_ended);
}

/** A listener's last frame reaches the other side even when the listener closes the moment it wrote it. */
static void a_frame_written_just_before_the_close_arrives(void) {
    char endpoint[600];
    handshaking_listener serving;
    started_thread thread;
    weivel_standard_wire_connection *connection;
    weivel_standard_wire_buffer frame = empty_buffer();
    uint8_t answer[WEIVEL_STANDARD_WIRE_HEADER_SIZE];
    fresh_endpoint(endpoint, sizeof endpoint);
    connection = connected_pair(endpoint, &serving, &thread);
    memset(answer, 0, sizeof answer);
    wire_put_u32(answer, (uint32_t)(sizeof answer - 4));
    wire_put_u32(answer + 4, WEIVEL_STANDARD_WIRE_ANSWER);
    wire_put_u64(answer + 8, 77);
    CHECK(weivel_standard_wire_write_frame(serving.connection, answer, sizeof answer) == WEIVEL_STANDARD_WIRE_DONE);
    weivel_standard_wire_connection_close(serving.connection);
    CHECK(weivel_standard_wire_read_frame(connection, NULL, &frame) == WEIVEL_STANDARD_WIRE_DONE);
    CHECK(frame.length == sizeof answer && frame.bytes != NULL && frame.bytes[8] == 77);
    CHECK(weivel_standard_wire_read_frame(connection, NULL, &frame) == WEIVEL_STANDARD_WIRE_END_OF_STREAM);
    weivel_standard_wire_buffer_release(&frame);
    weivel_standard_wire_connection_close(connection);
    weivel_standard_wire_listener_close(serving.listener);
}

static void nothing_crosses_before_the_handshake(void) {
    char endpoint[600];
    weivel_standard_wire_listener *listener;
    weivel_standard_wire_connection *accepted = NULL;
    weivel_standard_wire_buffer frame = empty_buffer();
    raw_connection raw;
    uint8_t bytes[WEIVEL_STANDARD_WIRE_HEADER_SIZE];
    fresh_endpoint(endpoint, sizeof endpoint);
    listener = listen_at(endpoint);
    CHECK(raw_connect(endpoint, &raw));
    CHECK(weivel_standard_wire_accept(listener, &accepted, NULL) == WEIVEL_STANDARD_WIRE_DONE);
    memset(bytes, 0, sizeof bytes);
    wire_put_u32(bytes, (uint32_t)(sizeof bytes - 4));
    wire_put_u32(bytes + 4, WEIVEL_STANDARD_WIRE_CALL);
    CHECK(weivel_standard_wire_write_frame(accepted, bytes, sizeof bytes) == WEIVEL_STANDARD_WIRE_MALFORMED);
    CHECK(weivel_standard_wire_read_frame(accepted, NULL, &frame) == WEIVEL_STANDARD_WIRE_MALFORMED);
    weivel_standard_wire_connection_close(accepted);
    raw_close(&raw);
    weivel_standard_wire_listener_close(listener);
}

int main(void) {
    SESSION = session_of(TEST_SECRET, sizeof TEST_SECRET - 1, 0);
    if (!endpoints_begin()) {
        fprintf(stderr, "wire_handshake_test: no directory for the endpoints\n");
        return 2;
    }
    RUN_CASE(contracts_that_differ_are_refused_by_name);
    keep_impostors_out();
    RUN_CASE(a_connector_without_the_secret_is_refused);
    RUN_CASE(a_silent_peer_is_refused_at_its_deadline_without_holding_up_the_next);
    RUN_CASE(a_peer_that_leaves_is_broken_not_an_end_of_stream);
    RUN_CASE(the_listener_refuses_past_its_pending_limit);
    RUN_CASE(a_listener_that_never_answers_is_refused_at_the_deadline);
    RUN_CASE(an_interrupt_racing_a_close_touches_nothing_freed);
    RUN_CASE(nothing_crosses_before_the_handshake);
    RUN_CASE(a_frame_written_just_before_the_close_arrives);
    endpoints_end();
    return check_summary("wire_handshake_test");
}
