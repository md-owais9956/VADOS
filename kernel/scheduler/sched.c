/*
 * Preemptive round-robin scheduler.
 *
 * Runnable tasks wait in a FIFO run queue. The timer interrupt (1 kHz)
 * charges the running task one tick; after SCHED_TIME_SLICE_MS ticks it is
 * flagged for preemption and switched out on the interrupt exit path. Tasks
 * that block or sleep leave the run queue until woken. When nothing is
 * runnable the idle task (the boot context, pid 0) halts the CPU.
 */
#include "sched.h"
#include "cpu.h"
#include "gdt.h"
#include "interrupts.h"
#include "kstring.h"
#include "log.h"
#include "panic.h"
#include "timer.h"
#include "vmm.h"

static struct process idle_proc;
static struct process *current;
static struct process *all_head;
static struct process *rq_head, *rq_tail;
static pid_t next_pid = 1;
static bool started;
static volatile bool need_resched;
static volatile int preempt_count;
static int slice_left = SCHED_TIME_SLICE_MS;
static struct sched_stats stats;

extern char boot_stack_top[];

struct process *process_current(void) { return current; }
struct process *sched_process_list(void) { return all_head; }
struct process *sched_idle_process(void) { return &idle_proc; }
bool sched_started(void) { return started; }

pid_t sched_alloc_pid(void)
{
    uint64_t f = irq_save();
    pid_t pid = next_pid++;
    irq_restore(f);
    return pid;
}

static void rq_push(struct process *p)
{
    p->next_q = NULL;
    if (rq_tail)
        rq_tail->next_q = p;
    else
        rq_head = p;
    rq_tail = p;
    stats.runnable++;
}

static struct process *rq_pop(void)
{
    struct process *p = rq_head;
    if (p) {
        rq_head = p->next_q;
        if (!rq_head)
            rq_tail = NULL;
        p->next_q = NULL;
        stats.runnable--;
    }
    return p;
}

void sched_add_process(struct process *p)
{
    uint64_t f = irq_save();
    p->next_all = all_head;
    all_head = p;
    irq_restore(f);
}

void sched_remove_process(struct process *p)
{
    uint64_t f = irq_save();
    for (struct process **pp = &all_head; *pp; pp = &(*pp)->next_all) {
        if (*pp == p) {
            *pp = p->next_all;
            break;
        }
    }
    irq_restore(f);
}

void sched_init(void)
{
    memset(&idle_proc, 0, sizeof(idle_proc));
    idle_proc.pid = 0;
    strlcpy(idle_proc.name, "imperial-idle", sizeof(idle_proc.name));
    idle_proc.state = PROC_RUNNING;
    idle_proc.flags = PROC_FLAG_PROTECTED;
    idle_proc.kstack_top = (uint64_t)boot_stack_top;
    idle_proc.detached = true;
    strlcpy(idle_proc.cwd, "/", sizeof(idle_proc.cwd));
    current = &idle_proc;
    sched_add_process(&idle_proc);
    tss_set_kernel_stack(idle_proc.kstack_top);
    klog_ok("SCHED: round-robin scheduler initialised (%d ms time slice)", SCHED_TIME_SLICE_MS);
}

void schedule(void)
{
    uint64_t f = irq_save();
    struct process *prev = current;

    if (prev->state == PROC_RUNNING) {
        prev->state = PROC_READY;
        if (prev != &idle_proc)
            rq_push(prev);
    }
    struct process *next = rq_pop();
    if (!next)
        next = &idle_proc;
    next->state = PROC_RUNNING;
    slice_left = SCHED_TIME_SLICE_MS;
    need_resched = false;

    if (next != prev) {
        current = next;
        next->switches++;
        stats.context_switches++;
        as_activate(next->as);
        tss_set_kernel_stack(next->kstack_top);
        context_switch(&prev->saved_rsp, next->saved_rsp);
        /* resumed: we are `prev` again */
    }
    irq_restore(f);
}

void sched_yield(void)
{
    schedule();
}

void sched_make_ready(struct process *p)
{
    uint64_t f = irq_save();
    if (p->state == PROC_BLOCKED || p->state == PROC_SLEEPING) {
        p->state = PROC_READY;
        p->wake_tick = 0;
        rq_push(p);
        /* Wake-ups preempt the idle task immediately for responsiveness. */
        if (current == &idle_proc)
            need_resched = true;
    }
    irq_restore(f);
}

void sched_sleep_ms(uint64_t ms)
{
    if (!started || ms == 0) {
        if (started)
            schedule();
        return;
    }
    uint64_t f = irq_save();
    current->wake_tick = timer_ticks() + ms;
    current->state = PROC_SLEEPING;
    current->wait_reason = "sleep";
    schedule();
    current->wait_reason = NULL;
    irq_restore(f);
}

/* Remove `p` from the wait queue it is blocked on (timeout or kill). */
static void unlink_from_waitq(struct process *p)
{
    struct waitq *wq = p->waiting_on;
    if (!wq)
        return;
    struct process *prev = NULL;
    for (struct process *it = wq->head; it; prev = it, it = it->next_q) {
        if (it == p) {
            if (prev)
                prev->next_q = it->next_q;
            else
                wq->head = it->next_q;
            if (wq->tail == it)
                wq->tail = prev;
            break;
        }
    }
    p->waiting_on = NULL;
    p->next_q = NULL;
}

void sched_timer_tick(void)
{
    uint64_t now = timer_ticks();
    stats.total_ticks++;
    current->cpu_ticks++;
    if (current == &idle_proc)
        stats.idle_ticks++;

    for (struct process *p = all_head; p; p = p->next_all) {
        if (p->wake_tick && p->wake_tick <= now &&
            (p->state == PROC_SLEEPING || p->state == PROC_BLOCKED)) {
            if (p->state == PROC_BLOCKED) {
                unlink_from_waitq(p);
                p->timed_out = true;
            }
            sched_make_ready(p);
        }
    }

    if (current != &idle_proc && --slice_left <= 0) {
        need_resched = true;
        stats.preemptions++;
    }
    if (current == &idle_proc && rq_head)
        need_resched = true;
}

void sched_preempt_point(void)
{
    if (started && need_resched && preempt_count == 0)
        schedule();
}

void preempt_disable(void) { __atomic_add_fetch(&preempt_count, 1, __ATOMIC_SEQ_CST); }
void preempt_enable(void)  { __atomic_sub_fetch(&preempt_count, 1, __ATOMIC_SEQ_CST); }

void sched_get_stats(struct sched_stats *out)
{
    uint64_t f = irq_save();
    *out = stats;
    irq_restore(f);
}

void sched_run_idle(void)
{
    started = true;
    klog_ok("SCHED: multitasking engaged; boot context is now the idle task");
    cpu_sti();
    for (;;) {
        if (rq_head)
            schedule();
        cpu_hlt();
    }
}

/* ---- wait queues and blocking primitives ----------------------------- */

static int waitq_block(struct waitq *wq, uint64_t timeout_ms, bool interruptible)
{
    struct process *p = current;
    uint64_t f = irq_save();
    if (interruptible && p->kill_pending) {
        irq_restore(f);
        return -EINTR;
    }
    p->next_q = NULL;
    if (wq->tail)
        wq->tail->next_q = p;
    else
        wq->head = p;
    wq->tail = p;
    p->waiting_on = wq;
    p->timed_out = false;
    p->wake_tick = timeout_ms ? timer_ticks() + timeout_ms : 0;
    p->state = PROC_BLOCKED;
    p->uninterruptible = !interruptible;
    schedule();
    p->uninterruptible = false;
    p->wake_tick = 0;
    bool timed_out = p->timed_out;
    p->timed_out = false;
    irq_restore(f);
    if (interruptible && p->kill_pending)
        return -EINTR;
    return timed_out ? -ETIMEDOUT : 0;
}

int waitq_wait(struct waitq *wq, uint64_t timeout_ms)
{
    return waitq_block(wq, timeout_ms, true);
}

void waitq_wait_uninterruptible(struct waitq *wq)
{
    waitq_block(wq, 0, false);
}

void waitq_wake_one(struct waitq *wq)
{
    uint64_t f = irq_save();
    struct process *p = wq->head;
    if (p) {
        wq->head = p->next_q;
        if (!wq->head)
            wq->tail = NULL;
        p->next_q = NULL;
        p->waiting_on = NULL;
        sched_make_ready(p);
    }
    irq_restore(f);
}

void waitq_wake_all(struct waitq *wq)
{
    uint64_t f = irq_save();
    struct process *p = wq->head;
    wq->head = wq->tail = NULL;
    while (p) {
        struct process *next = p->next_q;
        p->next_q = NULL;
        p->waiting_on = NULL;
        sched_make_ready(p);
        p = next;
    }
    irq_restore(f);
}

bool waitq_empty(const struct waitq *wq) { return wq->head == NULL; }

/* Used by process_kill(): wake a blocked/sleeping task so it notices. */
void sched_interrupt_task(struct process *p)
{
    uint64_t f = irq_save();
    if (p->state == PROC_BLOCKED && !p->uninterruptible) {
        unlink_from_waitq(p);
        sched_make_ready(p);
    } else if (p->state == PROC_SLEEPING) {
        sched_make_ready(p);
    }
    irq_restore(f);
}
