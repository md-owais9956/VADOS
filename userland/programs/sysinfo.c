/* sysinfo: system report assembled purely from system calls. */
#include "vados.h"

static const char *states[] = { "READY", "RUNNING", "BLOCKED", "SLEEPING", "ZOMBIE" };

int main(void)
{
    struct vados_utsname u;
    struct vados_meminfo mi;
    struct vados_time t;
    if (uname(&u) < 0 || meminfo(&mi) < 0 || gettime(&t) < 0) {
        printf("sysinfo: system call failed\n");
        return 1;
    }
    printf("%s %s (%s) %s\n", u.sysname, u.release, u.version, u.machine);
    printf("Date      : %04u-%02u-%02u %02u:%02u:%02u\n", t.year, t.month, t.day, t.hour, t.minute, t.second);
    printf("Uptime    : %lu ms\n", uptime_ms());
    printf("Memory    : %lu KiB total, %lu KiB free, kernel heap %lu KiB in use\n",
           mi.total_bytes / 1024, mi.free_bytes / 1024, mi.heap_used_bytes / 1024);
    printf("Processes :\n  PID  PPID STATE    TYPE   NAME\n");
    struct vados_procinfo pi;
    for (uint64_t i = 0; procinfo(i, &pi) == 0; i++)
        printf("  %-4d %-4d %-8s %-6s %s\n", pi.pid, pi.ppid, pi.state < 5 ? states[pi.state] : "?",
               (pi.flags & 1) ? "user" : "kernel", pi.name);
    return 0;
}
