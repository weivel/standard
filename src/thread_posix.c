#define _POSIX_C_SOURCE 200809L

#include "thread.h"

#include "allocation.h"

#include <pthread.h>
#include <time.h>

struct weivel_standard_thread {
    pthread_t handle;
    weivel_standard_thread_body body;
    void *argument;
};

static void *begin(void *context) {
    weivel_standard_thread *thread = context;
    thread->body(thread->argument);
    return NULL;
}

weivel_standard_thread *weivel_standard_thread_start(weivel_standard_thread_body body, void *argument,
                                                     size_t stack_bytes) {
    weivel_standard_thread *thread = weivel_standard_memory_allocate_zeroed(1, sizeof *thread);
    pthread_attr_t attributes;
    int started;
    if (thread == NULL) {
        return NULL;
    }
    thread->body = body;
    thread->argument = argument;
    if (pthread_attr_init(&attributes) != 0) {
        weivel_standard_memory_release(thread);
        return NULL;
    }
    if (stack_bytes > 0) {
        pthread_attr_setstacksize(&attributes, stack_bytes);
    }
    started = pthread_create(&thread->handle, &attributes, begin, thread) == 0;
    pthread_attr_destroy(&attributes);
    if (!started) {
        weivel_standard_memory_release(thread);
        return NULL;
    }
    return thread;
}

void weivel_standard_thread_join(weivel_standard_thread *thread) {
    if (thread == NULL) {
        return;
    }
    pthread_join(thread->handle, NULL);
    weivel_standard_memory_release(thread);
}

void weivel_standard_thread_sleep(unsigned milliseconds) {
    struct timespec wait;
    wait.tv_sec = (time_t)(milliseconds / 1000u);
    wait.tv_nsec = (long)(milliseconds % 1000u) * 1000000L;
    nanosleep(&wait, NULL);
}
