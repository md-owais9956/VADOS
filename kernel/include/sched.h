#ifndef VADOS_SCHED_H
#define VADOS_SCHED_H

#include "types.h"
#include "process.h"

#define SCHED_TIME_SLICE_MS 10

void sched_init(void);
/* Enable interrupts and turn the boot context into the idle task. */
NORETURN void sched_run_idle(void);
bool sched_started(void);

/* Pick the next runnable task and switch to it. */
void schedule(void);
void sched_yield(void);
/* Make a blocked/sleeping task runnable. */
void sched_make_ready(struct process *p);
void sched_sleep_ms(uint64_t ms);

/* Timer interrupt hook: accounting, wake-ups, time-slice expiry. */
void sched_timer_tick(void);
/* Called on the IRQ exit path; may switch tasks. */
void sched_preempt_point(void);
void preempt_disable(void);
void preempt_enable(void);

/* internal: process list management shared with process.c */
void sched_add_process(struct process *p);
void sched_remove_process(struct process *p);
struct process *sched_process_list(void);
struct process *sched_idle_process(void);
pid_t sched_alloc_pid(void);

struct sched_stats {
    uint64_t context_switches;
    uint64_t preemptions;
    uint64_t idle_ticks;
    uint64_t total_ticks;
    uint64_t runnable;
};
void sched_get_stats(struct sched_stats *out);

/* arch: switch kernel stacks (context.asm) */
void context_switch(uint64_t *save_rsp, uint64_t new_rsp);
void thread_trampoline(void);
NORETURN void enter_usermode(uint64_t rip, uint64_t rsp, uint64_t arg0, uint64_t arg1);

#endif
