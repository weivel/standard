#ifndef WEIVEL_STANDARD_THREAD_H
#define WEIVEL_STANDARD_THREAD_H

/**
 * @file
 * A thread with a stack of a chosen size, one implementation per platform, as the lock is split: what the wire
 * driver runs its readers, writers, drain, timer and pool on. Allocated through allocation.h.
 */

#include <stddef.h>

typedef struct weivel_standard_thread weivel_standard_thread;

typedef void (*weivel_standard_thread_body)(void *argument);

/** Starts `body` on a new thread with a stack of `stack_bytes`, 0 for the platform's default; NULL when it cannot. */
weivel_standard_thread *weivel_standard_thread_start(weivel_standard_thread_body body, void *argument,
                                                     size_t stack_bytes);

/** Waits for the thread to return and frees it. */
void weivel_standard_thread_join(weivel_standard_thread *thread);

void weivel_standard_thread_sleep(unsigned milliseconds);

#endif
