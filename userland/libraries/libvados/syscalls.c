/* System call stubs: INT 0x80 with the number in RAX and arguments in
 * RDI, RSI, RDX, R10, R8, R9 (see kernel/include/abi/vados_abi.h). */
#include "vados.h"

int64_t syscall6(uint64_t n, uint64_t a, uint64_t b, uint64_t c, uint64_t d, uint64_t e, uint64_t f)
{
    int64_t ret;
    register uint64_t r10 __asm__("r10") = d;
    register uint64_t r8 __asm__("r8") = e;
    register uint64_t r9 __asm__("r9") = f;
    __asm__ volatile("int $0x80"
                     : "=a"(ret)
                     : "a"(n), "D"(a), "S"(b), "d"(c), "r"(r10), "r"(r8), "r"(r9)
                     : "rcx", "r11", "memory");
    return ret;
}

#define SC0(n) syscall6(n, 0, 0, 0, 0, 0, 0)
#define SC1(n, a) syscall6(n, (uint64_t)(a), 0, 0, 0, 0, 0)
#define SC2(n, a, b) syscall6(n, (uint64_t)(a), (uint64_t)(b), 0, 0, 0, 0)
#define SC3(n, a, b, c) syscall6(n, (uint64_t)(a), (uint64_t)(b), (uint64_t)(c), 0, 0, 0)

void exit(int code)
{
    SC1(SYS_EXIT, code);
    for (;;)
        ;
}

ssize_t write(int fd, const void *buf, size_t len) { return SC3(SYS_WRITE, fd, buf, len); }
ssize_t read(int fd, void *buf, size_t len)        { return SC3(SYS_READ, fd, buf, len); }
int open(const char *path, int flags)              { return (int)SC2(SYS_OPEN, path, flags); }
int close(int fd)                                  { return (int)SC1(SYS_CLOSE, fd); }
pid_t getpid(void)                                 { return (pid_t)SC0(SYS_GETPID); }
pid_t getppid(void)                                { return (pid_t)SC0(SYS_GETPPID); }
int sleep_ms(uint64_t ms)                          { return (int)SC1(SYS_SLEEP, ms); }
int yield(void)                                    { return (int)SC0(SYS_YIELD); }
uint64_t uptime_ms(void)                           { return (uint64_t)SC0(SYS_UPTIME); }
int readdir(int fd, uint64_t i, struct vados_dirent *e) { return (int)SC3(SYS_READDIR, fd, i, e); }
int mkdir(const char *path)                        { return (int)SC1(SYS_MKDIR, path); }
int unlink(const char *path)                       { return (int)SC1(SYS_UNLINK, path); }
int stat(const char *path, struct vados_stat *st)  { return (int)SC2(SYS_STAT, path, st); }
pid_t spawn(const char *path, char *const argv[])  { return (pid_t)SC2(SYS_SPAWN, path, argv); }
pid_t waitpid(pid_t pid, int *status)              { return (pid_t)SC2(SYS_WAITPID, pid, status); }
int meminfo(struct vados_meminfo *mi)              { return (int)SC1(SYS_MEMINFO, mi); }
int uname(struct vados_utsname *u)                 { return (int)SC1(SYS_UNAME, u); }
int kill(pid_t pid)                                { return (int)SC1(SYS_KILL, pid); }
int getcwd(char *buf, size_t len)                  { return (int)SC2(SYS_GETCWD, buf, len); }
int chdir(const char *path)                        { return (int)SC1(SYS_CHDIR, path); }
int64_t lseek(int fd, int64_t off, int whence)     { return SC3(SYS_LSEEK, fd, off, whence); }
int procinfo(uint64_t i, struct vados_procinfo *p) { return (int)SC2(SYS_PROCINFO, i, p); }
int gettime(struct vados_time *t)                  { return (int)SC1(SYS_TIME, t); }

void *sbrk(int64_t increment)
{
    int64_t r = SC1(SYS_SBRK, increment);
    return r < 0 ? (void *)-1 : (void *)r;
}
