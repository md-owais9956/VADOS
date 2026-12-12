/* Sleeping locks built on wait queues: mutexes and counting semaphores. */
#include "sync.h"
#include "process.h"
#include "sched.h"
#include "panic.h"

void mutex_lock(struct mutex *m)
{
    struct process *self = process_current();
    uint64_t f = irq_save();
    if (m->owner == self && sched_started())
        panic("mutex '%s': recursive lock by pid %d", m->name ? m->name : "?", self->pid);
    while (m->owner) {
        /* Uninterruptible: a lock must be acquired; kill is handled later. */
        waitq_wait_uninterruptible(&m->waiters);
    }
    m->owner = self;
    irq_restore(f);
}

bool mutex_trylock(struct mutex *m)
{
    uint64_t f = irq_save();
    bool ok = m->owner == NULL;
    if (ok)
        m->owner = process_current();
    irq_restore(f);
    return ok;
}

void mutex_unlock(struct mutex *m)
{
    uint64_t f = irq_save();
    m->owner = NULL;
    waitq_wake_one(&m->waiters);
    irq_restore(f);
}

int sem_down(struct semaphore *s, uint64_t timeout_ms)
{
    uint64_t f = irq_save();
    while (s->count <= 0) {
        int r = waitq_wait(&s->waiters, timeout_ms);
        if (r < 0) {
            irq_restore(f);
            return r;
        }
    }
    s->count--;
    irq_restore(f);
    return 0;
}

void sem_up(struct semaphore *s)
{
    uint64_t f = irq_save();
    s->count++;
    waitq_wake_one(&s->waiters);
    irq_restore(f);
}
