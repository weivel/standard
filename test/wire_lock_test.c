/**
 * @file
 * The two orders the endpoint's lock rests on, with flock and unlink linked over by --wrap so the test can act at the
 * moment the listener does: a lock counts only while it is on the file at the lock path, and the lock file is unlinked
 * while its lock is still held.
 */

#define _GNU_SOURCE

#include "case_deadline.h"
#include "check.h"
#include "wire/endpoints.h"

#include "weivel/wire_endpoint.h"

#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <sys/file.h>
#include <sys/stat.h>
#include <unistd.h>

#define CASE_DEADLINE 30000u
#define RUN_CASE(body) run_case(#body, body, CASE_DEADLINE)

int __real_flock(int descriptor, int operation);
int __real_unlink(const char *path);
int __wrap_flock(int descriptor, int operation);
int __wrap_unlink(const char *path);

/** What the wrappers do: replace the lock file at the next exclusive flock, and watch unlinks of a lock file. */
typedef struct lock_meddling {
    char lock_path[620];
    int replace_at_next_lock;
    int watch_unlinks;
    int lock_unlinks;
    int unlinked_unheld;
} lock_meddling;

static lock_meddling MEDDLING;

static int is_held(const char *path) {
    int probe = open(path, O_RDONLY);
    int held;
    if (probe < 0) {
        return 0;
    }
    held = __real_flock(probe, LOCK_EX | LOCK_NB) != 0;
    close(probe);
    return held;
}

static void replace_lock_file(void) {
    char fresh[640];
    int made;
    snprintf(fresh, sizeof fresh, "%s.fresh", MEDDLING.lock_path);
    made = open(fresh, O_RDWR | O_CREAT | O_EXCL, S_IRUSR | S_IWUSR);
    CHECK(made >= 0 && fchmod(made, S_IRUSR | S_IWUSR) == 0);
    close(made);
    CHECK(rename(fresh, MEDDLING.lock_path) == 0);
}

int __wrap_flock(int descriptor, int operation) {
    if (MEDDLING.replace_at_next_lock && (operation & LOCK_EX) != 0) {
        MEDDLING.replace_at_next_lock = 0;
        replace_lock_file();
    }
    return __real_flock(descriptor, operation);
}

int __wrap_unlink(const char *path) {
    if (MEDDLING.watch_unlinks && strcmp(path, MEDDLING.lock_path) == 0) {
        MEDDLING.lock_unlinks++;
        if (!is_held(path)) {
            MEDDLING.unlinked_unheld++;
        }
    }
    return __real_unlink(path);
}

static void meddle_at(const char *endpoint) {
    memset(&MEDDLING, 0, sizeof MEDDLING);
    snprintf(MEDDLING.lock_path, sizeof MEDDLING.lock_path, "%s.lock", endpoint);
}

/**
 * The lock file is replaced between the listener opening it and locking it, as a listener closing at that moment
 * replaces it: the listener holds the file now at the path, not the one it opened.
 */
static void the_lock_counts_only_on_the_file_at_the_path(void) {
    char endpoint[600];
    weivel_standard_wire_listener *listener = NULL;
    fresh_endpoint(endpoint, sizeof endpoint);
    meddle_at(endpoint);
    MEDDLING.replace_at_next_lock = 1;
    CHECK(weivel_standard_wire_listen(endpoint, &listener, NULL) == WEIVEL_STANDARD_WIRE_DONE);
    CHECK(MEDDLING.replace_at_next_lock == 0);
    CHECK(is_held(MEDDLING.lock_path));
    weivel_standard_wire_listener_close(listener);
}

/** A closing listener unlinks its lock file while it still holds the lock, never after letting it go. */
static void the_lock_file_is_unlinked_while_its_lock_is_held(void) {
    char endpoint[600];
    weivel_standard_wire_listener *listener;
    fresh_endpoint(endpoint, sizeof endpoint);
    meddle_at(endpoint);
    listener = listen_at(endpoint);
    MEDDLING.watch_unlinks = 1;
    weivel_standard_wire_listener_close(listener);
    MEDDLING.watch_unlinks = 0;
    CHECK(MEDDLING.lock_unlinks == 1);
    CHECK(MEDDLING.unlinked_unheld == 0);
}

int main(void) {
    if (!endpoints_begin()) {
        fprintf(stderr, "wire_lock_test: no directory for the endpoints\n");
        return 2;
    }
    RUN_CASE(the_lock_counts_only_on_the_file_at_the_path);
    RUN_CASE(the_lock_file_is_unlinked_while_its_lock_is_held);
    endpoints_end();
    return check_summary("wire_lock_test");
}
