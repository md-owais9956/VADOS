# Processes and scheduling

## Tasks

`struct process` (`kernel/include/process.h`) describes every task:

* **Kernel threads** — `process_create_kernel(name, entry, arg, flags)`. They
  start in `thread_trampoline` (`context.asm`), which calls `entry(arg)` and
  exits with its return value.
* **User processes** — `process_spawn_user(path, argv, tty, cwd, parent)` reads
  the ELF from the VFS, creates an address space, loads the segments, builds the
  user stack with `argc/argv`, opens fds 0–2 on the process's tty, and creates a
  kernel thread that enters ring 3 with `iretq` (`enter_usermode`).

Flags: `PROC_FLAG_USER`, `PROC_FLAG_PROTECTED` (core system tasks such as the
idle task, the reaper, the console renderer, the main shell, the GUI; `kill`
refuses them with `EPERM` / "ACCESS DENIED"), `PROC_FLAG_KILLABLE` (kernel
threads that poll `process_should_exit()` and stop cooperatively).

States: `READY`, `RUNNING`, `BLOCKED` (wait queue), `SLEEPING` (timer),
`ZOMBIE`.

Each task has a 16 KiB kernel stack with an unmapped guard page, up to 16 open
files, a current directory and a tty.

## Scheduler (`kernel/scheduler/sched.c`)

* Single run queue, round robin, **10 ms time slice** (10 PIT ticks).
* The timer IRQ charges the running task and requests a reschedule when its
  slice is used up; the switch happens at the end of the IRQ (preemption), or
  when a task blocks, sleeps, yields or exits. There are no priorities; the
  only special case is that a wake-up while the idle task runs switches away
  from idle immediately.
* `context_switch` (`kernel/arch/x86_64/context/context.asm`) saves the
  callee-saved registers and `rflags` on the old stack, stores `rsp`, loads the
  new `rsp` and returns into the new task. The TSS `RSP0` and `CR3` (when the
  address space differs) are switched by the scheduler.
* The boot context becomes **pid 0, imperial-idle**; it runs `hlt` when nothing
  else is ready and is always runnable.

Statistics: context switches, preemptions, idle and total ticks (`sched`, `ps`,
Core Monitor CPU load = 1 − idle/total over the last second).

## Sleeping and waiting

* `sched_sleep_ms(ms)` — timer-based sleep with 1 ms resolution.
* **Wait queues** — `waitq_wait(wq, timeout)` blocks interruptibly (a kill
  request wakes it with `-EINTR`); `waitq_wait_uninterruptible` is used where a
  wake-up is guaranteed (mutex acquisition).
* **Mutexes** — sleeping, owner-tracked, recursive locking panics.
* **Semaphores** — counting, with timeout.
* Data shared with interrupt handlers is protected by disabling interrupts
  (`irq_save`/`irq_restore`), which is sufficient on one CPU.

## Lifecycle

* `exit` → the task becomes a zombie with its exit code; its address space,
  files and kernel stack are released.
* `waitpid` collects a child's status (only the parent may wait).
* Detached tasks (kernel threads, orphaned processes) are freed by the
  **droid-reaper** thread.
* `kill(pid)` marks the task; user processes are terminated the next time they
  would return to ring 3 (or immediately when blocked interruptibly); killable
  kernel threads stop at their next check; protected tasks refuse.
* Ctrl+C on a tty kills its foreground user process.

## Service droids (`kernel/process/droids.c`)

Named, restartable kernel threads managed from the shell (`droid`) and the
Droid Control app. Each reports a status line and a work counter:

| Droid | Role | Autostart |
|---|---|---|
| probe | system health probe: memory and heap integrity checks | yes |
| sentry | watchdog: scheduler liveness heartbeat | yes |
| astromech | compute worker: prime number search (generates CPU load on demand) | no |
| courier | archivist: appends status reports to `/tmp/courier.log` | no |
