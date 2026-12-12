/* FLEET OPERATIONS: live process table with termination control. */
#include "../core/gui_internal.h"
#include "heap.h"
#include "kprintf.h"
#include "kstring.h"
#include "process.h"
#include "sched.h"
#include "timer.h"

#define MAXP 128
#define ROW_H 20
#define HEAD_Y 64

struct fleet {
    struct vados_procinfo *cur, *prev;
    size_t ncur, nprev;
    uint64_t prev_ticks, cur_ticks;
    int sel_pid;
    int scroll;
    char status[96];
    uint32_t status_color;
    uint64_t last_refresh;
    struct ui_rect btn_kill, btn_term, btn_refresh;
    struct sched_stats st;
};

static int cpu_pct(struct fleet *f, size_t i)
{
    uint64_t dt = f->cur_ticks - f->prev_ticks;
    if (!dt)
        return 0;
    for (size_t k = 0; k < f->nprev; k++)
        if (f->prev[k].pid == f->cur[i].pid) {
            uint64_t d = f->cur[i].cpu_ticks - f->prev[k].cpu_ticks;
            return (int)MIN(100, d * 100 / dt);
        }
    return 0;
}

static void refresh(struct fleet *f)
{
    struct vados_procinfo *tmp = f->prev;
    f->prev = f->cur;
    f->nprev = f->ncur;
    f->cur = tmp;
    f->prev_ticks = f->cur_ticks;
    f->ncur = process_snapshot(f->cur, MAXP);
    sched_get_stats(&f->st);
    f->cur_ticks = f->st.total_ticks;
}

static int sel_index(struct fleet *f)
{
    for (size_t i = 0; i < f->ncur; i++)
        if (f->cur[i].pid == f->sel_pid)
            return (int)i;
    return -1;
}

static void set_status(struct fleet *f, uint32_t color, const char *fmt, int a)
{
    snprintf(f->status, sizeof(f->status), fmt, a);
    f->status_color = color;
}

static void do_kill(struct window *w)
{
    struct fleet *f = w->state;
    const struct theme *th = theme_get();
    int i = sel_index(f);
    if (i < 0) {
        strlcpy(f->status, "Select a task first.", sizeof(f->status));
        f->status_color = th->amber;
        return;
    }
    int pid = f->cur[i].pid;
    struct process *self = process_current();
    if (pid == self->pid) {
        set_status(f, th->amber, "pid %d is the Command Center itself - not terminated.", pid);
        return;
    }
    int r = process_kill(pid);
    if (r == -EPERM)
        set_status(f, th->critical, "ACCESS DENIED: pid %d is a core Imperial system task.", pid);
    else if (r < 0)
        set_status(f, th->critical, "Termination of pid %d failed.", pid);
    else
        set_status(f, th->success, "Termination order delivered to pid %d.", pid);
    refresh(f);
}

static void fleet_paint(struct window *w, struct canvas *c)
{
    struct fleet *f = w->state;
    const struct theme *th = theme_get();
    ui_clear(c);
    char buf[128];
    /* summary strip */
    snprintf(buf, sizeof(buf), "%zu TASKS   %lu RUNNABLE   %lu CONTEXT SWITCHES   %lu PREEMPTIONS", f->ncur,
             f->st.runnable, f->st.context_switches, f->st.preemptions);
    gfx_fill_rect(c, 0, 0, c->w, 30, th->panel);
    gfx_text_spaced(c, 12, 7, buf, ui_font, th->text2, 0);
    f->btn_kill = (struct ui_rect){ c->w - 130, 36, 118, 24 };
    f->btn_refresh = (struct ui_rect){ c->w - 236, 36, 98, 24 };
    ui_button(c, f->btn_kill, "TERMINATE", true, sel_index(f) >= 0);
    ui_button(c, f->btn_refresh, "REFRESH", false, true);
    gfx_text(c, 12, 40, "Select a task, then TERMINATE (or press Del).", ui_font, th->steel);

    static const char *const cols[] = { "PID", "PPID", "STATE", "TYPE", "CPU", "MEMORY", "NAME" };
    static const int colx[] = { 12, 64, 120, 210, 280, 336, 420 };
    gfx_fill_rect(c, 0, HEAD_Y, c->w, ROW_H + 2, th->bg);
    for (size_t k = 0; k < ARRAY_SIZE(cols); k++)
        gfx_text(c, colx[k], HEAD_Y + 3, cols[k], ui_bold, th->steel);
    int list_y = HEAD_Y + ROW_H + 4;
    int visible = (c->h - list_y - 28) / ROW_H;
    int si = sel_index(f);
    if (si >= 0) {
        if (si < f->scroll) f->scroll = si;
        if (si >= f->scroll + visible) f->scroll = si - visible + 1;
    }
    f->scroll = CLAMP(f->scroll, 0, MAX(0, (int)f->ncur - visible));
    for (int row = 0; row < visible && f->scroll + row < (int)f->ncur; row++) {
        size_t i = (size_t)(f->scroll + row);
        struct vados_procinfo *p = &f->cur[i];
        int y = list_y + row * ROW_H;
        bool sel = p->pid == f->sel_pid;
        ui_row_highlight(c, 2, y, c->w - 4, ROW_H, sel, wm_focused() == w);
        uint32_t col = p->state == PROC_ZOMBIE ? th->steel : th->text;
        snprintf(buf, sizeof(buf), "%d", p->pid);
        gfx_text(c, colx[0], y + 2, buf, ui_font, col);
        snprintf(buf, sizeof(buf), "%d", p->ppid);
        gfx_text(c, colx[1], y + 2, buf, ui_font, th->text2);
        uint32_t sc = p->state == PROC_RUNNING ? th->red : p->state == PROC_READY ? th->amber : th->text2;
        gfx_text(c, colx[2], y + 2, proc_state_name((enum proc_state)p->state), ui_font, sc);
        gfx_text(c, colx[3], y + 2, (p->flags & 1) ? "user" : "kernel", ui_font, (p->flags & 1) ? th->amber : th->text2);
        int pct = cpu_pct(f, i);
        snprintf(buf, sizeof(buf), "%3d%%", pct);
        gfx_text(c, colx[4], y + 2, buf, ui_font, pct > 50 ? th->red : th->text2);
        snprintf(buf, sizeof(buf), "%6lu KiB", p->mem_bytes / 1024);
        gfx_text(c, colx[5], y + 2, buf, ui_font, th->text2);
        snprintf(buf, sizeof(buf), "%s%s", p->name, (p->flags & 2) ? "  [core]" : "");
        ui_text_clipped(c, colx[6], y + 2, c->w - colx[6] - 8, buf, ui_font, col);
    }
    gfx_fill_rect(c, 0, c->h - 26, c->w, 26, th->panel);
    gfx_text(c, 12, c->h - 21, f->status[0] ? f->status : "Ready.", ui_font, f->status[0] ? f->status_color : th->steel);
}

static void fleet_key(struct window *w, const struct key_event *ev)
{
    struct fleet *f = w->state;
    if (!ev->pressed)
        return;
    int i = sel_index(f);
    switch (ev->key) {
    case KEY_UP: i = i <= 0 ? 0 : i - 1; break;
    case KEY_DOWN: i = MIN(i + 1, (int)f->ncur - 1); break;
    case KEY_HOME: i = 0; break;
    case KEY_END: i = (int)f->ncur - 1; break;
    case KEY_PGUP: i = MAX(0, i - 10); break;
    case KEY_PGDN: i = MIN((int)f->ncur - 1, i + 10); break;
    case KEY_DELETE: case 'k': case 'K': do_kill(w); wm_invalidate(w); return;
    case 'r': case 'R': refresh(f); wm_invalidate(w); return;
    default: return;
    }
    if (i >= 0 && i < (int)f->ncur)
        f->sel_pid = f->cur[i].pid;
    wm_invalidate(w);
}

static void fleet_mouse(struct window *w, int x, int y, int kind, uint8_t b, int wheel)
{
    UNUSED(b);
    struct fleet *f = w->state;
    if (kind == M_WHEEL) {
        f->scroll += wheel * 3;
        wm_invalidate(w);
        return;
    }
    if (kind != M_DOWN && kind != M_DOUBLE)
        return;
    if (ui_hit(f->btn_kill, x, y)) {
        do_kill(w);
    } else if (ui_hit(f->btn_refresh, x, y)) {
        refresh(f);
    } else {
        int list_y = HEAD_Y + ROW_H + 4;
        int row = (y - list_y) / ROW_H;
        if (y >= list_y && row >= 0 && f->scroll + row < (int)f->ncur)
            f->sel_pid = f->cur[f->scroll + row].pid;
    }
    wm_invalidate(w);
}

static void fleet_tick(struct window *w, uint64_t now)
{
    struct fleet *f = w->state;
    if (now - f->last_refresh >= 1000) {
        f->last_refresh = now;
        refresh(f);
        wm_invalidate(w);
    }
}

static void fleet_destroy(struct window *w)
{
    struct fleet *f = w->state;
    kfree(f->cur);
    kfree(f->prev);
    kfree(f);
}

static struct window *fleet_open(const char *arg)
{
    UNUSED(arg);
    struct fleet *f = kzalloc(sizeof(*f));
    if (!f)
        return NULL;
    f->cur = kcalloc(MAXP, sizeof(struct vados_procinfo));
    f->prev = kcalloc(MAXP, sizeof(struct vados_procinfo));
    struct window *w = f->cur && f->prev ? wm_create(&app_fleet, "FLEET OPERATIONS", 720, 520) : NULL;
    if (!w) {
        kfree(f->cur);
        kfree(f->prev);
        kfree(f);
        return NULL;
    }
    refresh(f);
    refresh(f);
    f->sel_pid = -1;
    w->state = f;
    w->paint = fleet_paint;
    w->key = fleet_key;
    w->mouse = fleet_mouse;
    w->tick = fleet_tick;
    w->destroy = fleet_destroy;
    return w;
}

const struct app_def app_fleet = {
    "Fleet Operations", "Processes and threads: inspect and terminate", ICON_FLEET, true, fleet_open, "Fleet Ops",
};
