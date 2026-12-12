#ifndef WEIVEL_STANDARD_TEST_THREADS_H
#define WEIVEL_STANDARD_TEST_THREADS_H

#if !defined(_WIN32)
#define _POSIX_C_SOURCE 200809L
#endif
#if defined(__APPLE__)
/** Apple's headers hide mkdtemp and the other calls the tests use under a strict _POSIX_C_SOURCE otherwise. */
#define _DARWIN_C_SOURCE
#endif

#include <stddef.h>

#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#else
#include <pthread.h>
#endif

/** A guarded flag, so a test's threads read what another wrote. */
typedef struct guarded_flag {
#if defined(_WIN32)
    SRWLOCK lock;
#else
    pthread_mutex_t lock;
#endif
    int value;
} guarded_flag;

void flag_initialise(guarded_flag *flag);
void flag_set(guarded_flag *flag);
int flag_read(guarded_flag *flag);
void flag_destroy(guarded_flag *flag);
void sleep_milliseconds(unsigned milliseconds);
/** A monotonic clock in milliseconds, for timing how long something took. */
unsigned long long milliseconds_now(void);

/** Waits up to ten seconds for a flag another thread sets; 0 when it never was, so a test fails rather than hangs. */
int wait_for(guarded_flag *flag);

typedef void (*thread_body)(void *argument);

typedef struct started_thread {
    thread_body body;
    void *argument;
#if defined(_WIN32)
    HANDLE handle;
#else
    pthread_t handle;
#endif
} started_thread;

/** Starts `body` on a new thread; 0 when the platform would not start one. */
int thread_start(started_thread *thread, thread_body body, void *argument);
/** Starts `body` on a new thread whose stack holds `stack_bytes`, 0 meaning the platform's default. */
int thread_start_with_stack(started_thread *thread, thread_body body, void *argument, size_t stack_bytes);
void thread_join(started_thread *thread);

#endif
