#include "lock.h"

#include "allocation.h"

#include <pthread.h>

struct weivel_standard_lock {
    pthread_mutex_t lock;
    pthread_cond_t condition;
};

weivel_standard_lock *weivel_standard_lock_create(void) {
    weivel_standard_lock *lock = weivel_standard_memory_allocate(sizeof *lock);
    if (lock == NULL) {
        return NULL;
    }
    if (pthread_mutex_init(&lock->lock, NULL) != 0) {
        weivel_standard_memory_release(lock);
        return NULL;
    }
    if (pthread_cond_init(&lock->condition, NULL) != 0) {
        pthread_mutex_destroy(&lock->lock);
        weivel_standard_memory_release(lock);
        return NULL;
    }
    return lock;
}

void weivel_standard_lock_destroy(weivel_standard_lock *lock) {
    if (lock != NULL) {
        pthread_cond_destroy(&lock->condition);
        pthread_mutex_destroy(&lock->lock);
        weivel_standard_memory_release(lock);
    }
}

void weivel_standard_lock_acquire(weivel_standard_lock *lock) {
    pthread_mutex_lock(&lock->lock);
}

void weivel_standard_lock_release(weivel_standard_lock *lock) {
    pthread_mutex_unlock(&lock->lock);
}

void weivel_standard_lock_wait(weivel_standard_lock *lock) {
    pthread_cond_wait(&lock->condition, &lock->lock);
}

void weivel_standard_lock_wake_waiters(weivel_standard_lock *lock) {
    pthread_cond_broadcast(&lock->condition);
}

static pthread_mutex_t once = PTHREAD_MUTEX_INITIALIZER;

void weivel_standard_once_acquire(void) {
    pthread_mutex_lock(&once);
}

void weivel_standard_once_release(void) {
    pthread_mutex_unlock(&once);
}
