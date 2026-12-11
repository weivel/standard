#include "thread.h"

#include "allocation.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

struct weivel_standard_thread {
    HANDLE handle;
    weivel_standard_thread_body body;
    void *argument;
};

static DWORD WINAPI begin(LPVOID context) {
    weivel_standard_thread *thread = context;
    thread->body(thread->argument);
    return 0;
}

weivel_standard_thread *weivel_standard_thread_start(weivel_standard_thread_body body, void *argument,
                                                     size_t stack_bytes) {
    weivel_standard_thread *thread = weivel_standard_memory_allocate_zeroed(1, sizeof *thread);
    if (thread == NULL) {
        return NULL;
    }
    thread->body = body;
    thread->argument = argument;
    thread->handle = CreateThread(NULL, stack_bytes, begin, thread, STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    if (thread->handle == NULL) {
        weivel_standard_memory_release(thread);
        return NULL;
    }
    return thread;
}

void weivel_standard_thread_join(weivel_standard_thread *thread) {
    if (thread == NULL) {
        return;
    }
    WaitForSingleObject(thread->handle, INFINITE);
    CloseHandle(thread->handle);
    weivel_standard_memory_release(thread);
}

void weivel_standard_thread_sleep(unsigned milliseconds) {
    Sleep(milliseconds);
}
