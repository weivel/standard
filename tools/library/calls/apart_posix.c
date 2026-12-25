#define _POSIX_C_SOURCE 200809L

#include "apart.h"

#include <poll.h>
#include <signal.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#if defined(__linux__)
#include <sys/prctl.h>
#endif

#define LOOK_EVERY_MILLISECONDS 10

static double seconds_now(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
}

/** A library that hangs must not outlive whoever watches it. */
static void end_with_the_watcher(void) {
#if defined(__linux__)
    prctl(PR_SET_PDEATHSIG, SIGKILL);
#endif
}

static void run_in_child(apart_work work, void *context, const int *ends) {
    int answered;
    end_with_the_watcher();
    dup2(ends[1], STDOUT_FILENO);
    close(ends[0]);
    close(ends[1]);
    answered = work(context);
    fflush(NULL);
    exit(APART_EXIT(answered));
}

/** Passes on what waits in the pipe; 0 when nothing does. */
static int pass_on(apart_watch *watch, int from) {
    char bytes[4096];
    struct pollfd waited = {from, POLLIN, 0};
    ssize_t length = poll(&waited, 1, LOOK_EVERY_MILLISECONDS) > 0 ? read(from, bytes, sizeof bytes) : 0;
    if (length > 0) {
        apart_pass_on(watch, bytes, (size_t)length);
    }
    return length > 0;
}

/** @implNote It asks for the end of the process and not of the pipe, which a process the library started may hold. */
static apart_end watch_child(apart_watch *watch, pid_t child, int from, unsigned seconds, unsigned long *code) {
    double heard = seconds_now();
    int status = 0;
    int has_ended = 0;
    while (!has_ended) {
        has_ended = waitpid(child, &status, WNOHANG) == child;
        while (pass_on(watch, from)) {
            heard = seconds_now();
        }
        if (!has_ended && seconds_now() - heard > seconds) {
            kill(child, SIGKILL);
            waitpid(child, &status, 0);
            return APART_HUNG;
        }
    }
    *code = WIFEXITED(status) ? (unsigned long)WEXITSTATUS(status) : (unsigned long)WTERMSIG(status);
    return APART_ENDED;
}

apart_end apart_run(apart_work work, void *context, unsigned seconds, apart_watch *watch, unsigned long *code) {
    int ends[2];
    pid_t child;
    apart_end end;
    fflush(NULL);
    if (pipe(ends) != 0) {
        return APART_FAILED;
    }
    child = fork();
    if (child == 0) {
        run_in_child(work, context, ends);
    }
    close(ends[1]);
    end = child < 0 ? APART_FAILED : watch_child(watch, child, ends[0], seconds, code);
    close(ends[0]);
    return end;
}
