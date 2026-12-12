/*
 * IMPERIAL TERMINAL - the VADOS command shell.
 *
 * Runs as a kernel thread attached to a tty (the system console or a GUI
 * terminal window). Features: line editing (cursor keys, Home/End, Delete),
 * history (Up/Down), Tab completion of commands and paths, quoting, output
 * redirection (> and >>), background jobs (&) and execution of ring-3
 * programs from /bin.
 */
#include "shell.h"
#include "heap.h"
#include "kprintf.h"
#include "kstring.h"
#include "log.h"
#include "process.h"
#include "sched.h"
#include "tty.h"
#include "vfs.h"

static const struct shell_cmd *const tables[] = {
    shell_cmds_system, shell_cmds_fs, shell_cmds_proc, shell_cmds_net, shell_cmds_util,
};

const struct shell_cmd *shell_find(const char *name)
{
    for (size_t t = 0; t < ARRAY_SIZE(tables); t++)
        for (const struct shell_cmd *c = tables[t]; c->name; c++)
            if (strcmp(c->name, name) == 0)
                return c;
    return NULL;
}

/* ---- output -------------------------------------------------------------- */

void sh_write(struct shell *sh, const char *s, size_t len)
{
    if (sh->redirect) {
        /* strip ANSI colour sequences from redirected output */
        size_t start = 0;
        for (size_t i = 0; i < len; i++) {
            if (s[i] == '\x1b') {
                if (i > start)
                    vfs_write(sh->redirect, s + start, i - start);
                while (i < len && !isalpha(s[i]))
                    i++;
                start = i + 1;
            }
        }
        if (start < len)
            vfs_write(sh->redirect, s + start, len - start);
        return;
    }
    tty_write(sh->tty, s, len);
}

struct sh_buf {
    struct shell *sh;
    char data[256];
    size_t n;
};

static void sh_sink(void *ctx, char c)
{
    struct sh_buf *b = ctx;
    b->data[b->n++] = c;
    if (b->n == sizeof(b->data)) {
        sh_write(b->sh, b->data, b->n);
        b->n = 0;
    }
}

int sh_printf(struct shell *sh, const char *fmt, ...)
{
    struct sh_buf b = { .sh = sh, .n = 0 };
    va_list ap;
    va_start(ap, fmt);
    int n = fmt_format(sh_sink, &b, fmt, ap);
    va_end(ap);
    if (b.n)
        sh_write(sh, b.data, b.n);
    return n;
}

int sh_error(struct shell *sh, const char *cmd, const char *what, int err)
{
    if (what)
        sh_printf(sh, "\x1b[91m%s:\x1b[0m %s: %s\n", cmd, what, vfs_strerror(err));
    else
        sh_printf(sh, "\x1b[91m%s:\x1b[0m %s\n", cmd, vfs_strerror(err));
    return 1;
}

void sh_heading(struct shell *sh, const char *title)
{
    sh_printf(sh, "\x1b[31m//\x1b[0m \x1b[97m%s\x1b[0m\n", title);
}

/* ---- tokenizer ------------------------------------------------------------ */

struct parsed {
    int argc;
    char *argv[SHELL_ARGS_MAX + 1];
    char *redirect_path;
    bool redirect_append;
    bool background;
    char storage[SHELL_LINE_MAX * 2];
};

static int tokenize(const char *line, struct parsed *p)
{
    memset(p, 0, sizeof(*p));
    char *out = p->storage;
    char *end = p->storage + sizeof(p->storage) - 1;
    const char *s = line;
    enum { NONE, REDIR, REDIR_APPEND } pending = NONE;

    for (;;) {
        while (isspace(*s))
            s++;
        if (!*s)
            break;
        if (*s == '>') {
            pending = (s[1] == '>') ? REDIR_APPEND : REDIR;
            s += (s[1] == '>') ? 2 : 1;
            continue;
        }
        if (*s == '&' && (s[1] == 0 || isspace(s[1]))) {
            p->background = true;
            s++;
            continue;
        }
        char *tok = out;
        char quote = 0;
        while (*s && (quote || (!isspace(*s) && *s != '>'))) {
            if (quote && *s == quote) {
                quote = 0;
                s++;
                continue;
            }
            if (!quote && (*s == '"' || *s == '\'')) {
                quote = *s++;
                continue;
            }
            if (*s == '\\' && s[1]) {
                s++;
            }
            if (out >= end)
                return -E2BIG;
            *out++ = *s++;
        }
        if (quote)
            return -EINVAL;
        *out++ = 0;
        if (pending != NONE) {
            p->redirect_path = tok;
            p->redirect_append = pending == REDIR_APPEND;
            pending = NONE;
        } else {
            if (p->argc >= SHELL_ARGS_MAX)
                return -E2BIG;
            p->argv[p->argc++] = tok;
        }
    }
    if (pending != NONE)
        return -EINVAL;
    p->argv[p->argc] = NULL;
    return 0;
}

/* ---- program execution ------------------------------------------------------ */

static int run_program(struct shell *sh, struct parsed *p)
{
    char path[VADOS_PATH_MAX];
    const char *name = p->argv[0];
    if (strchr(name, '/'))
        strlcpy(path, name, sizeof(path));
    else
        snprintf(path, sizeof(path), "/bin/%s", name);

    struct vados_stat st;
    if (vfs_stat(path, sh->cwd, &st) < 0) {
        sh_printf(sh, "\x1b[91m%s:\x1b[0m unknown command. Type 'help' for the Imperial command list.\n", name);
        return 127;
    }
    struct process *self = process_current();
    pid_t pid = process_spawn_user(path, p->argc, p->argv, sh->tty, sh->cwd,
                                   p->background ? 0 : self->pid);
    if (pid < 0)
        return sh_error(sh, name, path, pid);
    if (p->background) {
        sh_printf(sh, "[%d] %s dispatched to the background\n", pid, name);
        return 0;
    }
    sh->tty->foreground = pid;
    int code = 0;
    pid_t r = process_wait(pid, &code);
    sh->tty->foreground = 0;
    if (r < 0) {
        /* we were interrupted (our own kill): leave the child to the reaper */
        return 130;
    }
    if (code >= 128 && code < 160)
        sh_printf(sh, "\x1b[33m[%s exited with status %d]\x1b[0m\n", name, code);
    return code;
}

int shell_execute(struct shell *sh, const char *line)
{
    struct parsed *p = kmalloc(sizeof(*p));
    if (!p)
        return sh_error(sh, "shell", NULL, -ENOMEM);
    int r = tokenize(line, p);
    if (r < 0) {
        kfree(p);
        return sh_error(sh, "shell", "parse error", r == -EINVAL ? -EINVAL : r);
    }
    if (p->argc == 0) {
        kfree(p);
        return 0;
    }

    if (p->redirect_path) {
        struct file *f;
        int flags = O_WRONLY | O_CREAT | (p->redirect_append ? O_APPEND : O_TRUNC);
        r = vfs_open(p->redirect_path, flags, sh->cwd, &f);
        if (r < 0) {
            sh_error(sh, "shell", p->redirect_path, r);
            kfree(p);
            return 1;
        }
        sh->redirect = f;
    }

    const struct shell_cmd *cmd = shell_find(p->argv[0]);
    if (cmd)
        r = cmd->fn(sh, p->argc, p->argv);
    else
        r = run_program(sh, p);

    if (sh->redirect) {
        vfs_close(sh->redirect);
        sh->redirect = NULL;
    }
    sh->last_status = r;
    kfree(p);
    return r;
}

/* ---- line editor -------------------------------------------------------------- */

#define PROMPT "\x1b[31m[\x1b[97mIMPERIAL\x1b[31m@\x1b[97mVADOS\x1b[31m]\x1b[0m > "

static void redraw(struct shell *sh, const char *buf, size_t len, size_t pos, size_t old_len)
{
    tty_write(sh->tty, "\r", 1);
    tty_write(sh->tty, PROMPT, strlen(PROMPT));
    tty_write(sh->tty, buf, len);
    for (size_t i = len; i < old_len; i++)
        tty_write(sh->tty, " ", 1);
    for (size_t i = len; i < old_len; i++)
        tty_write(sh->tty, "\b", 1);
    for (size_t i = pos; i < len; i++)
        tty_write(sh->tty, "\b", 1);
}

static void complete(struct shell *sh, char *buf, size_t *len, size_t *pos)
{
    /* find the word being completed */
    size_t start = *pos;
    while (start > 0 && buf[start - 1] != ' ')
        start--;
    char word[SHELL_LINE_MAX];
    size_t wlen = *pos - start;
    memcpy(word, buf + start, wlen);
    word[wlen] = 0;

    char match[VADOS_NAME_MAX + 1] = "";
    int matches = 0;
    bool first_word = true;
    for (size_t i = 0; i < start; i++)
        if (buf[i] != ' ')
            first_word = false;

    if (first_word && !strchr(word, '/')) {
        for (size_t t = 0; t < ARRAY_SIZE(tables); t++)
            for (const struct shell_cmd *c = tables[t]; c->name; c++)
                if (strncmp(c->name, word, wlen) == 0) {
                    if (matches++ == 0)
                        strlcpy(match, c->name, sizeof(match));
                }
    } else {
        /* path completion */
        char dir[VADOS_PATH_MAX] = ".";
        const char *base = word;
        char *slash = strrchr(word, '/');
        if (slash) {
            size_t dl = (size_t)(slash - word);
            if (dl == 0)
                strlcpy(dir, "/", sizeof(dir));
            else {
                memcpy(dir, word, dl);
                dir[dl] = 0;
            }
            base = slash + 1;
        }
        struct file *f;
        if (vfs_open(dir, O_RDONLY | O_DIRECTORY, sh->cwd, &f) == 0) {
            struct vados_dirent ent;
            size_t blen = strlen(base);
            for (uint64_t i = 0; vfs_readdir(f, i, &ent) == 0; i++) {
                if (strncmp(ent.name, base, blen) == 0) {
                    if (matches++ == 0)
                        strlcpy(match, ent.name, sizeof(match));
                }
            }
            vfs_close(f);
        }
        if (matches == 1) {
            /* rebuild the full word */
            char full[VADOS_PATH_MAX];
            size_t prefix = (size_t)(base - word);
            memcpy(full, word, prefix);
            full[prefix] = 0;
            strlcat(full, match, sizeof(full));
            strlcpy(match, full, sizeof(match));
        }
    }
    if (matches != 1)
        return;
    size_t mlen = strlen(match);
    if (start + mlen + (*len - *pos) + 1 >= SHELL_LINE_MAX)
        return;
    memmove(buf + start + mlen, buf + *pos, *len - *pos);
    memcpy(buf + start, match, mlen);
    *len = start + mlen + (*len - *pos);
    *pos = start + mlen;
}

/* Returns length, or -1 when the tty hung up / the shell must exit. */
static int read_line(struct shell *sh, char *buf)
{
    size_t len = 0, pos = 0;
    int hist_idx = sh->hist_count;
    buf[0] = 0;
    tty_write(sh->tty, PROMPT, strlen(PROMPT));

    for (;;) {
        struct key_event ev;
        int r = tty_getkey(sh->tty, &ev, 0);
        if (r < 0)
            return -1;
        size_t old_len = len;

        if (ev.mods & MOD_CTRL) {
            if (ev.key == 'c' || ev.key == 'C') {
                tty_write(sh->tty, "^C\n", 3);
                len = pos = 0;
                buf[0] = 0;
                tty_write(sh->tty, PROMPT, strlen(PROMPT));
            } else if (ev.key == 'l' || ev.key == 'L') {
                tty_write(sh->tty, "\x1b[2J", 4);
                redraw(sh, buf, len, pos, 0);
            }
            continue;
        }
        switch (ev.key) {
        case KEY_ENTER:
            buf[len] = 0;
            tty_write(sh->tty, "\n", 1);
            return (int)len;
        case KEY_BACKSPACE:
            if (pos > 0) {
                memmove(buf + pos - 1, buf + pos, len - pos);
                pos--;
                len--;
                redraw(sh, buf, len, pos, old_len);
            }
            break;
        case KEY_DELETE:
            if (pos < len) {
                memmove(buf + pos, buf + pos + 1, len - pos - 1);
                len--;
                redraw(sh, buf, len, pos, old_len);
            }
            break;
        case KEY_LEFT:
            if (pos > 0) {
                pos--;
                tty_write(sh->tty, "\b", 1);
            }
            break;
        case KEY_RIGHT:
            if (pos < len) {
                tty_write(sh->tty, buf + pos, 1);
                pos++;
            }
            break;
        case KEY_HOME:
            pos = 0;
            redraw(sh, buf, len, pos, old_len);
            break;
        case KEY_END:
            pos = len;
            redraw(sh, buf, len, pos, old_len);
            break;
        case KEY_UP:
        case KEY_DOWN:
            if (ev.key == KEY_UP && hist_idx > 0)
                hist_idx--;
            else if (ev.key == KEY_DOWN && hist_idx < sh->hist_count)
                hist_idx++;
            else
                break;
            if (hist_idx < sh->hist_count)
                strlcpy(buf, sh->history[hist_idx % SHELL_HISTORY], SHELL_LINE_MAX);
            else
                buf[0] = 0;
            len = pos = strlen(buf);
            redraw(sh, buf, len, pos, old_len);
            break;
        case KEY_TAB:
            complete(sh, buf, &len, &pos);
            redraw(sh, buf, len, pos, old_len);
            break;
        default:
            if (ev.key >= 0x20 && ev.key < 0x7F && len + 1 < SHELL_LINE_MAX) {
                memmove(buf + pos + 1, buf + pos, len - pos);
                buf[pos++] = (char)ev.key;
                len++;
                if (pos == len)
                    tty_write(sh->tty, buf + pos - 1, 1);
                else
                    redraw(sh, buf, len, pos, old_len);
            }
            break;
        }
    }
}

static void add_history(struct shell *sh, const char *line)
{
    if (sh->hist_count > 0 && strcmp(sh->history[(sh->hist_count - 1) % SHELL_HISTORY], line) == 0)
        return;
    strlcpy(sh->history[sh->hist_count % SHELL_HISTORY], line, SHELL_LINE_MAX);
    sh->hist_count++;
}

static void banner(struct shell *sh)
{
    sh_printf(sh, "\n\x1b[31m  ==============================================================\x1b[0m\n");
    sh_printf(sh, "\x1b[97m   VADOS IMPERIAL COMMAND INTERFACE\x1b[0m   \x1b[90m//\x1b[0m  %s\n", sh->tty->name);
    sh_printf(sh, "\x1b[31m  ==============================================================\x1b[0m\n");
    void *motd;
    size_t sz;
    if (vfs_read_file("/etc/motd", "/", &motd, &sz, 4096) == 0) {
        sh_printf(sh, "\x1b[36m%s\x1b[0m", (char *)motd);
        kfree(motd);
    }
    sh_printf(sh, "Type \x1b[97mhelp\x1b[0m for commands. \x1b[31mWELCOME TO THE DARK SIDE.\x1b[0m\n\n");
}

static int shell_main(void *arg)
{
    struct shell *sh = arg;
    char *line = kmalloc(SHELL_LINE_MAX);
    if (!line)
        return 1;
    process_current()->tty = sh->tty;
    banner(sh);
    while (!sh->exit_requested && !process_should_exit()) {
        int n = read_line(sh, line);
        if (n < 0)
            break;
        if (n == 0)
            continue;
        add_history(sh, line);
        shell_execute(sh, line);
    }
    kfree(line);
    kfree(sh);
    return 0;
}

int shell_spawn(struct tty *tty, const char *name, bool protected_task)
{
    struct shell *sh = kzalloc(sizeof(*sh));
    if (!sh)
        return -ENOMEM;
    sh->tty = tty;
    sh->interactive = true;
    strlcpy(sh->cwd, "/", sizeof(sh->cwd));
    struct process *p = process_create_kernel(name, shell_main, sh,
                                              protected_task ? PROC_FLAG_PROTECTED : PROC_FLAG_KILLABLE);
    if (!p) {
        kfree(sh);
        return -ENOMEM;
    }
    p->tty = tty;
    return p->pid;
}
