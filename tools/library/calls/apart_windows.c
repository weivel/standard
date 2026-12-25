#include "apart.h"

#include <stdio.h>
#include <stdlib.h>

#include "allocation.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

#define LOOK_EVERY_MILLISECONDS 10

/** Set in the process run apart, which is this program with the same command line, and unset before it runs anything. */
#define MARK L"WEIVEL_LIBRARY_APART"

static int is_apart(void) {
    int is_marked = GetEnvironmentVariableW(MARK, NULL, 0) > 0;
    SetEnvironmentVariableW(MARK, NULL);
    return is_marked;
}

static void run_in_child(apart_work work, void *context) {
    int answered = work(context);
    fflush(NULL);
    exit(APART_EXIT(answered));
}

/** A library that hangs must not outlive whoever watches it: the job ends with this process, and what is in it too. */
static void end_with_the_watcher(HANDLE child) {
    JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits = {0};
    HANDLE job = CreateJobObjectW(NULL, NULL);
    limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
    if (job != NULL) {
        SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits);
        AssignProcessToJobObject(job, child);
    }
}

/** This program again, its output going into `into`; NULL when it cannot be started. */
static HANDLE start_again(HANDLE into) {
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
    startup.hStdOutput = into;
    startup.hStdError = GetStdHandle(STD_ERROR_HANDLE);
    SetEnvironmentVariableW(MARK, L"1");
    is_started = CreateProcessW(program, line, NULL, NULL, TRUE, 0, NULL, NULL, &startup, &started);
    SetEnvironmentVariableW(MARK, NULL);
    weivel_standard_memory_release(line);
    if (!is_started) {
        return NULL;
    }
    end_with_the_watcher(started.hProcess);
    CloseHandle(started.hThread);
    return started.hProcess;
}

/** Passes on what waits in the pipe; 0 when nothing does. */
static int pass_on(apart_watch *watch, HANDLE from) {
    char bytes[4096];
    DWORD waiting = 0;
    DWORD length = 0;
    if (!PeekNamedPipe(from, NULL, 0, NULL, &waiting, NULL) || waiting == 0 ||
        !ReadFile(from, bytes, waiting < sizeof bytes ? waiting : (DWORD)sizeof bytes, &length, NULL)) {
        return 0;
    }
    apart_pass_on(watch, bytes, length);
    return length > 0;
}

/** @implNote It asks for the end of the process and not of the pipe, which a process the library started may hold. */
static apart_end watch_child(apart_watch *watch, HANDLE child, HANDLE from, unsigned seconds, unsigned long *code) {
    ULONGLONG heard = GetTickCount64();
    int has_ended = 0;
    while (!has_ended) {
        has_ended = WaitForSingleObject(child, LOOK_EVERY_MILLISECONDS) == WAIT_OBJECT_0;
        while (pass_on(watch, from)) {
            heard = GetTickCount64();
        }
        if (!has_ended && GetTickCount64() - heard > (ULONGLONG)seconds * 1000) {
            TerminateProcess(child, 1);
            WaitForSingleObject(child, INFINITE);
            return APART_HUNG;
        }
    }
    GetExitCodeProcess(child, code);
    return APART_ENDED;
}

apart_end apart_run(apart_work work, void *context, unsigned seconds, apart_watch *watch, unsigned long *code) {
    SECURITY_ATTRIBUTES inherited = {sizeof inherited, NULL, TRUE};
    HANDLE from = NULL;
    HANDLE into = NULL;
    HANDLE child;
    apart_end end;
    if (is_apart()) {
        run_in_child(work, context);
    }
    fflush(NULL);
    SetErrorMode(SEM_FAILCRITICALERRORS | SEM_NOGPFAULTERRORBOX);
    if (!CreatePipe(&from, &into, &inherited, 0)) {
        return APART_FAILED;
    }
    SetHandleInformation(from, HANDLE_FLAG_INHERIT, 0);
    child = start_again(into);
    CloseHandle(into);
    end = child == NULL ? APART_FAILED : watch_child(watch, child, from, seconds, code);
    if (child != NULL) {
        CloseHandle(child);
    }
    CloseHandle(from);
    return end;
}
