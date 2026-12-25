#include "lock.h"

#include "allocation.h"

#define WIN32_LEAN_AND_MEAN
#include <windows.h>

struct weivel_standard_lock {
    SRWLOCK lock;
    CONDITION_VARIABLE condition;
};

weivel_standard_lock *weivel_standard_lock_create(void) {
    weivel_standard_lock *lock = weivel_standard_memory_allocate(sizeof *lock);
    if (lock != NULL) {
        InitializeSRWLock(&lock->lock);
        InitializeConditionVariable(&lock->condition);
    }
    return lock;
}

void weivel_standard_lock_destroy(weivel_standard_lock *lock) {
    weivel_standard_memory_release(lock);
}

void weivel_standard_lock_acquire(weivel_standard_lock *lock) {
    AcquireSRWLockExclusive(&lock->lock);
}

void weivel_standard_lock_release(weivel_standard_lock *lock) {
    ReleaseSRWLockExclusive(&lock->lock);
}

void weivel_standard_lock_wait(weivel_standard_lock *lock) {
    SleepConditionVariableSRW(&lock->condition, &lock->lock, INFINITE, 0);
}

void weivel_standard_lock_wake_waiters(weivel_standard_lock *lock) {
    WakeAllConditionVariable(&lock->condition);
}

static SRWLOCK once = SRWLOCK_INIT;

void weivel_standard_once_acquire(void) {
    AcquireSRWLockExclusive(&once);
}

void weivel_standard_once_release(void) {
    ReleaseSRWLockExclusive(&once);
}
