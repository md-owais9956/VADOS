/*
 * In-kernel self-test suite ("selftest" command / boot option).
 *
 * Every check exercises the real subsystem; nothing is mocked. Results are
 * printed as "[PASS]"/"[FAIL]" lines and summarised as
 *   SELFTEST SUMMARY: <passed> passed, <failed> failed
 * which the host-side integration runner parses from the serial log.
 */
#include "selftest.h"
#include "blockdev.h"
#include "heap.h"
#include "kprintf.h"
#include "kstring.h"
#include "log.h"
#include "net.h"
#include "pmm.h"
#include "power.h"
#include "process.h"
#include "sched.h"
#include "sync.h"
#include "syscall.h"
#include "interrupts.h"
#include "timer.h"
#include "tty.h"
#include "vfs.h"
#include "vmm.h"

static struct tty *out;
static int passed, failed;
static bool verbose_mode;

static void check(bool ok, const char *group, const char *what)
{
    if (ok)
        passed++;
    else
        failed++;
    UNUSED(verbose_mode);
        tty_printf(out, "  %s %-8s %s\n", ok ? "\x1b[32m[PASS]\x1b[0m" : "\x1b[91m[FAIL]\x1b[0m", group, what);
    if (!ok)
        klog_err("SELFTEST FAIL: %s: %s", group, what);
}

/* ---- memory ------------------------------------------------------------- */

static void test_pmm(void)
{
    struct pmm_stats before, after;
    pmm_get_stats(&before);
    uint64_t pages[64];
    bool ok = true;
    for (int i = 0; i < 64; i++) {
        pages[i] = pmm_alloc_page();
        ok &= pages[i] != 0 && IS_ALIGNED(pages[i], PAGE_SIZE);
        for (int k = 0; k < i; k++)
            ok &= pages[k] != pages[i];
    }
    check(ok, "PMM", "64 distinct, page-aligned frames allocated");
    for (int i = 0; i < 64; i++) {
        uint64_t *p = phys_to_virt(pages[i]);
        p[0] = pages[i];
        p[511] = ~pages[i];
    }
    ok = true;
    for (int i = 0; i < 64; i++) {
        uint64_t *p = phys_to_virt(pages[i]);
        ok &= p[0] == pages[i] && p[511] == ~pages[i];
    }
    check(ok, "PMM", "frames are writable through the direct map without overlap");
    for (int i = 0; i < 64; i++)
        pmm_free_page(pages[i]);
    uint64_t contig = pmm_alloc_contiguous(16, 0x100000000ULL);
    check(contig != 0 && contig + 16 * PAGE_SIZE <= 0x100000000ULL, "PMM", "16-frame contiguous DMA region below 4 GiB");
    if (contig)
        pmm_free_contiguous(contig, 16);
    pmm_get_stats(&after);
    check(after.free_pages == before.free_pages, "PMM", "free frame count restored after release");
}

static void test_heap(void)
{
    struct heap_stats before, after;
    heap_get_stats(&before);
    static const size_t sizes[] = { 1, 7, 16, 24, 100, 255, 513, 1000, 2048, 2049, 5000, 65536 };
    void *ptrs[ARRAY_SIZE(sizes)];
    bool ok = true;
    for (size_t i = 0; i < ARRAY_SIZE(sizes); i++) {
        ptrs[i] = kmalloc(sizes[i]);
        ok &= ptrs[i] != NULL && IS_ALIGNED(ptrs[i], 16);
        if (ptrs[i])
            memset(ptrs[i], (int)i + 1, sizes[i]);
    }
    check(ok, "HEAP", "allocations of 1 B .. 64 KiB succeed, 16-byte aligned");
    ok = true;
    for (size_t i = 0; i < ARRAY_SIZE(sizes); i++)
        for (size_t k = 0; ptrs[i] && k < sizes[i]; k++)
            ok &= ((uint8_t *)ptrs[i])[k] == (uint8_t)(i + 1);
    check(ok, "HEAP", "no overlap between live blocks");
    for (size_t i = 0; i < ARRAY_SIZE(sizes); i++)
        kfree(ptrs[i]);

    char *r = kmalloc(10);
    strlcpy(r, "imperial", 10);
    r = krealloc(r, 5000);
    check(r && strcmp(r, "imperial") == 0, "HEAP", "krealloc preserves contents when growing");
    kfree(r);

    void *many[300];
    for (int i = 0; i < 300; i++)
        many[i] = kmalloc(48);
    for (int i = 0; i < 300; i += 2)
        kfree(many[i]);
    for (int i = 1; i < 300; i += 2)
        kfree(many[i]);
    check(heap_check() == 0, "HEAP", "slab integrity check after 300 alloc/free cycles");
    void *huge = kmalloc(4ULL << 40);
    check(huge == NULL, "HEAP", "impossible 4 TiB allocation fails cleanly");
    heap_get_stats(&after);
    check(after.live_objects == before.live_objects, "HEAP", "live object count restored (no leaks)");
}

static void test_vmm(void)
{
    struct pmm_stats before, after;
    pmm_get_stats(&before);
    uint8_t *p = vmm_alloc_kernel_pages(4);
    bool ok = p != NULL;
    uint64_t phys = 0, flags = 0;
    if (ok) {
        memset(p, 0x5A, 4 * PAGE_SIZE);
        ok = pt_translate(vmm_kernel_pml4(), (uint64_t)p + PAGE_SIZE, &phys, &flags);
        ok &= (flags & PTE_WRITE) && (flags & PTE_NX) && !(flags & PTE_USER);
        ok &= *(uint8_t *)phys_to_virt(phys) == 0x5A;
    }
    check(ok, "VMM", "kernel pages mapped RW+NX, supervisor-only, aliasing the direct map");
    if (p)
        vmm_free_kernel_pages(p, 4);
    check(p && !pt_translate(vmm_kernel_pml4(), (uint64_t)p, NULL, NULL), "VMM", "unmapped pages no longer translate");

    struct address_space *as = as_create();
    ok = as != NULL;
    if (as) {
        uint64_t uphys;
        ok &= as_map_user_page(as, 0x500000, PTE_WRITE | PTE_NX, &uphys);
        ok &= pt_translate(as->pml4_phys, 0x500000, NULL, &flags) && (flags & PTE_USER);
        uint32_t *k = as_user_to_kernel(as, 0x500010);
        ok &= k != NULL;
        if (k)
            *k = 0xDEADC0DE;
        ok &= *(uint32_t *)phys_to_virt(uphys + 0x10) == 0xDEADC0DE;
        ok &= !pt_translate(vmm_kernel_pml4(), 0x500000, NULL, NULL);
        /* kernel half shared, user half private */
        uint64_t kphys;
        ok &= pt_translate(as->pml4_phys, (uint64_t)&test_vmm, &kphys, &flags) && !(flags & PTE_USER);
        as_destroy(as);
    }
    check(ok, "VMM", "user address space: private lower half, shared supervisor-only kernel half");
    pmm_get_stats(&after);
    check(after.free_pages == before.free_pages, "VMM", "address space teardown frees every page-table frame");
}

/* ---- scheduler and synchronisation ----------------------------------------- */

static volatile int counters[3];
static struct semaphore done_sem = SEMAPHORE_INIT(0);
static struct mutex test_mutex = MUTEX_INIT("selftest");
static volatile int shared_value;
static volatile bool spin_stop;

static int counter_thread(void *arg)
{
    int idx = (int)(uint64_t)arg;
    for (int i = 0; i < 5; i++) {
        counters[idx]++;
        sched_sleep_ms(5);
    }
    sem_up(&done_sem);
    return idx;
}

static int mutex_thread(void *arg)
{
    UNUSED(arg);
    for (int i = 0; i < 500; i++) {
        mutex_lock(&test_mutex);
        int v = shared_value;
        if ((i & 7) == 0)
            sched_yield();          /* invite interleaving inside the critical section */
        shared_value = v + 1;
        mutex_unlock(&test_mutex);
    }
    sem_up(&done_sem);
    return 0;
}

static int spinner_thread(void *arg)
{
    UNUSED(arg);
    while (!spin_stop)
        cpu_pause();
    sem_up(&done_sem);
    return 0;
}

static void test_scheduler(void)
{
    struct sched_stats before, after;
    sched_get_stats(&before);
    for (int i = 0; i < 3; i++)
        counters[i] = 0;
    bool ok = true;
    for (int i = 0; i < 3; i++)
        ok &= process_create_kernel("test-counter", counter_thread, (void *)(uint64_t)i, PROC_FLAG_KILLABLE) != NULL;
    for (int i = 0; i < 3; i++)
        ok &= sem_down(&done_sem, 2000) == 0;
    ok &= counters[0] == 5 && counters[1] == 5 && counters[2] == 5;
    check(ok, "SCHED", "three kernel threads run concurrently to completion");
    sched_get_stats(&after);
    check(after.context_switches > before.context_switches + 10, "SCHED", "context switches occurred");

    /* preemption: a CPU-bound thread that never yields must not starve us */
    spin_stop = false;
    process_create_kernel("test-spinner", spinner_thread, NULL, PROC_FLAG_KILLABLE);
    uint64_t t0 = timer_ms();
    sched_sleep_ms(30);
    bool resumed = timer_ms() - t0 < 1000;
    spin_stop = true;
    sem_down(&done_sem, 2000);
    sched_get_stats(&after);
    check(resumed && after.preemptions > before.preemptions, "SCHED", "timer preemption of a CPU-bound thread");

    shared_value = 0;
    process_create_kernel("test-mutex-a", mutex_thread, NULL, PROC_FLAG_KILLABLE);
    process_create_kernel("test-mutex-b", mutex_thread, NULL, PROC_FLAG_KILLABLE);
    ok = sem_down(&done_sem, 5000) == 0 && sem_down(&done_sem, 5000) == 0;
    check(ok && shared_value == 1000, "SYNC", "mutex keeps a contended counter consistent (1000)");

    struct semaphore never = SEMAPHORE_INIT(0);
    t0 = timer_ms();
    int r = sem_down(&never, 25);
    check(r == -ETIMEDOUT && timer_ms() - t0 >= 20, "SYNC", "semaphore wait times out");

    uint64_t s0 = timer_ms();
    sched_sleep_ms(40);
    uint64_t slept = timer_ms() - s0;
    check(slept >= 40 && slept < 200, "TIMER", "sleep(40 ms) wakes on time");
}

/* ---- filesystems ----------------------------------------------------------- */

static void test_paths(void)
{
    char buf[VADOS_PATH_MAX];
    bool ok = true;
    ok &= vfs_normalize("/", "a/b/../c", buf, sizeof(buf)) == 0 && strcmp(buf, "/a/c") == 0;
    ok &= vfs_normalize("/x/y", "..", buf, sizeof(buf)) == 0 && strcmp(buf, "/x") == 0;
    ok &= vfs_normalize("/x", "/../../etc//./motd", buf, sizeof(buf)) == 0 && strcmp(buf, "/etc/motd") == 0;
    ok &= vfs_normalize("/", ".", buf, sizeof(buf)) == 0 && strcmp(buf, "/") == 0;
    check(ok, "VFS", "path normalisation (., .., //, absolute and relative)");
}

static void fs_roundtrip(const char *group, const char *base)
{
    char dir[96], file[128], longname[160];
    snprintf(dir, sizeof(dir), "%s/st_dir", base);
    snprintf(file, sizeof(file), "%s/st_dir/data.bin", base);
    snprintf(longname, sizeof(longname), "%s/st_dir/Imperial Long File Name Report.txt", base);
    vfs_unlink(file, "/");
    vfs_unlink(longname, "/");
    vfs_unlink(dir, "/");

    check(vfs_mkdir(dir, "/") == 0, group, "mkdir");
    check(vfs_mkdir(dir, "/") == -EEXIST, group, "mkdir on existing path -> EEXIST");

    size_t n = 5000;
    uint8_t *data = kmalloc(n);
    for (size_t i = 0; i < n; i++)
        data[i] = (uint8_t)(i * 7 + 3);
    check(vfs_write_file(file, "/", data, n, false) == 0, group, "create + write 5000 bytes");
    void *back;
    size_t sz;
    int r = vfs_read_file(file, "/", &back, &sz, 1 << 20);
    check(r == 0 && sz == n && memcmp(back, data, n) == 0, group, "read back identical data");
    if (r == 0)
        kfree(back);

    struct file *f;
    bool ok = vfs_open(file, O_RDWR, "/", &f) == 0;
    if (ok) {
        ok &= vfs_lseek(f, 4096, SEEK_SET) == 4096;
        ok &= vfs_write(f, "VADOS", 5) == 5;
        vfs_lseek(f, 4094, SEEK_SET);
        char tmp[9] = { 0 };
        ok &= vfs_read(f, tmp, 8) == 8 && memcmp(tmp + 2, "VADOS", 5) == 0;
        vfs_close(f);
    }
    check(ok, group, "seek + overwrite in the middle of a file");

    ok = vfs_write_file(longname, "/", "long", 4, false) == 0;
    struct vados_stat st;
    ok &= vfs_stat(longname, "/", &st) == 0 && st.size == 4;
    check(ok, group, "long file name with spaces and mixed case");

    vfs_write_file(file, "/", "!", 1, true);
    ok = vfs_stat(file, "/", &st) == 0 && st.size == n + 1;
    check(ok, group, "append grows the file");

    ok = vfs_open(dir, O_RDONLY | O_DIRECTORY, "/", &f) == 0;
    int entries = 0;
    if (ok) {
        struct vados_dirent ent;
        for (uint64_t i = 0; vfs_readdir(f, i, &ent) == 0; i++)
            entries++;
        vfs_close(f);
    }
    check(ok && entries == 2, group, "directory listing shows both files");
    check(vfs_unlink(dir, "/") == -ENOTEMPTY, group, "removing a non-empty directory is refused");
    check(vfs_unlink(file, "/") == 0 && vfs_unlink(longname, "/") == 0, group, "delete files");
    check(vfs_stat(file, "/", &st) == -ENOENT, group, "deleted file is gone");
    check(vfs_unlink(dir, "/") == 0, group, "remove empty directory");
    kfree(data);
}

static void test_filesystems(void)
{
    test_paths();
    vfs_mkdir("/tmp", "/");
    fs_roundtrip("RAMFS", "/tmp");
    struct vados_stat st;
    check(vfs_stat("/bin/hello", "/", &st) == 0 && st.size > 0, "INITRD", "/bin/hello unpacked from the initrd");
    check(vfs_stat("/dev/null", "/", &st) == 0 && (st.mode & VADOS_S_IFCHR), "DEVFS", "/dev/null is a character device");

    size_t nm;
    const struct fs_mount *m = vfs_mounts(&nm);
    const struct fs_mount *fat = NULL;
    for (size_t i = 0; i < nm; i++)
        if (strcmp(m[i].fstype, "fat32") == 0)
            fat = &m[i];
    if (!fat) {
        tty_printf(out, "  \x1b[33m[SKIP]\x1b[0m FAT32    no FAT32 volume mounted\n");
        return;
    }
    uint64_t total, free_before, free_after;
    fat->statfs((struct fs_mount *)fat, &total, &free_before);
    fs_roundtrip("FAT32", fat->path);
    fat->statfs((struct fs_mount *)fat, &total, &free_after);
    check(free_before == free_after, "FAT32", "all clusters returned to the free pool");
    char p[96];
    snprintf(p, sizeof(p), "%s/README.TXT", fat->path);
    check(vfs_stat(p, "/", &st) == 0 && st.size > 0, "FAT32", "pre-existing file written by the host is readable");
}

/* ---- user mode ------------------------------------------------------------- */

static int run_user(const char *path, int argc, char **argv)
{
    pid_t pid = process_spawn_user(path, argc, argv, out, "/", process_current()->pid);
    if (pid < 0)
        return 1000 + pid;
    int code = -999;
    if (process_wait(pid, &code) < 0)
        return -998;
    return code;
}

static void test_usermode(void)
{
    struct pmm_stats mem_before, mem_after;
    run_user("/bin/hello", 0, NULL); /* warm up heap caches before sampling */
    sched_sleep_ms(100);
    pmm_get_stats(&mem_before);
    uint64_t sys_before = syscall_total();
    char *hello[] = { "hello", "selftest", NULL };
    check(run_user("/bin/hello", 2, hello) == 0, "USER", "ring-3 program runs and exits with status 0");
    check(syscall_total() > sys_before, "SYSCALL", "INT 0x80 system calls were dispatched");

    char *fio[] = { "fileio", "/tmp", NULL };
    check(run_user("/bin/fileio", 2, fio) == 0, "SYSCALL", "file I/O system calls from ring 3");
    char *bad[] = { "badptr", NULL };
    check(run_user("/bin/badptr", 1, bad) == 0, "SECURITY", "kernel/unmapped pointers rejected with EFAULT; kill of a kernel thread -> EPERM");
    char *fk[] = { "faultkern", NULL };
    check(run_user("/bin/faultkern", 1, fk) == 128 + 14, "SECURITY", "ring 3 read of kernel memory -> #PF, task killed");
    char *pv[] = { "privop", "cli", NULL };
    check(run_user("/bin/privop", 2, pv) == 128 + 13, "SECURITY", "ring 3 CLI -> #GP, task killed");
    char *pio[] = { "privop", "io", NULL };
    check(run_user("/bin/privop", 2, pio) == 128 + 13, "SECURITY", "ring 3 port I/O -> #GP, task killed");
    char *mt[] = { "memtest", "512", NULL };
    check(run_user("/bin/memtest", 2, mt) == 0, "USER", "sbrk/malloc heap growth (512 KiB)");
    char *sp[] = { "spawner", NULL };
    check(run_user("/bin/spawner", 1, sp) == 0, "USER", "user process spawns and waits for children");

    /* isolation: two concurrent instances share virtual addresses */
    struct process *self = process_current();
    char *iso[] = { "isolate", "4", NULL };
    pid_t a = process_spawn_user("/bin/isolate", 2, iso, out, "/", self->pid);
    pid_t b = process_spawn_user("/bin/isolate", 2, iso, out, "/", self->pid);
    int ca = -1, cb = -1;
    if (a > 0)
        process_wait(a, &ca);
    if (b > 0)
        process_wait(b, &cb);
    check(a > 0 && b > 0 && ca == 0 && cb == 0, "ISOLATE", "concurrent processes keep private memory at the same address");

    check(run_user("/bin/does-not-exist", 0, NULL) == 1000 - ENOENT, "USER", "missing executable -> ENOENT");

    sched_sleep_ms(300);    /* let the reaper free exited processes */
    pmm_get_stats(&mem_after);
    int64_t leaked = (int64_t)mem_before.free_pages - (int64_t)mem_after.free_pages;
    char msg[96];
    snprintf(msg, sizeof(msg), "12 user processes torn down, frame delta %ld pages (limit 64)", leaked);
    check(leaked <= 64, "USER", msg);
}

/* ---- network ---------------------------------------------------------------- */

static void test_network(void)
{
    if (!net_available()) {
        tty_printf(out, "  \x1b[33m[SKIP]\x1b[0m NET      no network interface\n");
        return;
    }
    uint32_t gw = net_gateway();
    uint8_t mac[6];
    check(arp_resolve(gw, mac, 2000) == 0, "NET", "ARP resolves the gateway");
    uint32_t rtt;
    check(icmp_ping(gw, 1, &rtt, 2000) == 0, "NET", "ICMP echo to the gateway answered");
    uint32_t ip;
    int r = dns_resolve("example.com", &ip, 3000);
    if (r == 0)
        check(ip != 0, "NET", "DNS (UDP) resolves example.com");
    else
        tty_printf(out, "  \x1b[33m[SKIP]\x1b[0m NET      DNS lookup failed (%s) - host may be offline\n", vfs_strerror(r));
}

/* ---- runner ----------------------------------------------------------------- */

int selftest_run(struct tty *tty, bool verbose)
{
    out = tty;
    verbose_mode = verbose;
    passed = failed = 0;
    uint64_t t0 = timer_ms();
    tty_printf(out, "\n\x1b[31m//\x1b[0m \x1b[97mIMPERIAL DIAGNOSTICS - SELF TEST\x1b[0m\n");
    test_pmm();
    test_heap();
    test_vmm();
    test_scheduler();
    test_filesystems();
    test_usermode();
    test_network();
    tty_printf(out, "\nSELFTEST SUMMARY: %d passed, %d failed (%lu ms)\n", passed, failed, timer_ms() - t0);
    klog(failed ? LOG_ERROR : LOG_OK, "SELFTEST: %d passed, %d failed", passed, failed);
    return failed;
}

static int boot_selftest(void *arg)
{
    UNUSED(arg);
    sched_sleep_ms(300); /* let boot-time services settle */
    int failures = selftest_run(console_tty(), true);
    sched_sleep_ms(100);
    power_debug_exit(failures ? 0x11 : 0x10);
    return 0;
}

void selftest_start_boot(void)
{
    process_create_kernel("imperial-diagnostics", boot_selftest, NULL, PROC_FLAG_PROTECTED);
}
