#include "test_threads.h"

#if !defined(_WIN32)
#include <time.h>
#endif

void flag_initialise(guarded_flag *flag) {
#if defined(_WIN32)
    InitializeSRWLock(&flag->lock);
#else
    pthread_mutex_init(&flag->lock, NULL);
#endif
    flag->value = 0;
}

void flag_set(guarded_flag *flag) {
#if defined(_WIN32)
    AcquireSRWLockExclusive(&flag->lock);
    flag->value = 1;
    ReleaseSRWLockExclusive(&flag->lock);
#else
    pthread_mutex_lock(&flag->lock);
    flag->value = 1;
    pthread_mutex_unlock(&flag->lock);
#endif
}

int flag_read(guarded_flag *flag) {
    int value;
#if defined(_WIN32)
    AcquireSRWLockExclusive(&flag->lock);
    value = flag->value;
    ReleaseSRWLockExclusive(&flag->lock);
#else
    pthread_mutex_lock(&flag->lock);
    value = flag->value;
    pthread_mutex_unlock(&flag->lock);
#endif
    return value;
}

void flag_destroy(guarded_flag *flag) {
#if defined(_WIN32)
    (void)flag;
#else
    pthread_mutex_destroy(&flag->lock);
#endif
}

void sleep_milliseconds(unsigned milliseconds) {
#if defined(_WIN32)
    Sleep(milliseconds);
#else
    struct timespec pause = {(time_t)(milliseconds / 1000), (long)(milliseconds % 1000) * 1000000L};
    nanosleep(&pause, NULL);
#endif
}

unsigned long long milliseconds_now(void) {
#if defined(_WIN32)
    return (unsigned long long)GetTickCount64();
#else
    struct timespec now;
    clock_gettime(CLOCK_MONOTONIC, &now);
    return (unsigned long long)now.tv_sec * 1000ull + (unsigned long long)now.tv_nsec / 1000000ull;
#endif
}

int wait_for(guarded_flag *flag) {
    unsigned waited;
    for (waited = 0; waited < 10000; waited++) {
        if (flag_read(flag)) {
            return 1;
        }
        sleep_milliseconds(1);
    }
    return 0;
}

#if defined(_WIN32)
static DWORD WINAPI run_thread(LPVOID started) {
    ((started_thread *)started)->body(((started_thread *)started)->argument);
    return 0;
}
#else
static void *run_thread(void *started) {
    ((started_thread *)started)->body(((started_thread *)started)->argument);
    return NULL;
}
#endif

int thread_start(started_thread *thread, thread_body body, void *argument) {
    return thread_start_with_stack(thread, body, argument, 0);
}

int thread_start_with_stack(started_thread *thread, thread_body body, void *argument, size_t stack_bytes) {
    thread->body = body;
    thread->argument = argument;
#if defined(_WIN32)
    thread->handle = CreateThread(NULL, stack_bytes, run_thread, thread,
                                  stack_bytes == 0 ? 0 : STACK_SIZE_PARAM_IS_A_RESERVATION, NULL);
    return thread->handle != NULL;
#else
    {
        pthread_attr_t attributes;
        int started;
        pthread_attr_init(&attributes);
        if (stack_bytes != 0) {
            pthread_attr_setstacksize(&attributes, stack_bytes);
        }
        started = pthread_create(&thread->handle, &attributes, run_thread, thread) == 0;
        pthread_attr_destroy(&attributes);
        return started;
    }
#endif
}

void thread_join(started_thread *thread) {
#if defined(_WIN32)
    WaitForSingleObject(thread->handle, INFINITE);
    CloseHandle(thread->handle);
#else
    pthread_join(thread->handle, NULL);
#endif
}
