#ifndef WEIVEL_STANDARD_LOCK_H
#define WEIVEL_STANDARD_LOCK_H

/**
 * A non-recursive lock with one condition to wait on, one implementation per platform, as the file module is split.
 * Allocated through allocation.h.
 */
typedef struct weivel_standard_lock weivel_standard_lock;

/** NULL when memory or the platform runs out. */
weivel_standard_lock *weivel_standard_lock_create(void);
void weivel_standard_lock_destroy(weivel_standard_lock *lock);
void weivel_standard_lock_acquire(weivel_standard_lock *lock);
void weivel_standard_lock_release(weivel_standard_lock *lock);

/** Releases the lock, waits until woken, and takes it again; the caller holds it and rechecks what it waited for. */
void weivel_standard_lock_wait(weivel_standard_lock *lock);

/** Wakes every thread waiting on the lock's condition. */
void weivel_standard_lock_wake_waiters(weivel_standard_lock *lock);

/** The one lock that is never made, for what a library makes once and keeps. */
void weivel_standard_once_acquire(void);
void weivel_standard_once_release(void);

/** @implNote MSVC spells C11's thread storage its own way in C. */
#if defined(_MSC_VER)
#define WEIVEL_STANDARD_THREAD_LOCAL __declspec(thread)
#else
#define WEIVEL_STANDARD_THREAD_LOCAL _Thread_local
#endif

#endif
