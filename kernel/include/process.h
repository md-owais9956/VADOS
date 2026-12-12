#ifndef VADOS_PROCESS_H
#define VADOS_PROCESS_H

#include "types.h"
#include "sync.h"
#include "abi/vados_abi.h"

enum proc_state {
    PROC_READY = 0,
    PROC_RUNNING,
    PROC_BLOCKED,
    PROC_SLEEPING,
    PROC_ZOMBIE,
};

#define PROC_FLAG_USER       (1u << 0)  /* runs ring-3 code in its own address space */
#define PROC_FLAG_PROTECTED  (1u << 1)  /* core system task: cannot be killed */
#define PROC_FLAG_KILLABLE   (1u << 2)  /* kernel thread honours cooperative kill */

#define MAX_FDS 16
#define KSTACK_PAGES 4                   /* 16 KiB kernel stack + guard page */
#define PROC_NAME_MAX 32

struct file;
struct tty;
struct address_space;
struct interrupt_frame;

struct process {
    pid_t pid;
    pid_t ppid;
    char name[PROC_NAME_MAX];
    enum proc_state state;
    uint32_t flags;

    /* execution context */
    uint64_t saved_rsp;
    uint64_t kstack_base;           /* includes the unmapped guard page */
    uint64_t kstack_top;
    struct address_space *as;       /* NULL for kernel threads */

    /* scheduling */
    uint64_t wake_tick;             /* SLEEPING/BLOCKED with timeout: wake time */
    bool timed_out;
    bool uninterruptible;
    struct waitq *waiting_on;
    const char *wait_reason;
    uint64_t cpu_ticks;
    uint64_t start_ms;
    uint64_t switches;

    /* lifecycle */
    int exit_code;
    bool kill_pending;
    bool detached;                  /* reaped automatically when it exits */

    /* resources */
    struct file *fds[MAX_FDS];
    struct tty *tty;
    char cwd[VADOS_PATH_MAX];

    /* kernel thread entry */
    int (*entry)(void *);
    void *arg;

    /* user-mode entry state (set by process_spawn_user) */
    uint64_t user_entry, user_rsp, user_arg0, user_arg1;
    uint64_t user_image_bytes;

    struct process *next_all;       /* global process list */
    struct process *next_q;         /* run queue or wait queue link */
};

/* Thread creation. Kernel threads start in `entry(arg)`; returning from it
 * exits the thread with that return value. */
struct process *process_create_kernel(const char *name, int (*entry)(void *), void *arg, uint32_t flags);

/* Load an ELF executable from the VFS and start it in ring 3.
 * Returns the new pid or -errno. */
pid_t process_spawn_user(const char *path, int argc, char *const argv[], struct tty *tty,
                         const char *cwd, pid_t parent);

NORETURN void process_exit(int code);
int process_kill(pid_t pid);
/* Wait for a child (or any process when `pid` > 0 and caller is the kernel)
 * to exit; returns its pid and stores the exit code. */
pid_t process_wait(pid_t pid, int *exit_code);

struct process *process_current(void);
struct process *process_find(pid_t pid);
/* Called on a fault from ring 3: report and terminate the current process. */
NORETURN void process_fault(struct interrupt_frame *f);
void process_return_to_user_check(void);
/* Cooperative cancellation point for killable kernel threads. */
bool process_should_exit(void);

/* Iterate processes (for ps / Fleet Operations). Fills up to `max` entries. */
size_t process_snapshot(struct vados_procinfo *out, size_t max);
const char *proc_state_name(enum proc_state s);
uint64_t process_count(void);

#endif
