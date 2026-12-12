/*
 * Process lifecycle: creation, ring-3 entry, termination, kill and reaping.
 *
 * Every task (kernel thread or user process) owns a 16 KiB kernel stack with
 * an unmapped guard page below it, so a kernel stack overflow faults instead
 * of silently corrupting a neighbour. User processes additionally own an
 * address space whose lower half is private and whose upper half is the
 * shared kernel (mapped supervisor-only).
 */
#include "process.h"
#include "sched.h"
#include "elf.h"
#include "heap.h"
#include "interrupts.h"
#include "kstring.h"
#include "kprintf.h"
#include "log.h"
#include "panic.h"
#include "timer.h"
#include "tty.h"
#include "vfs.h"
#include "vmm.h"
#include "cpu.h"

static struct waitq exit_wq = WAITQ_INIT;      /* signalled whenever a task exits */
static struct semaphore reaper_sem = SEMAPHORE_INIT(0);

void sched_interrupt_task(struct process *p);

const char *proc_state_name(enum proc_state s)
{
    static const char *const names[] = { "READY", "RUNNING", "BLOCKED", "SLEEPING", "ZOMBIE" };
    return (unsigned)s < ARRAY_SIZE(names) ? names[s] : "?";
}

struct process *process_find(pid_t pid)
{
    uint64_t f = irq_save();
    struct process *p = sched_process_list();
    while (p && p->pid != pid)
        p = p->next_all;
    irq_restore(f);
    return p;
}

uint64_t process_count(void)
{
    uint64_t n = 0;
    uint64_t f = irq_save();
    for (struct process *p = sched_process_list(); p; p = p->next_all)
        n++;
    irq_restore(f);
    return n;
}

/* Entered via thread_trampoline with interrupts disabled. */
NORETURN void process_thread_start(int (*entry)(void *), void *arg);
void process_thread_start(int (*entry)(void *), void *arg)
{
    cpu_sti();
    int code = entry(arg);
    process_exit(code);
}

static struct process *alloc_process(const char *name, uint32_t flags)
{
    struct process *p = kzalloc(sizeof(*p));
    if (!p)
        return NULL;
    /* kernel stack: KSTACK_PAGES mapped pages above one unmapped guard page */
    void *stack = vmm_alloc_kernel_pages(KSTACK_PAGES + 1);
    if (!stack) {
        kfree(p);
        return NULL;
    }
    uint64_t guard = pt_unmap(vmm_kernel_pml4(), (uint64_t)stack);
    if (guard)
        pmm_free_page(guard);

    p->kstack_base = (uint64_t)stack;
    p->kstack_top = (uint64_t)stack + (KSTACK_PAGES + 1) * PAGE_SIZE;
    p->pid = sched_alloc_pid();
    struct process *cur = process_current();
    p->ppid = cur ? cur->pid : 0;
    p->flags = flags;
    p->state = PROC_BLOCKED; /* not runnable until fully built */
    p->start_ms = timer_ms();
    strlcpy(p->name, name, sizeof(p->name));
    strlcpy(p->cwd, cur && cur->cwd[0] ? cur->cwd : "/", sizeof(p->cwd));
    p->tty = cur ? cur->tty : NULL;
    return p;
}

static void prepare_initial_stack(struct process *p, int (*entry)(void *), void *arg)
{
    /* Layout consumed by context_switch: rflags, r15, r14, r13, r12, rbx,
     * rbp, return address (thread_trampoline). r12/r13 carry entry/arg. */
    uint64_t *sp = (uint64_t *)p->kstack_top;
    *--sp = (uint64_t)thread_trampoline;
    *--sp = 0;                  /* rbp */
    *--sp = 0;                  /* rbx */
    *--sp = (uint64_t)entry;    /* r12 */
    *--sp = (uint64_t)arg;      /* r13 */
    *--sp = 0;                  /* r14 */
    *--sp = 0;                  /* r15 */
    *--sp = 0x002;              /* rflags: IF clear until the trampoline */
    p->saved_rsp = (uint64_t)sp;
}

static void free_process(struct process *p)
{
    vmm_free_kernel_pages((void *)p->kstack_base, KSTACK_PAGES + 1);
    kfree(p);
}

struct process *process_create_kernel(const char *name, int (*entry)(void *), void *arg, uint32_t flags)
{
    struct process *p = alloc_process(name, flags & ~PROC_FLAG_USER);
    if (!p)
        return NULL;
    p->entry = entry;
    p->arg = arg;
    p->detached = true;
    prepare_initial_stack(p, entry, arg);
    sched_add_process(p);
    sched_make_ready(p);
    return p;
}

/* ---- user processes --------------------------------------------------- */

static int user_bootstrap(void *arg)
{
    UNUSED(arg);
    struct process *p = process_current();
    /* The scheduler already loaded our CR3 and TSS.rsp0. */
    enter_usermode(p->user_entry, p->user_rsp, p->user_arg0, p->user_arg1);
}

/* Copy argv onto the new user stack:
 *   [strings ...][padding][argv[0..argc-1], NULL]  <- rsp points at argv[] */
static bool setup_user_stack(struct process *p, int argc, char *const argv[])
{
    struct address_space *as = p->as;
    uint64_t stack_bottom = USER_STACK_TOP - USER_STACK_PAGES * PAGE_SIZE;
    for (uint64_t v = stack_bottom; v < USER_STACK_TOP; v += PAGE_SIZE)
        if (!as_map_user_page(as, v, PTE_WRITE | PTE_NX, NULL))
            return false;

    if (argc > 32)
        argc = 32;
    uint64_t sp = USER_STACK_TOP;
    uint64_t ptrs[33];
    for (int i = argc - 1; i >= 0; i--) {
        size_t len = strlen(argv[i]) + 1;
        if (len > 256)
            len = 256;
        sp -= len;
        /* write through the direct map: the stack pages are private to `as` */
        for (size_t k = 0; k < len; k++) {
            char *dst = as_user_to_kernel(as, sp + k);
            *dst = (k == len - 1) ? 0 : argv[i][k];
        }
        ptrs[i] = sp;
    }
    ptrs[argc] = 0;
    sp = ALIGN_DOWN(sp, 16);
    sp -= (uint64_t)(argc + 1) * 8;
    sp = ALIGN_DOWN(sp, 16);
    for (int i = 0; i <= argc; i++) {
        uint64_t *slot = as_user_to_kernel(as, sp + (uint64_t)i * 8);
        *slot = ptrs[i];
    }
    p->user_arg0 = (uint64_t)argc;
    p->user_arg1 = sp;
    p->user_rsp = sp - 8; /* as if a call pushed a return address: rsp%16 == 8 */
    return true;
}

pid_t process_spawn_user(const char *path, int argc, char *const argv[], struct tty *tty,
                         const char *cwd, pid_t parent)
{
    void *image = NULL;
    size_t image_size = 0;
    int err = vfs_read_file(path, cwd, &image, &image_size, 8 * 1024 * 1024);
    if (err < 0)
        return err;

    const char *base = strrchr(path, '/');
    base = base ? base + 1 : path;
    struct process *p = alloc_process(base, PROC_FLAG_USER | PROC_FLAG_KILLABLE);
    if (!p) {
        kfree(image);
        return -ENOMEM;
    }
    p->as = as_create();
    if (!p->as) {
        kfree(image);
        free_process(p);
        return -ENOMEM;
    }

    uint64_t entry, brk;
    err = elf_load(p->as, image, image_size, &entry, &brk);
    kfree(image);
    if (err < 0 || !setup_user_stack(p, argc, argv)) {
        as_destroy(p->as);
        free_process(p);
        return err < 0 ? err : -ENOMEM;
    }
    p->as->brk_start = p->as->brk = MAX(brk, USER_HEAP_BASE);
    p->user_entry = entry;
    p->user_image_bytes = image_size;
    p->tty = tty;
    p->ppid = parent;
    p->detached = parent <= 0;
    strlcpy(p->cwd, cwd ? cwd : "/", sizeof(p->cwd));

    /* stdin/stdout/stderr -> the controlling terminal */
    for (int fd = 0; fd < 3; fd++) {
        if (vfs_open("/dev/tty", fd == 0 ? O_RDONLY : O_WRONLY, "/", &p->fds[fd]) < 0)
            p->fds[fd] = NULL;
    }

    p->entry = user_bootstrap;
    prepare_initial_stack(p, user_bootstrap, NULL);
    sched_add_process(p);
    klog_info("PROC: spawned user process '%s' pid %d (entry %p, %lu pages)",
              p->name, p->pid, (void *)entry, p->as->user_pages);
    sched_make_ready(p);
    return p->pid;
}

/* ---- termination -------------------------------------------------------- */

void process_exit(int code)
{
    struct process *p = process_current();
    if (p == sched_idle_process())
        panic("the idle task attempted to exit");

    for (int fd = 0; fd < MAX_FDS; fd++) {
        if (p->fds[fd]) {
            vfs_close(p->fds[fd]);
            p->fds[fd] = NULL;
        }
    }
    if (p->tty && p->tty->foreground == p->pid)
        p->tty->foreground = 0;

    uint64_t f = irq_save();
    if (p->as) {
        struct address_space *as = p->as;
        p->as = NULL;
        as_activate(NULL);
        as_destroy(as);
    }
    /* orphan our children */
    for (struct process *c = sched_process_list(); c; c = c->next_all) {
        if (c->ppid == p->pid) {
            c->ppid = 0;
            c->detached = true;
            if (c->state == PROC_ZOMBIE)
                sem_up(&reaper_sem);
        }
    }
    p->exit_code = code;
    p->state = PROC_ZOMBIE;
    waitq_wake_all(&exit_wq);
    if (p->detached)
        sem_up(&reaper_sem);
    schedule();
    panic("zombie task %d was scheduled", p->pid);
    irq_restore(f);
}

int process_kill(pid_t pid)
{
    struct process *p = process_find(pid);
    if (!p || p->state == PROC_ZOMBIE)
        return -ESRCH;
    if (p->flags & PROC_FLAG_PROTECTED)
        return -EPERM;
    if (!(p->flags & (PROC_FLAG_USER | PROC_FLAG_KILLABLE)))
        return -EPERM;
    if (p == process_current())
        process_exit(-1);
    p->kill_pending = true;
    sched_interrupt_task(p);
    klog_info("PROC: termination order issued for pid %d (%s)", pid, p->name);
    return 0;
}

bool process_should_exit(void)
{
    struct process *p = process_current();
    return p && p->kill_pending;
}

void process_return_to_user_check(void)
{
    struct process *p = process_current();
    if (p->kill_pending)
        process_exit(-1);
}

pid_t process_wait(pid_t pid, int *exit_code)
{
    struct process *self = process_current();
    uint64_t f = irq_save();
    for (;;) {
        struct process *target = process_find(pid);
        if (!target || target->ppid != self->pid || target->detached) {
            irq_restore(f);
            return -ECHILD;
        }
        if (target->state == PROC_ZOMBIE) {
            if (exit_code)
                *exit_code = target->exit_code;
            sched_remove_process(target);
            irq_restore(f);
            free_process(target);
            return pid;
        }
        int r = waitq_wait(&exit_wq, 0);
        if (r == -EINTR) {
            irq_restore(f);
            return -EINTR;
        }
    }
}

NORETURN void process_fault(struct interrupt_frame *fr)
{
    struct process *p = process_current();
    char detail[96] = "";
    if (fr->vector == 14) {
        uint64_t cr2 = read_cr2();
        snprintf(detail, sizeof(detail), " accessing %p (%s %s)", (void *)cr2,
                 (fr->error_code & 2) ? "write" : "read",
                 (fr->error_code & 1) ? "protection violation" : "unmapped page");
    }
    char msg[200];
    snprintf(msg, sizeof(msg),
             "\n\x1b[91m[IMPERIAL SECURITY]\x1b[0m process '%s' (pid %d) terminated: %s at rip %p%s\n",
             p->name, p->pid, exception_name(fr->vector), (void *)fr->rip, detail);
    if (p->tty)
        tty_write(p->tty, msg, strlen(msg));
    notify_post(LOG_WARN, "PROCESS TERMINATED", "%s (pid %d): %s%s", p->name, p->pid,
                exception_name(fr->vector), detail);
    process_exit(128 + (int)fr->vector);
}

size_t process_snapshot(struct vados_procinfo *out, size_t max)
{
    size_t n = 0;
    uint64_t f = irq_save();
    for (struct process *p = sched_process_list(); p && n < max; p = p->next_all) {
        struct vados_procinfo *pi = &out[n++];
        pi->pid = p->pid;
        pi->ppid = p->ppid;
        pi->state = p->state;
        pi->flags = ((p->flags & PROC_FLAG_USER) ? 1u : 0) | ((p->flags & PROC_FLAG_PROTECTED) ? 2u : 0);
        pi->cpu_ticks = p->cpu_ticks;
        pi->mem_bytes = (p->as ? p->as->user_pages * PAGE_SIZE : 0) +
                        (p == sched_idle_process() ? 0 : KSTACK_PAGES * PAGE_SIZE);
        strlcpy(pi->name, p->name, sizeof(pi->name));
    }
    irq_restore(f);
    /* oldest first */
    for (size_t i = 0; i < n / 2; i++) {
        struct vados_procinfo t = out[i];
        out[i] = out[n - 1 - i];
        out[n - 1 - i] = t;
    }
    return n;
}

/* ---- reaper ------------------------------------------------------------- */

static int reaper_main(void *arg)
{
    UNUSED(arg);
    for (;;) {
        sem_down(&reaper_sem, 0);
        uint64_t f = irq_save();
        struct process *victim = NULL;
        for (struct process *p = sched_process_list(); p; p = p->next_all) {
            if (p->state == PROC_ZOMBIE && p->detached && p != process_current()) {
                victim = p;
                break;
            }
        }
        if (victim)
            sched_remove_process(victim);
        irq_restore(f);
        if (victim)
            free_process(victim);
    }
    return 0;
}

void process_init(void)
{
    process_create_kernel("droid-reaper", reaper_main, NULL, PROC_FLAG_PROTECTED);
}
