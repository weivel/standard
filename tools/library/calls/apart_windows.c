#define _CRT_SECURE_NO_WARNINGS

#include "apart.h"

#include <fcntl.h>
#include <io.h>
#include <stdint.h>
#include <stdlib.h>
#include <wchar.h>

#include "allocation.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define LOOK_EVERY_MILLISECONDS 10

/** How much of a library's output is still read once its process ended, since what waits in a pipe has no known end. */
#define MOST_READS_AFTER_THE_END 256

/**
 * Set in the process run apart, which is this program with the same command line, to the handles of the channels it
 * writes to, and unset before it runs anything.
 */
#define MARK L"WEIVEL_LIBRARY_APART"
#define MARK_ROOM 128

typedef struct channel_pipes {
    HANDLE from[APART_CHANNELS];
    HANDLE into[APART_CHANNELS];
} channel_pipes;

/* The process run apart. */

/** The handle is kept from what the library starts, which could write to it. */
static FILE *open_channel(unsigned long long number) {
    HANDLE handle = (HANDLE)(uintptr_t)number;
    int descriptor;
    SetHandleInformation(handle, HANDLE_FLAG_INHERIT, 0);
    descriptor = _open_osfhandle((intptr_t)handle, _O_BINARY);
    return descriptor < 0 ? NULL : _fdopen(descriptor, "wb");
}

/** 1 in the process run apart, with its channels open. */
static int is_apart(FILE **channels) {
    wchar_t mark[MARK_ROOM];
    unsigned long long told;
    unsigned long long faults;
    unsigned long long answer;
    DWORD length = GetEnvironmentVariableW(MARK, mark, MARK_ROOM);
    if (length == 0 || length >= MARK_ROOM || swscanf(mark, L"%llu %llu %llu", &told, &faults, &answer) != 3) {
        return 0;
    }
    SetEnvironmentVariableW(MARK, NULL);
    channels[APART_TOLD] = open_channel(told);
    channels[APART_FAULTS] = open_channel(faults);
    channels[APART_ANSWER] = open_channel(answer);
    return channels[APART_TOLD] != NULL && channels[APART_FAULTS] != NULL && channels[APART_ANSWER] != NULL;
}

/* The process that watches. */

static void close_all(HANDLE *handles) {
    int channel;
    for (channel = 0; channel < APART_CHANNELS; channel++) {
        if (handles[channel] != NULL) {
            CloseHandle(handles[channel]);
            handles[channel] = NULL;
        }
    }
}

static int open_pipes(channel_pipes *pipes) {
    SECURITY_ATTRIBUTES inherited = {sizeof inherited, NULL, TRUE};
    int channel;
    ZeroMemory(pipes, sizeof *pipes);
    for (channel = 0; channel < APART_CHANNELS; channel++) {
        if (!CreatePipe(&pipes->from[channel], &pipes->into[channel], &inherited, 0)) {
            close_all(pipes->from);
            close_all(pipes->into);
            return 0;
        }
        SetHandleInformation(pipes->from[channel], HANDLE_FLAG_INHERIT, 0);
    }
    return 1;
}

static void mark_with(const HANDLE *into) {
    wchar_t mark[MARK_ROOM];
    swprintf(mark, MARK_ROOM, L"%llu %llu %llu", (unsigned long long)(uintptr_t)into[APART_TOLD],
             (unsigned long long)(uintptr_t)into[APART_FAULTS], (unsigned long long)(uintptr_t)into[APART_ANSWER]);
    SetEnvironmentVariableW(MARK, mark);
}

/** A job that ends with this process, and with it everything in it, however this process went; NULL without one. */
static HANDLE make_job(void) {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {0};
    HANDLE job = CreateJobObjectW(NULL, NULL);
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (job != NULL) {
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits);
    }
    return job;
}

/** This program again in `job`, what it prints going into the library's channel; NULL when it cannot be started. */
static HANDLE start_again(const HANDLE *into, HANDLE job) {
    wchar_t program[32768];
    STARTUPINFOW startup = {0};
    PROCESS_INFORMATION started = {0};
    size_t length = wcslen(GetCommandLineW()) + 1;
    wchar_t *line = weivel_standard_memory_allocate(length * sizeof *line);
    BOOL is_started;
    DWORD named = GetModuleFileNameW(NULL, program, (DWORD)(sizeof program / sizeof *program));
    if (line == NULL || named == 0 || named == sizeof program / sizeof *program) {
        weivel_standard_memory_release(line);
        return NULL;
    }
    CopyMemory(line, GetCommandLineW(), length * sizeof *line);
    startup.cb = sizeof startup;
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = into[APART_LIBRARY];
    startup.hStdError = into[APART_LIBRARY];
    mark_with(into);
    is_started = CreateProcessW(program, line, NULL, NULL, TRUE, CREATE_SUSPENDED, NULL, NULL, &startup, &started);
    SetEnvironmentVariableW(MARK, NULL);
    weivel_standard_memory_release(line);
    if (!is_started) {
        return NULL;
    }
    AssignProcessToJobObject(job, started.hProcess);
    ResumeThread(started.hThread);
    CloseHandle(started.hThread);
    return started.hProcess;
}

/** Hears once what waits in each pipe: 0 when nothing does, 1 for a library's output alone, 2 when the work goes on. */
static int hear(apart_watch *watch, const HANDLE *from) {
    int heard = 0;
    int channel;
    for (channel = 0; channel < APART_CHANNELS; channel++) {
        char bytes[4096];
        DWORD waiting = 0;
        DWORD length = 0;
        if (PeekNamedPipe(from[channel], NULL, 0, NULL, &waiting, NULL) && waiting > 0 &&
            ReadFile(from[channel], bytes, waiting < sizeof bytes ? waiting : (DWORD)sizeof bytes, &length, NULL) &&
            length > 0) {
            int goes_on = apart_hear(watch, (apart_channel)channel, bytes, length);
            heard = goes_on || heard == 2 ? 2 : 1;
        }
    }
    return heard;
}

static void end_everything(HANDLE job, HANDLE child) {
    if (!TerminateJobObject(job, 1)) {
        TerminateProcess(child, 1);
    }
    WaitForSingleObject(child, INFINITE);
}

/** @implNote It asks for the end of the process and not of a pipe, which a process the library started may hold. */
static apart_end watch_child(apart_watch *watch, HANDLE child, HANDLE job, const HANDLE *from, unsigned seconds,
                             unsigned long *code) {
    ULONGLONG heard = GetTickCount64();
    DWORD wait = 0;
    int left = MOST_READS_AFTER_THE_END;
    while (WaitForSingleObject(child, wait) != WAIT_OBJECT_0) {
        int came = hear(watch, from);
        heard = came == 2 ? GetTickCount64() : heard;
        wait = came == 0 ? LOOK_EVERY_MILLISECONDS : 0;
        if (GetTickCount64() - heard > (ULONGLONG)seconds * 1000) {
            end_everything(job, child);
            return APART_HUNG;
        }
    }
    GetExitCodeProcess(child, code);
    end_everything(job, child);
    while (hear(watch, from) != 0 && left > 0) {
        left--;
    }
    return APART_ENDED;
}

apart_end apart_run(apart_work work, void *context, unsigned seconds, apart_watch *watch, unsigned long *code) {
    FILE *channels[APART_CHANNELS] = {NULL};
    channel_pipes pipes;
    HANDLE job;
    HANDLE child;
    apart_end end;
    if (is_apart(channels)) {
        apart_work_here(work, context, channels);
    }
    fflush(NULL);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (!open_pipes(&pipes)) {
        return APART_FAILED;
    }
    job = make_job();
    child = start_again(pipes.into, job);
    close_all(pipes.into);
    end = child == NULL ? APART_FAILED : watch_child(watch, child, job, pipes.from, seconds, code);
    if (child != NULL) {
        CloseHandle(child);
    }
    if (job != NULL) {
        CloseHandle(job);
    }
    close_all(pipes.from);
    return end;
}
