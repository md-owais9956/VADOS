/* DROID CONTROL: start and stop managed kernel service droids. */
#include "../core/gui_internal.h"
#include "droids.h"
#include "heap.h"
#include "kprintf.h"
#include "kstring.h"
#include "timer.h"

#define ROW_H 54

struct droidctl {
    int sel;
    char status[96];
    uint32_t status_color;
    struct ui_rect b_start, b_stop;
    uint64_t last;
};

static void act(struct window *w, bool start)
{
    struct droidctl *d = w->state;
    const struct theme *th = theme_get();
    struct droid_info di;
    if (!droid_get((size_t)d->sel, &di))
        return;
    int r = start ? droid_start(di.name) : droid_stop(di.name);
    if (r < 0)
        snprintf(d->status, sizeof(d->status), "%s %s failed (%d)", start ? "Activating" : "Deactivating", di.name, r);
    else
        snprintf(d->status, sizeof(d->status), "%s %s.", di.name, start ? "activated" : "deactivation ordered");
    d->status_color = r < 0 ? th->critical : th->success;
    wm_invalidate(w);
}

static void dc_paint(struct window *w, struct canvas *c)
{
    struct droidctl *d = w->state;
    const struct theme *th = theme_get();
    ui_clear(c);
    gfx_fill_rect(c, 0, 0, c->w, 36, th->panel);
    gfx_text_spaced(c, 12, 10, "MANAGED SERVICE DROIDS", ui_bold, th->text2, 1);
    d->b_start = (struct ui_rect){ c->w - 196, 6, 90, 24 };
    d->b_stop = (struct ui_rect){ c->w - 100, 6, 90, 24 };
    struct droid_info sel;
    bool have = droid_get((size_t)d->sel, &sel);
    ui_button(c, d->b_start, "ACTIVATE", true, have && !sel.running);
    ui_button(c, d->b_stop, "STAND DOWN", false, have && sel.running);
    char buf[128];
    uint64_t now = timer_ms();
    for (size_t i = 0; i < droid_count(); i++) {
        struct droid_info di;
        if (!droid_get(i, &di))
            continue;
        int y = 44 + (int)i * ROW_H;
        ui_row_highlight(c, 4, y, c->w - 8, ROW_H - 4, (int)i == d->sel, wm_focused() == w);
        ui_icon(c, 30, y + 24, 26, ICON_DROIDS, di.running ? th->red : th->steel);
        gfx_text(c, 56, y + 6, di.name, ui_bold, th->text);
        ui_text_clipped(c, 200, y + 6, c->w - 320, di.role, ui_font, th->text2);
        ui_status_dot(c, c->w - 100, y + 14, di.running ? th->success : th->steel);
        gfx_text(c, c->w - 90, y + 6, di.running ? "ACTIVE" : "OFFLINE", ui_font, di.running ? th->success : th->steel);
        if (di.running)
            snprintf(buf, sizeof(buf), "pid %d  |  up %lus  |  %lu work units  |  %s", di.pid, (now - di.started_ms) / 1000,
                     di.work_units, di.status);
        else
            snprintf(buf, sizeof(buf), "%lu work units completed  |  %s", di.work_units, di.status[0] ? di.status : "standing by");
        ui_text_clipped(c, 56, y + 26, c->w - 70, buf, ui_font, th->steel);
    }
    gfx_fill_rect(c, 0, c->h - 26, c->w, 26, th->panel);
    gfx_text(c, 10, c->h - 21, d->status[0] ? d->status : "Up/Down select   A activate   S stand down",
             ui_font, d->status[0] ? d->status_color : th->steel);
}

static void dc_key(struct window *w, const struct key_event *ev)
{
    struct droidctl *d = w->state;
    if (!ev->pressed)
        return;
    switch (ev->key) {
    case KEY_UP: if (d->sel > 0) d->sel--; break;
    case KEY_DOWN: if (d->sel < (int)droid_count() - 1) d->sel++; break;
    case 'a': case 'A': case KEY_ENTER: act(w, true); break;
    case 's': case 'S': case KEY_DELETE: act(w, false); break;
    default: return;
    }
    wm_invalidate(w);
}

static void dc_mouse(struct window *w, int x, int y, int kind, uint8_t b, int wheel)
{
    UNUSED(b); UNUSED(wheel);
    struct droidctl *d = w->state;
    if (kind != M_DOWN && kind != M_DOUBLE)
        return;
    if (ui_hit(d->b_start, x, y))
        act(w, true);
    else if (ui_hit(d->b_stop, x, y))
        act(w, false);
    else if (y >= 44) {
        int i = (y - 44) / ROW_H;
        if (i < (int)droid_count())
            d->sel = i;
    }
    wm_invalidate(w);
}

static void dc_tick(struct window *w, uint64_t now)
{
    struct droidctl *d = w->state;
    if (now - d->last >= 1000) {
        d->last = now;
        wm_invalidate(w);
    }
}

static void dc_destroy(struct window *w) { kfree(w->state); }

static struct window *dc_open(const char *arg)
{
    UNUSED(arg);
    struct droidctl *d = kzalloc(sizeof(*d));
    struct window *w = d ? wm_create(&app_droids, "DROID CONTROL", 680, 44 + (int)droid_count() * ROW_H + 32) : NULL;
    if (!w) {
        kfree(d);
        return NULL;
    }
    w->state = d;
    w->paint = dc_paint;
    w->key = dc_key;
    w->mouse = dc_mouse;
    w->tick = dc_tick;
    w->destroy = dc_destroy;
    return w;
}

const struct app_def app_droids = {
    "Droid Control", "Start and stop managed service droids", ICON_DROIDS, true, dc_open, "Droids",
};
