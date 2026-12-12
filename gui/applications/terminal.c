/*
 * Imperial Terminal: a GUI window bound to its own tty running a shell.
 * The window renders the tty's character grid incrementally into its
 * surface. Closing the window hangs up the tty (the shell sees EOF and
 * exits); the tty is freed once no process references it any more.
 */
#include "../core/gui_internal.h"
#include "cpu.h"
#include "heap.h"
#include "log.h"
#include "kstring.h"
#include "process.h"
#include "sched.h"
#include "shell.h"
#include "term.h"
#include "tty.h"

#define PAD 6

struct term_app {
    struct tty *tty;
    pid_t shell_pid;
    uint64_t seen_version;
};

/* ttys of closed windows wait here until their last user is gone */
#define MAX_ORPHANS 16
static struct tty *orphans[MAX_ORPHANS];

static bool tty_in_use(struct tty *t)
{
    bool used = false;
    uint64_t f = irq_save();
    for (struct process *p = sched_process_list(); p; p = p->next_all)
        if (p->tty == t && p->state != PROC_ZOMBIE)
            used = true;
    irq_restore(f);
    return used;
}

static void reap_orphans(void)
{
    for (int i = 0; i < MAX_ORPHANS; i++)
        if (orphans[i] && !tty_in_use(orphans[i])) {
            tty_destroy(orphans[i]);
            orphans[i] = NULL;
        }
}

static void term_paint(struct window *w, struct canvas *c)
{
    struct term_app *t = w->state;
    const struct theme *th = theme_get();
    if (w->surface_fresh) {
        gfx_fill_rect(c, 0, 0, c->w, c->h, th->term_palette[0]);
        gfx_vline(c, 0, 0, c->h, th->dark_red);
    }
    t->seen_version = t->tty->term->version;
    term_render(t->tty->term, c, PAD, PAD, ui_font, th->term_palette, wm_focused() == w, w->surface_fresh);
}

static void term_key(struct window *w, const struct key_event *ev)
{
    struct term_app *t = w->state;
    tty_input_key(t->tty, ev);
}

static void term_mouse(struct window *w, int x, int y, int kind, uint8_t b, int wheel)
{
    UNUSED(w); UNUSED(x); UNUSED(y); UNUSED(kind); UNUSED(b); UNUSED(wheel);
}

static void term_tick(struct window *w, uint64_t now)
{
    UNUSED(now);
    struct term_app *t = w->state;
    reap_orphans();
    if (t->tty->term->version != t->seen_version)
        wm_invalidate(w);
    struct process *p = process_find(t->shell_pid);
    if (!p || p->state == PROC_ZOMBIE)
        wm_close(w);    /* shell exited ('exit') */
}

static void term_destroy_cb(struct window *w)
{
    struct term_app *t = w->state;
    tty_hangup(t->tty);
    process_kill(t->shell_pid);
    bool parked = false;
    for (int i = 0; i < MAX_ORPHANS && !parked; i++)
        if (!orphans[i]) {
            orphans[i] = t->tty;
            parked = true;
        }
    if (!parked)
        klog_warn("TERMINAL: orphan table full, leaking a tty");
    kfree(t);
}

static struct window *term_open(const char *arg)
{
    UNUSED(arg);
    int cols = 96, rows = 28;
    struct window *w = wm_create(&app_terminal, "IMPERIAL TERMINAL", cols * 8 + 2 * PAD, rows * 16 + 2 * PAD);
    if (!w)
        return NULL;
    cols = (w->w - 2 * PAD) / 8;
    rows = (w->h - 2 * PAD) / 16;
    struct term_app *t = kzalloc(sizeof(*t));
    if (t)
        t->tty = tty_create("term", cols, rows, false);
    if (!t || !t->tty) {
        kfree(t);
        wm_close(w);
        return NULL;
    }
    t->tty->owner = w;
    int pid = shell_spawn(t->tty, "imperial-term", false);
    if (pid < 0) {
        tty_destroy(t->tty);
        kfree(t);
        wm_close(w);
        return NULL;
    }
    t->shell_pid = pid;
    w->state = t;
    w->paint = term_paint;
    w->key = term_key;
    w->mouse = term_mouse;
    w->tick = term_tick;
    w->destroy = term_destroy_cb;
    wm_focus(w);
    return w;
}

const struct app_def app_terminal = {
    "Imperial Terminal", "Command shell with history and completion", ICON_TERMINAL, false, term_open, "Terminal",
};

const struct app_def *const gui_apps[] = {
    &app_terminal, &app_fleet, &app_archives, &app_monitor, &app_droids,
    &app_network, &app_alerts, &app_settings, &app_editor,
};
const int gui_app_count = ARRAY_SIZE(gui_apps);
