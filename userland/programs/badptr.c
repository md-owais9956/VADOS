/* badptr: passes kernel and unmapped pointers to system calls (the kernel
 * must reject each with -EFAULT) and tries to kill a kernel thread (EPERM). */
#include "vados.h"

static int failures;
static void expect_efault(int64_t r, const char *what)
{
    int ok = r == -EFAULT;
    printf("  [%s] %s -> %ld\n", ok ? " OK " : "FAIL", what, r);
    if (!ok)
        failures++;
}

int main(void)
{
    uint64_t kaddr = 0xFFFFFFFF80000000ULL;
    printf("badptr: validating kernel pointer checks\n");
    expect_efault(write(STDOUT, (void *)kaddr, 16), "write() from kernel address");
    expect_efault(syscall6(SYS_STAT, (uint64_t)"/bin/hello", kaddr, 0, 0, 0, 0), "stat() into kernel address");
    expect_efault(syscall6(SYS_OPEN, kaddr, O_RDONLY, 0, 0, 0, 0), "open() with kernel path pointer");
    expect_efault(write(STDOUT, (void *)0x1000, 16), "write() from unmapped page");
    expect_efault(syscall6(SYS_MEMINFO, 0x0000700000000000ULL, 0, 0, 0, 0, 0), "meminfo() into unmapped page");
    expect_efault(syscall6(SYS_MEMINFO, 0x400000, 0, 0, 0, 0, 0), "meminfo() into read-only text");
    /* kill() from ring 3 must not reach kernel threads (pid 0 is the idle task) */
    int64_t r = kill(0);
    printf("  [%s] kill(0) of a kernel thread -> %ld\n", r == -EPERM ? " OK " : "FAIL", r);
    if (r != -EPERM)
        failures++;
    printf("badptr: %s\n", failures ? "FAILED" : "PASSED");
    return failures ? 1 : 0;
}
