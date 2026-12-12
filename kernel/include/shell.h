#ifndef VADOS_SHELL_H
#define VADOS_SHELL_H

#include "types.h"
#include "abi/vados_abi.h"

struct tty;
struct file;

#define SHELL_LINE_MAX 256
#define SHELL_HISTORY  32
#define SHELL_ARGS_MAX 32

struct shell {
    struct tty *tty;
    char cwd[VADOS_PATH_MAX];
    char history[SHELL_HISTORY][SHELL_LINE_MAX];
    int hist_count;
    struct file *redirect;      /* output redirection target, if any */
    int last_status;
    bool exit_requested;
    bool interactive;
};

struct shell_cmd {
    const char *name;
    const char *category;
    const char *usage;
    const char *help;
    int (*fn)(struct shell *sh, int argc, char **argv);
};

/* Start a shell kernel thread bound to `tty`. Returns its pid. */
int shell_spawn(struct tty *tty, const char *name, bool protected_task);

/* Execute one command line (used by the shell loop, scripts and tests). */
int shell_execute(struct shell *sh, const char *line);

int sh_printf(struct shell *sh, const char *fmt, ...) PRINTF_FMT(2, 3);
void sh_write(struct shell *sh, const char *s, size_t len);
/* Print "<cmd>: <message>" for a negative errno and return 1. */
int sh_error(struct shell *sh, const char *cmd, const char *what, int err);
void sh_heading(struct shell *sh, const char *title);

/* command tables (one per category file) */
extern const struct shell_cmd shell_cmds_system[];
extern const struct shell_cmd shell_cmds_fs[];
extern const struct shell_cmd shell_cmds_proc[];
extern const struct shell_cmd shell_cmds_net[];
extern const struct shell_cmd shell_cmds_util[];

const struct shell_cmd *shell_find(const char *name);

#endif
