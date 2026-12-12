# System calls

User programs enter the kernel with `int 0x80` (IDT gate with DPL 3).

| Register | Meaning |
|---|---|
| `rax` | system call number |
| `rdi`, `rsi`, `rdx`, `r10`, `r8`, `r9` | arguments 1–6 |
| `rax` (return) | result; a negative value is `-errno` |

All other registers are preserved. Numbers, error codes and structures are
defined once in `kernel/include/abi/vados_abi.h`, shared by the kernel and
`libvados`.

## Pointer validation

Every pointer argument is checked before use: the range must lie below
`0x0000800000000000`, every page must be present and user-accessible in the
calling process's page tables, and writable when the kernel writes to it.
Copies use `copy_from_user` / `copy_to_user` / `strncpy_from_user` with SMAP
temporarily lifted (`stac`/`clac`). A bad pointer returns `-EFAULT`; it never
faults the kernel. The self-test program `badptr` passes kernel addresses,
unmapped addresses and over-long strings to several calls and checks for
`EFAULT`.

## Table

| # | Name | Arguments | Returns |
|---|---|---|---|
| 0 | `exit` | `status` | does not return |
| 1 | `write` | `fd, buf, len` | bytes written |
| 2 | `read` | `fd, buf, len` | bytes read, 0 at EOF |
| 3 | `open` | `path, flags` (`O_RDONLY/O_WRONLY/O_RDWR`, `O_CREAT`, `O_TRUNC`, `O_APPEND`, `O_DIRECTORY`) | fd |
| 4 | `close` | `fd` | 0 |
| 5 | `getpid` | — | pid |
| 6 | `sleep` | `ms` (capped at one hour) | 0 |
| 7 | `yield` | — | 0 |
| 8 | `sbrk` | `increment` | previous break, or `-ENOMEM` |
| 9 | `uptime` | — | milliseconds since boot |
| 10 | `readdir` | `fd, index, struct vados_dirent *` | 0, or a negative errno past the end |
| 11 | `mkdir` | `path` | 0 |
| 12 | `unlink` | `path` (files and empty directories) | 0 |
| 13 | `stat` | `path, struct vados_stat *` | 0 |
| 14 | `spawn` | `path, argv` (NULL-terminated, max 16 args) | child pid |
| 15 | `waitpid` | `pid, int *status` | pid; only the parent may wait |
| 16 | `meminfo` | `struct vados_meminfo *` | 0 |
| 17 | `uname` | `struct vados_utsname *` | 0 |
| 18 | `kill` | `pid` | 0; `-EPERM` for kernel threads and protected tasks, `-ESRCH` if absent |
| 19 | `getcwd` | `buf, len` | length |
| 20 | `chdir` | `path` | 0 |
| 21 | `lseek` | `fd, offset, whence` | new offset |
| 22 | `procinfo` | `index, struct vados_procinfo *` | 0, `-ESRCH` past the end |
| 23 | `time` | `struct vados_time *` (RTC date/time) | 0 |
| 24 | `getppid` | — | parent pid |

File descriptors 0, 1 and 2 are opened on the process's terminal (`/dev/tty`)
at spawn; up to 16 descriptors per process. Reading from a terminal is
canonical (line-buffered with echo and backspace); Ctrl+C kills the terminal's
foreground process.

Not provided: `fork`/`exec` (use `spawn`), signals, `mmap`, pipes, sockets for
user programs (networking is available to kernel code and shell commands only).

## libvados

`userland/libraries/libvados` provides `crt0` (sets up `argc/argv`, calls
`main`, passes its return value to `exit`), one wrapper per system call
(`vados.h`), and a small libc: string functions, `printf`/`snprintf` (the
kernel's own formatter), `puts`, `atoi`, `strerror`, and `malloc`/`free` on top
of `sbrk`.

Programs in `/bin`: `hello`, `sysinfo`, `ls`, `cat`, `ask` (reads a line from
the terminal), `counter`, `fileio`, `memtest`, `spawner`, `isolate`, `badptr`,
`faultkern`, `privop` — the last five are security/isolation test programs.

## Example

```c
#include "vados.h"

int main(int argc, char **argv)
{
    int fd = open("/disk/LOG.TXT", O_WRONLY | O_CREAT | O_APPEND);
    if (fd < 0) {
        printf("open: %s\n", strerror(-fd));
        return 1;
    }
    write(fd, "imperial log entry\n", 19);
    close(fd);
    return 0;
}
```
