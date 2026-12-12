/* PROCESS CONTROL commands (FLEET OPERATIONS and DROID CONTROL). */
#include "shell.h"
#include "droids.h"
#include "heap.h"
#include "kstring.h"
#include "process.h"
#include "sched.h"
#include "timer.h"
#include "tty.h"
#include "vfs.h"

static int cmd_ps(struct shell *sh, int argc, char **argv)
{
    struct vados_procinfo *pi = kcalloc(128, sizeof(*pi));
    if (!pi)
        return sh_error(sh, "ps", NULL, -ENOMEM);
    size_t n = process_snapshot(pi, 128);
    struct sched_stats st;
    sched_get_stats(&st);
    sh_heading(sh, "FLEET OPERATIONS");
    sh_printf(sh, "  \x1b[90m%-5s %-5s %-9s %-7s %10s %9s  %s\x1b[0m\n", "PID", "PPID", "STATE", "TYPE", "CPU(ms)", "MEM", "NAME");
    for (size_t i = 0; i < n; i++) {
        const char *color = pi[i].state == PROC_RUNNING ? "\x1b[31m" : pi[i].state == PROC_ZOMBIE ? "\x1b[90m" : "";
        sh_printf(sh, "  %s%-5d %-5d %-9s %-7s %10lu %8luK  %s%s\x1b[0m\n", color, pi[i].pid, pi[i].ppid,
                  proc_state_name((enum proc_state)pi[i].state), (pi[i].flags & 1) ? "user" : "kernel",
                  pi[i].cpu_ticks, pi[i].mem_bytes / 1024, pi[i].name, (pi[i].flags & 2) ? " [core]" : "");
    }
    sh_printf(sh, "  %zu tasks | %lu runnable | %lu context switches | %lu preemptions\n", n, st.runnable,
              st.context_switches, st.preemptions);
    kfree(pi);
    return 0;
}

static int cmd_kill(struct shell *sh, int argc, char **argv)
{
    if (argc < 2)
        return sh_error(sh, "kill", "usage: kill <pid>...", -EINVAL);
    int status = 0;
    for (int i = 1; i < argc; i++) {
        int64_t pid;
        if (!parse_i64(argv[i], &pid) || pid < 0) {
            status = sh_error(sh, "kill", argv[i], -EINVAL);
            continue;
        }
        struct process *p = process_find((pid_t)pid);
        if (p && p == process_current()) {
            sh_printf(sh, "kill: refusing to terminate this shell; use 'exit'\n");
            status = 1;
            continue;
        }
        int r = process_kill((pid_t)pid);
        if (r == -EPERM)
            sh_printf(sh, "\x1b[91mkill:\x1b[0m ACCESS DENIED - pid %ld is a core Imperial system task\n", pid);
        else if (r < 0)
            status = sh_error(sh, "kill", argv[i], r);
        else
            sh_printf(sh, "Termination order delivered to pid %ld.\n", pid);
        if (r < 0)
            status = 1;
    }
    return status;
}

static int cmd_run(struct shell *sh, int argc, char **argv)
{
    if (argc < 2)
        return sh_error(sh, "run", "usage: run <program> [args...] [&]", -EINVAL);
    char line[SHELL_LINE_MAX] = "";
    for (int i = 1; i < argc; i++) {
        bool quote = strchr(argv[i], ' ') != NULL;
        if (quote) strlcat(line, "\"", sizeof(line));
        strlcat(line, argv[i], sizeof(line));
        if (quote) strlcat(line, "\"", sizeof(line));
        strlcat(line, " ", sizeof(line));
    }
    if (shell_find(argv[1])) {
        sh_printf(sh, "run: '%s' is a built-in command, not a program\n", argv[1]);
        return 1;
    }
    return shell_execute(sh, line);
}

static int cmd_sched(struct shell *sh, int argc, char **argv)
{
    struct sched_stats st;
    sched_get_stats(&st);
    sh_heading(sh, "SCHEDULER");
    sh_printf(sh, "  Policy            round-robin, preemptive, %d ms time slice, 1 kHz tick\n", SCHED_TIME_SLICE_MS);
    sh_printf(sh, "  Context switches  %lu\n  Preemptions       %lu\n", st.context_switches, st.preemptions);
    sh_printf(sh, "  Runnable now      %lu\n  CPU busy          %lu%%\n", st.runnable,
              st.total_ticks ? 100 - st.idle_ticks * 100 / st.total_ticks : 0);
    return 0;
}

static int cmd_droid(struct shell *sh, int argc, char **argv)
{
    if (argc < 2 || strcmp(argv[1], "list") == 0) {
        sh_heading(sh, "DROID CONTROL");
        for (size_t i = 0; i < droid_count(); i++) {
            struct droid_info d;
            droid_get(i, &d);
            sh_printf(sh, "  %-10s %s%-8s\x1b[0m pid %-4d work %-10lu %s\n", d.name,
                      d.running ? "\x1b[32m" : "\x1b[90m", d.running ? "ONLINE" : "OFFLINE", d.pid, d.work_units,
                      d.status);
            sh_printf(sh, "             \x1b[90m%s\x1b[0m\n", d.role);
        }
        sh_printf(sh, "  usage: droid start|stop <name>\n");
        return 0;
    }
    if (argc < 3)
        return sh_error(sh, "droid", "usage: droid start|stop <name>", -EINVAL);
    int r;
    if (strcmp(argv[1], "start") == 0)
        r = droid_start(argv[2]);
    else if (strcmp(argv[1], "stop") == 0)
        r = droid_stop(argv[2]);
    else
        return sh_error(sh, "droid", argv[1], -EINVAL);
    if (r < 0)
        return sh_error(sh, "droid", argv[2], r);
    sh_printf(sh, "%s-droid: %s order acknowledged.\n", argv[2], argv[1]);
    return 0;
}

static int cmd_wait(struct shell *sh, int argc, char **argv)
{
    uint64_t ms;
    if (argc < 2 || !parse_u64(argv[1], &ms))
        return sh_error(sh, "sleep", "usage: sleep <milliseconds>", -EINVAL);
    sched_sleep_ms(MIN(ms, 600000ULL));
    return 0;
}

const struct shell_cmd shell_cmds_proc[] = {
    { "ps",     "PROCESS CONTROL", "ps",                 "Fleet Operations: process table", cmd_ps },
    { "kill",   "PROCESS CONTROL", "kill <pid>...",      "terminate processes", cmd_kill },
    { "run",    "PROCESS CONTROL", "run <prog> [args] [&]", "start a ring-3 program from /bin", cmd_run },
    { "sched",  "PROCESS CONTROL", "sched",              "scheduler statistics", cmd_sched },
    { "droid",  "PROCESS CONTROL", "droid [list|start|stop <name>]", "Droid Control: kernel services", cmd_droid },
    { "sleep",  "PROCESS CONTROL", "sleep <ms>",         "pause the shell", cmd_wait },
    { NULL, NULL, NULL, NULL, NULL },
};
