/*
 * System call interface (INT 0x80).
 *
 * Convention (mirrors the System V syscall ABI): number in RAX, arguments in
 * RDI, RSI, RDX, R10, R8, R9, result in RAX (negative = -errno).
 *
 * Security: every pointer received from ring 3 is validated against the
 * caller's page tables (present + user, and writable for outputs) and copied
 * with copy_from_user/copy_to_user, which toggle SMAP explicitly. Kernel
 * addresses passed by a user program therefore yield -EFAULT, never a leak.
 */
#include "syscall.h"
#include "interrupts.h"
#include "heap.h"
#include "kstring.h"
#include "log.h"
#include "pmm.h"
#include "process.h"
#include "sched.h"
#include "timer.h"
#include "tty.h"
#include "vfs.h"
#include "vmm.h"
#include "version.h"

#define IO_CHUNK 4096

static uint64_t counters[SYS_COUNT];

static const char *const names[SYS_COUNT] = {
    "exit", "write", "read", "open", "close", "getpid", "sleep", "yield", "sbrk", "uptime",
    "readdir", "mkdir", "unlink", "stat", "spawn", "waitpid", "meminfo", "uname", "kill",
    "getcwd", "chdir", "lseek", "procinfo", "time", "getppid",
};

const char *syscall_name(uint32_t num) { return num < SYS_COUNT ? names[num] : "?"; }
uint64_t syscall_invocations(uint32_t num) { return num < SYS_COUNT ? counters[num] : 0; }
uint64_t syscall_total(void)
{
    uint64_t t = 0;
    for (int i = 0; i < SYS_COUNT; i++)
        t += counters[i];
    return t;
}

static struct file *get_fd(int fd)
{
    struct process *p = process_current();
    if (fd < 0 || fd >= MAX_FDS)
        return NULL;
    return p->fds[fd];
}

static int copy_path(uint64_t user_path, char *out)
{
    long n = strncpy_from_user(out, user_path, VADOS_PATH_MAX);
    if (n < 0)
        return (int)n;
    if (n == 0)
        return -ENOENT;
    return 0;
}

static int64_t sys_write(int fd, uint64_t ubuf, uint64_t len)
{
    struct file *f = get_fd(fd);
    if (!f)
        return -EBADF;
    if (!user_range_ok(ubuf, len, false))
        return -EFAULT;
    char *kbuf = kmalloc(IO_CHUNK);
    if (!kbuf)
        return -ENOMEM;
    uint64_t done = 0;
    int64_t result = 0;
    while (done < len) {
        size_t chunk = (size_t)MIN((uint64_t)IO_CHUNK, len - done);
        if (copy_from_user(kbuf, ubuf + done, chunk) < 0) {
            result = -EFAULT;
            break;
        }
        ssize_t n = vfs_write(f, kbuf, chunk);
        if (n < 0) {
            result = n;
            break;
        }
        done += (uint64_t)n;
        if ((size_t)n < chunk)
            break;
    }
    kfree(kbuf);
    return done ? (int64_t)done : result;
}

static int64_t sys_read(int fd, uint64_t ubuf, uint64_t len)
{
    struct file *f = get_fd(fd);
    if (!f)
        return -EBADF;
    if (!user_range_ok(ubuf, len, true))
        return -EFAULT;
    size_t chunk = (size_t)MIN((uint64_t)IO_CHUNK, len);
    char *kbuf = kmalloc(IO_CHUNK);
    if (!kbuf)
        return -ENOMEM;
    ssize_t n = vfs_read(f, kbuf, chunk);
    if (n > 0 && copy_to_user(ubuf, kbuf, (size_t)n) < 0)
        n = -EFAULT;
    kfree(kbuf);
    return n;
}

static int64_t sys_open(uint64_t upath, int flags)
{
    char path[VADOS_PATH_MAX];
    int r = copy_path(upath, path);
    if (r < 0)
        return r;
    struct process *p = process_current();
    int fd;
    for (fd = 0; fd < MAX_FDS && p->fds[fd]; fd++)
        ;
    if (fd == MAX_FDS)
        return -EMFILE;
    struct file *f;
    r = vfs_open(path, flags, p->cwd, &f);
    if (r < 0)
        return r;
    p->fds[fd] = f;
    return fd;
}

static int64_t sys_close(int fd)
{
    struct process *p = process_current();
    struct file *f = get_fd(fd);
    if (!f)
        return -EBADF;
    p->fds[fd] = NULL;
    vfs_close(f);
    return 0;
}

static int64_t sys_sbrk(int64_t incr)
{
    struct process *p = process_current();
    struct address_space *as = p->as;
    uint64_t old = as->brk;
    if (incr == 0)
        return (int64_t)old;
    if (incr < 0) {
        uint64_t dec = (uint64_t)(-incr);
        if (dec > old - as->brk_start)
            return -EINVAL;
        uint64_t new_brk = old - dec;
        for (uint64_t v = ALIGN_UP(new_brk, PAGE_SIZE); v < ALIGN_UP(old, PAGE_SIZE); v += PAGE_SIZE) {
            uint64_t phys = pt_unmap(as->pml4_phys, v);
            if (phys) {
                pmm_free_page(phys);
                as->user_pages--;
            }
        }
        as->brk = new_brk;
        return (int64_t)old;
    }
    uint64_t new_brk = old + (uint64_t)incr;
    if (new_brk > USER_HEAP_LIMIT || new_brk < old)
        return -ENOMEM;
    for (uint64_t v = ALIGN_UP(old, PAGE_SIZE); v < ALIGN_UP(new_brk, PAGE_SIZE); v += PAGE_SIZE) {
        if (!as_map_user_page(as, v, PTE_WRITE | PTE_NX, NULL))
            return -ENOMEM;
    }
    as->brk = new_brk;
    return (int64_t)old;
}

static int64_t sys_readdir(int fd, uint64_t index, uint64_t uent)
{
    struct file *f = get_fd(fd);
    if (!f)
        return -EBADF;
    struct vados_dirent ent;
    memset(&ent, 0, sizeof(ent));
    int r = vfs_readdir(f, index, &ent);
    if (r < 0)
        return r;
    return copy_to_user(uent, &ent, sizeof(ent));
}

static int64_t sys_stat(uint64_t upath, uint64_t ustat)
{
    char path[VADOS_PATH_MAX];
    int r = copy_path(upath, path);
    if (r < 0)
        return r;
    struct vados_stat st;
    r = vfs_stat(path, process_current()->cwd, &st);
    if (r < 0)
        return r;
    return copy_to_user(ustat, &st, sizeof(st));
}

static int64_t sys_spawn(uint64_t upath, uint64_t uargv)
{
    char path[VADOS_PATH_MAX];
    int r = copy_path(upath, path);
    if (r < 0)
        return r;
    /* copy up to 16 argument strings */
    char *args[17];
    int argc = 0;
    int64_t result;
    while (argc < 16) {
        uint64_t ptr;
        if (copy_from_user(&ptr, uargv + (uint64_t)argc * 8, 8) < 0) {
            result = -EFAULT;
            goto out;
        }
        if (!ptr)
            break;
        args[argc] = kmalloc(256);
        if (!args[argc]) {
            result = -ENOMEM;
            goto out;
        }
        long n = strncpy_from_user(args[argc], ptr, 256);
        argc++;
        if (n < 0) {
            result = n;
            goto out;
        }
    }
    args[argc] = NULL;
    struct process *p = process_current();
    result = process_spawn_user(path, argc, args, p->tty, p->cwd, p->pid);
out:
    for (int i = 0; i < argc; i++)
        kfree(args[i]);
    return result;
}

static int64_t sys_waitpid(pid_t pid, uint64_t ustatus)
{
    int code = 0;
    pid_t r = process_wait(pid, &code);
    if (r < 0)
        return r;
    if (ustatus && copy_to_user(ustatus, &code, sizeof(code)) < 0)
        return -EFAULT;
    return r;
}

static int64_t sys_meminfo(uint64_t uinfo)
{
    struct pmm_stats ps;
    struct heap_stats hs;
    pmm_get_stats(&ps);
    heap_get_stats(&hs);
    struct vados_meminfo mi = {
        .total_bytes = ps.total_pages * PAGE_SIZE,
        .free_bytes = ps.free_pages * PAGE_SIZE,
        .used_bytes = ps.used_pages * PAGE_SIZE,
        .heap_used_bytes = hs.bytes_in_use,
        .heap_mapped_bytes = hs.bytes_mapped,
    };
    return copy_to_user(uinfo, &mi, sizeof(mi));
}

static int64_t sys_uname(uint64_t uts)
{
    struct vados_utsname u;
    memset(&u, 0, sizeof(u));
    strlcpy(u.sysname, "VADOS", sizeof(u.sysname));
    strlcpy(u.release, VADOS_VERSION, sizeof(u.release));
    strlcpy(u.version, "Galactic Empire - Dark Side Edition", sizeof(u.version));
    strlcpy(u.machine, "x86_64", sizeof(u.machine));
    return copy_to_user(uts, &u, sizeof(u));
}

static int64_t sys_getcwd(uint64_t ubuf, uint64_t len)
{
    struct process *p = process_current();
    size_t n = strlen(p->cwd) + 1;
    if (n > len)
        return -ERANGE;
    return copy_to_user(ubuf, p->cwd, n) < 0 ? -EFAULT : (int64_t)n;
}

static int64_t sys_chdir(uint64_t upath)
{
    char path[VADOS_PATH_MAX], abs[VADOS_PATH_MAX];
    int r = copy_path(upath, path);
    if (r < 0)
        return r;
    struct process *p = process_current();
    r = vfs_normalize(p->cwd, path, abs, sizeof(abs));
    if (r < 0)
        return r;
    struct vados_stat st;
    r = vfs_stat(abs, "/", &st);
    if (r < 0)
        return r;
    if (!(st.mode & VADOS_S_IFDIR))
        return -ENOTDIR;
    strlcpy(p->cwd, abs, sizeof(p->cwd));
    return 0;
}

static int64_t sys_procinfo(uint64_t index, uint64_t uinfo)
{
    struct vados_procinfo *all = kcalloc(128, sizeof(*all));
    if (!all)
        return -ENOMEM;
    size_t n = process_snapshot(all, 128);
    int64_t r;
    if (index >= n)
        r = -ESRCH;
    else
        r = copy_to_user(uinfo, &all[index], sizeof(*all));
    kfree(all);
    return r;
}

static int64_t sys_time(uint64_t ut)
{
    struct rtc_time rt;
    rtc_read(&rt);
    struct vados_time t = { rt.year, rt.month, rt.day, rt.hour, rt.minute, rt.second, 0 };
    return copy_to_user(ut, &t, sizeof(t));
}

void syscall_dispatch(struct interrupt_frame *f)
{
    uint64_t num = f->rax;
    uint64_t a0 = f->rdi, a1 = f->rsi, a2 = f->rdx;
    struct process *self = process_current();
    int64_t ret;

    /* Only user processes may enter here (the gate is DPL 3, but a kernel
     * thread issuing INT 0x80 would have no address space to validate). */
    if (!(self->flags & PROC_FLAG_USER) || !self->as) {
        f->rax = (uint64_t)-ENOSYS;
        return;
    }
    if (num < SYS_COUNT)
        counters[num]++;

    /* System calls run with interrupts enabled so they can block. */
    cpu_sti();

    switch (num) {
    case SYS_EXIT:     process_exit((int)a0);
    case SYS_WRITE:    ret = sys_write((int)a0, a1, a2); break;
    case SYS_READ:     ret = sys_read((int)a0, a1, a2); break;
    case SYS_OPEN:     ret = sys_open(a0, (int)a1); break;
    case SYS_CLOSE:    ret = sys_close((int)a0); break;
    case SYS_GETPID:   ret = self->pid; break;
    case SYS_GETPPID:  ret = self->ppid; break;
    case SYS_SLEEP:    sched_sleep_ms(MIN(a0, 3600000ULL)); ret = 0; break;
    case SYS_YIELD:    sched_yield(); ret = 0; break;
    case SYS_SBRK:     ret = sys_sbrk((int64_t)a0); break;
    case SYS_UPTIME:   ret = (int64_t)timer_ms(); break;
    case SYS_READDIR:  ret = sys_readdir((int)a0, a1, a2); break;
    case SYS_MKDIR: {
        char path[VADOS_PATH_MAX];
        ret = copy_path(a0, path);
        if (ret == 0)
            ret = vfs_mkdir(path, self->cwd);
        break;
    }
    case SYS_UNLINK: {
        char path[VADOS_PATH_MAX];
        ret = copy_path(a0, path);
        if (ret == 0)
            ret = vfs_unlink(path, self->cwd);
        break;
    }
    case SYS_STAT:     ret = sys_stat(a0, a1); break;
    case SYS_SPAWN:    ret = sys_spawn(a0, a1); break;
    case SYS_WAITPID:  ret = sys_waitpid((pid_t)a0, a1); break;
    case SYS_MEMINFO:  ret = sys_meminfo(a0); break;
    case SYS_UNAME:    ret = sys_uname(a0); break;
    case SYS_KILL: {
        /* ring 3 may only terminate user processes, never kernel threads */
        uint64_t fl = irq_save();
        struct process *target = process_find((pid_t)a0);
        bool user = target && (target->flags & PROC_FLAG_USER);
        irq_restore(fl);
        if (!target)
            ret = -ESRCH;
        else if (!user)
            ret = -EPERM;
        else
            ret = process_kill((pid_t)a0);
        break;
    }
    case SYS_GETCWD:   ret = sys_getcwd(a0, a1); break;
    case SYS_CHDIR:    ret = sys_chdir(a0); break;
    case SYS_LSEEK: {
        struct file *file = get_fd((int)a0);
        ret = file ? vfs_lseek(file, (off_t)a1, (int)a2) : -EBADF;
        break;
    }
    case SYS_PROCINFO: ret = sys_procinfo(a0, a1); break;
    case SYS_TIME:     ret = sys_time(a0); break;
    default:           ret = -ENOSYS; break;
    }
    cpu_cli();
    f->rax = (uint64_t)ret;
}
