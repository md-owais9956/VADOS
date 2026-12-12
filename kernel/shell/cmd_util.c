/* UTILITY commands. */
#include "shell.h"
#include "gui.h"
#include "heap.h"
#include "kstring.h"
#include "log.h"
#include "power.h"
#include "sched.h"
#include "tty.h"
#include "vfs.h"

static const char *const categories[] = { "SYSTEM", "FILESYSTEM", "PROCESS CONTROL", "NETWORK", "UTILITY" };
extern const struct shell_cmd shell_cmds_util[];

static const struct shell_cmd *const all_tables[] = {
    shell_cmds_system, shell_cmds_fs, shell_cmds_proc, shell_cmds_net, shell_cmds_util,
};

static int cmd_help(struct shell *sh, int argc, char **argv)
{
    if (argc > 1) {
        const struct shell_cmd *c = shell_find(argv[1]);
        if (!c) {
            sh_printf(sh, "help: no such command '%s'\n", argv[1]);
            return 1;
        }
        sh_printf(sh, "\x1b[97m%s\x1b[0m - %s\n  usage: %s\n", c->name, c->help, c->usage);
        return 0;
    }
    sh_printf(sh, "\n\x1b[31m IMPERIAL COMMAND INTERFACE\x1b[0m\n");
    for (size_t k = 0; k < ARRAY_SIZE(categories); k++) {
        sh_printf(sh, "\n\x1b[97m %s:\x1b[0m\n", categories[k]);
        for (size_t t = 0; t < ARRAY_SIZE(all_tables); t++)
            for (const struct shell_cmd *c = all_tables[t]; c->name; c++)
                if (strcmp(c->category, categories[k]) == 0)
                    sh_printf(sh, "   \x1b[31m%-10s\x1b[0m %s\n", c->name, c->help);
    }
    sh_printf(sh, "\n Programs in /bin run in ring 3: hello, sysinfo, fileio, ls, cat, memtest, ...\n");
    sh_printf(sh, " Redirect output with > or >>, run in the background with &. 'help <cmd>' for usage.\n\n");
    return 0;
}

static int cmd_clear(struct shell *sh, int argc, char **argv)
{
    term_clear(sh->tty->term);
    if (sh->tty->on_output)
        sh->tty->on_output(sh->tty);
    return 0;
}

static int cmd_echo(struct shell *sh, int argc, char **argv)
{
    for (int i = 1; i < argc; i++)
        sh_printf(sh, "%s%s", argv[i], i + 1 < argc ? " " : "");
    sh_printf(sh, "\n");
    return 0;
}

static int cmd_history(struct shell *sh, int argc, char **argv)
{
    int start = sh->hist_count > SHELL_HISTORY ? sh->hist_count - SHELL_HISTORY : 0;
    for (int i = start; i < sh->hist_count; i++)
        sh_printf(sh, "  %3d  %s\n", i + 1, sh->history[i % SHELL_HISTORY]);
    return 0;
}

static int cmd_reboot(struct shell *sh, int argc, char **argv)
{
    sh_printf(sh, "Synchronising archives and restarting the Imperial command system...\n");
    vfs_sync_all();
    sched_sleep_ms(200);
    power_reboot();
}

static int cmd_shutdown(struct shell *sh, int argc, char **argv)
{
    sh_printf(sh, "Synchronising archives. Powering down. The Empire will endure.\n");
    vfs_sync_all();
    sched_sleep_ms(200);
    power_shutdown();
}

static int cmd_gui(struct shell *sh, int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "windows") == 0) {
        char *buf = kmalloc(2048);
        if (!buf)
            return sh_error(sh, "gui", NULL, -ENOMEM);
        gui_describe(buf, 2048);
        sh_printf(sh, "%s", buf);
        kfree(buf);
        return 0;
    }
    if (argc > 1)
        return sh_error(sh, "gui", "usage: gui [windows]", -EINVAL);
    int r = gui_start();
    if (r < 0)
        return sh_error(sh, "gui", NULL, r);
    return 0;
}

static int cmd_exit(struct shell *sh, int argc, char **argv)
{
    if (sh->tty == console_tty()) {
        sh_printf(sh, "The system console cannot be closed. Use 'shutdown' or 'reboot'.\n");
        return 1;
    }
    sh->exit_requested = true;
    return 0;
}

const struct shell_cmd shell_cmds_util[] = {
    { "help",     "UTILITY", "help [command]", "list commands or describe one", cmd_help },
    { "clear",    "UTILITY", "clear",          "clear the terminal", cmd_clear },
    { "echo",     "UTILITY", "echo <text>",    "print text (use > file to write files)", cmd_echo },
    { "history",  "UTILITY", "history",        "command history", cmd_history },
    { "gui",      "UTILITY", "gui [windows]",  "start/show the Imperial Command Center; 'gui windows' lists windows", cmd_gui },
    { "exit",     "UTILITY", "exit",           "close this terminal window", cmd_exit },
    { "reboot",   "UTILITY", "reboot",         "restart the system", cmd_reboot },
    { "shutdown", "UTILITY", "shutdown",       "power off (ACPI S5)", cmd_shutdown },
    { NULL, NULL, NULL, NULL, NULL },
};
