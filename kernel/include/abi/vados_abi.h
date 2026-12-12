/*
 * VADOS kernel <-> user-space ABI.
 *
 * This header is shared verbatim by the kernel and by userland/libraries,
 * so it must only use fixed-size types and must not depend on kernel headers.
 */
#ifndef VADOS_ABI_H
#define VADOS_ABI_H

#include <stdint.h>

/* ---- System call numbers (int 0x80, number in RAX) ---------------------
 * Arguments: RDI, RSI, RDX, R10, R8, R9. Return value in RAX.
 * Negative return values are -errno.                                     */
#define SYS_EXIT        0
#define SYS_WRITE       1
#define SYS_READ        2
#define SYS_OPEN        3
#define SYS_CLOSE       4
#define SYS_GETPID      5
#define SYS_SLEEP       6
#define SYS_YIELD       7
#define SYS_SBRK        8
#define SYS_UPTIME      9
#define SYS_READDIR     10
#define SYS_MKDIR       11
#define SYS_UNLINK      12
#define SYS_STAT        13
#define SYS_SPAWN       14
#define SYS_WAITPID     15
#define SYS_MEMINFO     16
#define SYS_UNAME       17
#define SYS_KILL        18
#define SYS_GETCWD      19
#define SYS_CHDIR       20
#define SYS_LSEEK       21
#define SYS_PROCINFO    22
#define SYS_TIME        23
#define SYS_GETPPID     24
#define SYS_COUNT       25

/* ---- errno values ------------------------------------------------------ */
#define EPERM    1
#define ENOENT   2
#define ESRCH    3
#define EINTR    4
#define EIO      5
#define E2BIG    7
#define ENOEXEC  8
#define EBADF    9
#define ECHILD   10
#define EAGAIN   11
#define ENOMEM   12
#define EACCES   13
#define EFAULT   14
#define EBUSY    16
#define EEXIST   17
#define EXDEV    18
#define ENODEV   19
#define ENOTDIR  20
#define EISDIR   21
#define EINVAL   22
#define ENFILE   23
#define EMFILE   24
#define EFBIG    27
#define ENOSPC   28
#define ESPIPE   29
#define EROFS    30
#define ERANGE   34
#define ENAMETOOLONG 36
#define ENOSYS   38
#define ENOTEMPTY 39
#define ETIMEDOUT 110
#define ECONNREFUSED 111
#define EHOSTUNREACH 113
#define ENOTCONN 107
#define ECONNRESET 104

/* ---- open() flags ------------------------------------------------------- */
#define O_RDONLY  0x0000
#define O_WRONLY  0x0001
#define O_RDWR    0x0002
#define O_ACCMODE 0x0003
#define O_CREAT   0x0040
#define O_TRUNC   0x0200
#define O_APPEND  0x0400
#define O_DIRECTORY 0x10000

#define SEEK_SET 0
#define SEEK_CUR 1
#define SEEK_END 2

/* ---- File metadata ------------------------------------------------------ */
#define VADOS_S_IFREG 0x8000
#define VADOS_S_IFDIR 0x4000
#define VADOS_S_IFCHR 0x2000

#define VADOS_NAME_MAX 255
#define VADOS_PATH_MAX 512

struct vados_stat {
    uint64_t size;
    uint32_t mode;      /* VADOS_S_IF* */
    uint32_t nlink;
    uint64_t inode;
    uint64_t mtime;     /* seconds since 1970-01-01 (0 if unknown) */
};

struct vados_dirent {
    uint64_t inode;
    uint64_t size;
    uint32_t mode;
    char     name[VADOS_NAME_MAX + 1];
};

/* ---- Information records ----------------------------------------------- */
struct vados_meminfo {
    uint64_t total_bytes;
    uint64_t free_bytes;
    uint64_t used_bytes;
    uint64_t heap_used_bytes;
    uint64_t heap_mapped_bytes;
};

struct vados_utsname {
    char sysname[32];
    char release[32];
    char version[64];
    char machine[32];
};

#define VADOS_PROC_NAME_MAX 32
struct vados_procinfo {
    int32_t  pid;
    int32_t  ppid;
    uint32_t state;     /* enum in process.h: 0 ready .. 4 zombie */
    uint32_t flags;     /* bit0 user process, bit1 protected       */
    uint64_t cpu_ticks;
    uint64_t mem_bytes;
    char     name[VADOS_PROC_NAME_MAX];
};

struct vados_time {
    uint16_t year;
    uint8_t  month, day, hour, minute, second, pad;
};

#endif
