#define _POSIX_C_SOURCE 200809L

#include "apart.h"

#include <fcntl.h>
#include <poll.h>
#include <signal.h>
#include <stdlib.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <time.h>
#include <unistd.h>

#define LOOK_EVERY_MILLISECONDS 10

/** How much of a library's output is still read once its process ended, since one it started may print without end. */
#define MOST_READS_AFTER_THE_END 256

typedef struct channel_pipes {
    int from[APART_CHANNELS];
    int into[APART_CHANNELS];
} channel_pipes;

static double seconds_now(void) {
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (double)now.tv_sec + (double)now.tv_nsec / 1e9;
}

static void close_all(int *descriptors) {
    int channel;
    for (channel = 0; channel < APART_CHANNELS; channel++) {
        if (descriptors[channel] >= 0) {
            close(descriptors[channel]);
            descriptors[channel] = -1;
        }
    }
}

static int open_pipes(channel_pipes *pipes) {
    int channel;
    for (channel = 0; channel < APART_CHANNELS; channel++) {
        pipes->from[channel] = pipes->into[channel] = -1;
    }
    for (channel = 0; channel < APART_CHANNELS; channel++) {
        int ends[2];
        if (pipe(ends) != 0) {
            close_all(pipes->from);
            close_all(pipes->into);
            return 0;
        }
        pipes->from[channel] = ends[0];
        pipes->into[channel] = ends[1];
    }
    return 1;
}

static void run_in_child(apart_work work, void *context, channel_pipes *pipes) {
    FILE *channels[APART_CHANNELS] = {NULL};
    int channel;
    setpgid(0, 0);
    dup2(pipes->into[APART_LIBRARY], STDOUT_FILENO);
    dup2(pipes->into[APART_LIBRARY], STDERR_FILENO);
    close_all(pipes->from);
    close(pipes->into[APART_LIBRARY]);
    for (channel = 0; channel < APART_CHANNELS; channel++) {
        if (channel != APART_LIBRARY) {
            fcntl(pipes->into[channel], F_SETFD, FD_CLOEXEC);
            channels[channel] = fdopen(pipes->into[channel], "w");
            if (channels[channel] == NULL) {
                _exit(1);
            }
        }
    }
    apart_work_here(work, context, channels);
}

/**
 * A process that ends the child and all it started once this one is gone, however it went: the pipe it waits on is held
 * open by this one alone. It stands in a group of its own, so an interrupt at the terminal does not end it first.
 */
static pid_t start_keeper(pid_t child, const int *alive) {
    pid_t keeper = fork();
    if (keeper == 0) {
        char byte;
        setpgid(0, 0);
        close(alive[1]);
        while (read(alive[0], &byte, 1) > 0) {
        }
        kill(-child, SIGKILL);
        _exit(0);
    }
    return keeper;
}

static void end_keeper(pid_t keeper) {
    if (keeper > 0) {
        kill(keeper, SIGKILL);
        waitpid(keeper, NULL, 0);
    }
}

/** Hears once what waits in each pipe: 0 when nothing does, 1 for a library's output alone, 2 when the work goes on. */
static int hear(apart_watch *watch, const int *from, int wait) {
    struct pollfd waited[APART_CHANNELS];
    int heard = 0;
    int channel;
    for (channel = 0; channel < APART_CHANNELS; channel++) {
        waited[channel].fd = from[channel];
        waited[channel].events = POLLIN;
        waited[channel].revents = 0;
    }
    if (poll(waited, APART_CHANNELS, wait) <= 0) {
        return 0;
    }
    for (channel = 0; channel < APART_CHANNELS; channel++) {
        char bytes[4096];
        ssize_t length = (waited[channel].revents & POLLIN) != 0 ? read(from[channel], bytes, sizeof bytes) : 0;
        if (length > 0) {
            int goes_on = apart_hear(watch, (apart_channel)channel, bytes, (size_t)length);
            heard = goes_on || heard == 2 ? 2 : 1;
        }
    }
    return heard;
}

/** @implNote It asks for the end of the process and not of a pipe, which a process the library started may hold. */
static apart_end watch_child(apart_watch *watch, pid_t child, const int *from, unsigned seconds, unsigned long *code) {
    double heard = seconds_now();
    int status = 0;
    int left = MOST_READS_AFTER_THE_END;
    while (waitpid(child, &status, WNOHANG) != child) {
        if (hear(watch, from, LOOK_EVERY_MILLISECONDS) == 2) {
            heard = seconds_now();
        }
        if (seconds_now() - heard > seconds) {
            kill(-child, SIGKILL);
            waitpid(child, &status, 0);
            return APART_HUNG;
        }
    }
    kill(-child, SIGKILL);
    while (hear(watch, from, 0) != 0 && left > 0) {
        left--;
    }
    *code = WIFEXITED(status) ? (unsigned long)WEXITSTATUS(status) : (unsigned long)WTERMSIG(status);
    return APART_ENDED;
}

static apart_end watch_and_keep(apart_watch *watch, pid_t child, const int *from, unsigned seconds,
                                unsigned long *code) {
    int alive[2];
    pid_t keeper;
    apart_end end;
    setpgid(child, child);
    if (pipe(alive) != 0) {
        kill(-child, SIGKILL);
        waitpid(child, NULL, 0);
        return APART_FAILED;
    }
    keeper = start_keeper(child, alive);
    end = watch_child(watch, child, from, seconds, code);
    end_keeper(keeper);
    close(alive[0]);
    close(alive[1]);
    return end;
}

apart_end apart_run(apart_work work, void *context, unsigned seconds, apart_watch *watch, unsigned long *code) {
    channel_pipes pipes;
    pid_t child;
    apart_end end;
    fflush(NULL);
    if (!open_pipes(&pipes)) {
        return APART_FAILED;
    }
    child = fork();
    if (child == 0) {
        run_in_child(work, context, &pipes);
    }
    close_all(pipes.into);
    end = child < 0 ? APART_FAILED : watch_and_keep(watch, child, pipes.from, seconds, code);
    close_all(pipes.from);
    return end;
}
