/*
 * Synchronisation primitives.
 *
 * VADOS currently runs on one CPU, so a spinlock reduces to "disable
 * interrupts" (which also prevents preemption). The API still pairs every
 * acquire with a release so the code is ready for SMP, where the lock word
 * would be spun on.
 */
#ifndef VADOS_SYNC_H
#define VADOS_SYNC_H

#include "types.h"
#include "cpu.h"

struct process;

typedef struct {
    volatile uint32_t locked;
    uint64_t saved_flags;
} spinlock_t;

#define SPINLOCK_INIT { 0, 0 }

static inline void spin_lock(spinlock_t *l)
{
    uint64_t f = irq_save();
    while (__atomic_exchange_n(&l->locked, 1, __ATOMIC_ACQUIRE))
        cpu_pause();
    l->saved_flags = f;
}

static inline void spin_unlock(spinlock_t *l)
{
    uint64_t f = l->saved_flags;
    __atomic_store_n(&l->locked, 0, __ATOMIC_RELEASE);
    irq_restore(f);
}

/* FIFO queue of blocked tasks. */
struct waitq {
    struct process *head, *tail;
};
#define WAITQ_INIT { NULL, NULL }

/* Block the current task on `wq`. Must be called with interrupts disabled
 * (after checking the wake-up condition). Returns 0 when woken, -EINTR when a
 * kill is pending, -ETIMEDOUT when `timeout_ms` (0 = forever) elapsed. */
int waitq_wait(struct waitq *wq, uint64_t timeout_ms);
void waitq_wait_uninterruptible(struct waitq *wq);
void waitq_wake_one(struct waitq *wq);
void waitq_wake_all(struct waitq *wq);
bool waitq_empty(const struct waitq *wq);

struct mutex {
    struct process *owner;
    struct waitq waiters;
    const char *name;
};
#define MUTEX_INIT(n) { NULL, WAITQ_INIT, n }
void mutex_lock(struct mutex *m);
bool mutex_trylock(struct mutex *m);
void mutex_unlock(struct mutex *m);

struct semaphore {
    int64_t count;
    struct waitq waiters;
};
#define SEMAPHORE_INIT(n) { n, WAITQ_INIT }
int  sem_down(struct semaphore *s, uint64_t timeout_ms);
void sem_up(struct semaphore *s);

#endif
