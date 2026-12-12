/*
 * Window manager: z-ordered window list, focus, frames, geometry.
 * The list runs bottom -> top through `above`; the top window has focus
 * unless it is minimised.
 */
#include "../core/gui_internal.h"
#include "heap.h"
#include "kstring.h"
#include "log.h"
#include "timer.h"

static struct window *bottom, *top;
static int next_id = 1;
static int cascade;

struct window *wm_bottom(void) { return bottom; }
struct window *wm_top(void) { return top; }

int wm_count(void)
{
    int n = 0;
    for (struct window *w = bottom; w; w = w->above)
        n++;
    return n;
}

struct window *wm_focused(void)
{
    for (struct window *w = top; w; w = w->below)
        if (!w->minimized)
            return w;
    return NULL;
}

void wm_frame_rect(const struct window *w, int *x, int *y, int *fw, int *fh)
{
    *x = w->x - BORDER;
    *y = w->y - TITLE_H - BORDER;
    *fw = w->w + 2 * BORDER;
    *fh = w->h + TITLE_H + 2 * BORDER;
}

static void damage_window(struct window *w)
{
    int x, y, fw, fh;
    wm_frame_rect(w, &x, &y, &fw, &fh);
    gui_damage(x - 8, y - 8, fw + 16, fh + 16);   /* includes the drop shadow */
}

static void unlink_window(struct window *w)
{
    if (w->below)
        w->below->above = w->above;
    else
        bottom = w->above;
    if (w->above)
        w->above->below = w->below;
    else
        top = w->below;
    w->above = w->below = NULL;
}

static void push_top(struct window *w)
{
    w->below = top;
    w->above = NULL;
    if (top)
        top->above = w;
    else
        bottom = w;
    top = w;
}

static bool alloc_surface(struct window *w)
{
    struct canvas *s = canvas_create(w->w, w->h);
    if (!s)
        return false;
    if (w->surface)
        canvas_destroy(w->surface);
    w->surface = s;
    w->surface_fresh = true;
    w->dirty = true;
    return true;
}

struct window *wm_create(const struct app_def *app, const char *title, int cw, int ch)
{
    int sw = gui_screen_w(), sh = gui_screen_h() - TASKBAR_H;
    cw = MIN(cw, sw - 2 * BORDER);
    ch = MIN(ch, sh - TITLE_H - 2 * BORDER);
    struct window *w = kzalloc(sizeof(*w));
    if (!w)
        return NULL;
    w->id = next_id++;
    strlcpy(w->title, title, sizeof(w->title));
    w->app = app;
    w->w = cw;
    w->h = ch;
    w->min_w = MIN(cw, 320);
    w->min_h = MIN(ch, 160);
    /* centre, cascading successive windows */
    w->x = (sw - cw) / 2 + cascade * 28 - 56;
    w->y = (sh - ch - TITLE_H) / 2 + TITLE_H + cascade * 24 - 48;
    cascade = (cascade + 1) % 5;
    w->x = CLAMP(w->x, BORDER, sw - cw - BORDER);
    w->y = CLAMP(w->y, TITLE_H + BORDER, sh - ch - BORDER);
    if (!alloc_surface(w)) {
        kfree(w);
        return NULL;
    }
    w->opened_ms = timer_ms();
    push_top(w);
    damage_window(w);
    return w;
}

void wm_close(struct window *w)
{
    if (!w)
        return;
    damage_window(w);
    unlink_window(w);
    if (w->destroy)
        w->destroy(w);
    canvas_destroy(w->surface);
    kfree(w);
    struct window *f = wm_focused();
    if (f)
        damage_window(f);       /* its frame changes to the focused style */
}

void wm_focus(struct window *w)
{
    if (!w)
        return;
    struct window *prev = wm_focused();
    w->minimized = false;
    if (top != w) {
        unlink_window(w);
        push_top(w);
    }
    damage_window(w);
    if (prev && prev != w)
        damage_window(prev);
}

struct window *wm_find_app(const struct app_def *app)
{
    for (struct window *w = top; w; w = w->below)
        if (w->app == app)
            return w;
    return NULL;
}

struct window *wm_window_at(int x, int y)
{
    for (struct window *w = top; w; w = w->below) {
        if (w->minimized)
            continue;
        int fx, fy, fw, fh;
        wm_frame_rect(w, &fx, &fy, &fw, &fh);
        if (x >= fx && y >= fy && x < fx + fw && y < fy + fh)
            return w;
    }
    return NULL;
}

void wm_invalidate(struct window *w)
{
    if (w)
        w->dirty = true;
}

void wm_invalidate_all(void)
{
    for (struct window *w = bottom; w; w = w->above) {
        w->dirty = true;
        w->surface_fresh = true;
    }
}

void wm_set_title(struct window *w, const char *title)
{
    if (strcmp(w->title, title) == 0)
        return;
    strlcpy(w->title, title, sizeof(w->title));
    int x, y, fw, fh;
    wm_frame_rect(w, &x, &y, &fw, &fh);
    gui_damage(x, y, fw, TITLE_H + BORDER);
}

void wm_minimize(struct window *w)
{
    damage_window(w);
    w->minimized = true;
    struct window *f = wm_focused();
    if (f)
        damage_window(f);
}

void wm_toggle_maximize(struct window *w)
{
    damage_window(w);
    int nx, ny, nw, nh;
    if (w->maximized) {
        nx = w->rx; ny = w->ry; nw = w->rw; nh = w->rh;
    } else {
        w->rx = w->x; w->ry = w->y; w->rw = w->w; w->rh = w->h;
        nx = BORDER;
        ny = TITLE_H + BORDER;
        nw = gui_screen_w() - 2 * BORDER;
        nh = gui_screen_h() - TASKBAR_H - TITLE_H - 2 * BORDER;
    }
    int ow = w->w, oh = w->h;
    w->w = nw;
    w->h = nh;
    if (!alloc_surface(w)) {
        w->w = ow;     /* out of memory: keep the old geometry */
        w->h = oh;
        return;
    }
    w->x = nx;
    w->y = ny;
    w->maximized = !w->maximized;
    if (w->resized)
        w->resized(w);
    damage_window(w);
}

void wm_move(struct window *w, int x, int y)
{
    int sw = gui_screen_w(), sh = gui_screen_h() - TASKBAR_H;
    /* keep at least part of the title bar reachable */
    x = CLAMP(x, 60 - w->w, sw - 60);
    y = CLAMP(y, TITLE_H + BORDER, sh - 8);
    if (x == w->x && y == w->y)
        return;
    damage_window(w);
    w->x = x;
    w->y = y;
    damage_window(w);
}

void wm_focus_next(void)
{
    /* Alt+Tab: bring the bottom-most window to the top (cycles all) */
    if (!bottom || bottom == top) {
        if (top && top->minimized)
            wm_focus(top);
        return;
    }
    wm_focus(bottom);
}

int wm_titlebar_hit(const struct window *w, int x, int y)
{
    int fx, fy, fw, fh;
    wm_frame_rect(w, &fx, &fy, &fw, &fh);
    if (y < fy || y >= fy + TITLE_H + BORDER || x < fx || x >= fx + fw)
        return 0;
    int bx = fx + fw - 34;
    if (x >= bx)
        return 2;
    if (x >= bx - 30)
        return 3;
    if (x >= bx - 60)
        return 4;
    return 1;
}

void wm_draw_frame(struct canvas *c, struct window *w, bool focused)
{
    const struct theme *th = theme_get();
    int fx, fy, fw, fh;
    wm_frame_rect(w, &fx, &fy, &fw, &fh);
    /* drop shadow */
    gfx_blend_rect(c, fx + 6, fy + fh, fw, 6, 0x000000, 110);
    gfx_blend_rect(c, fx + fw, fy + 6, 6, fh - 6, 0x000000, 110);

    uint32_t bar = focused ? gfx_mix(th->panel, th->dark_red, 70) : th->panel;
    gfx_fill_rect(c, fx, fy, fw, TITLE_H + BORDER, bar);
    gfx_rect(c, fx, fy, fw, fh, focused ? th->red : gfx_mix(th->bg, th->steel, 90));
    if (focused)
        gfx_fill_rect(c, fx, fy, fw, 2, th->red);
    /* app glyph + title */
    if (w->app)
        ui_icon(c, fx + 18, fy + TITLE_H / 2 + 1, 16, w->app->icon, focused ? th->red : th->steel);
    gfx_text_spaced(c, fx + 34, fy + 7, w->title, ui_bold, focused ? th->text : th->text2, 1);
    /* buttons: minimise, maximise, close */
    int bx = fx + fw - 34;
    int cy = fy + TITLE_H / 2 + 1;
    gfx_fill_rect(c, bx, fy + 3, 31, TITLE_H - 4, focused ? th->dark_red : gfx_mix(th->panel, th->steel, 30));
    gfx_line(c, bx + 11, cy - 5, bx + 20, cy + 4, th->text);
    gfx_line(c, bx + 20, cy - 5, bx + 11, cy + 4, th->text);
    gfx_rect(c, bx - 24, cy - 5, 11, 10, th->text2);
    if (w->maximized)
        gfx_rect(c, bx - 21, cy - 8, 11, 10, th->text2);
    gfx_hline(c, bx - 54, cy + 4, 11, th->text2);
}

void wm_tick_all(uint64_t now)
{
    for (struct window *w = bottom, *next; w; w = next) {
        next = w->above;        /* tick may close the window */
        if (w->tick)
            w->tick(w, now);
    }
}

void wm_paint_dirty(void)
{
    for (struct window *w = bottom; w; w = w->above) {
        if (!w->dirty)
            continue;
        w->dirty = false;
        if (w->paint)
            w->paint(w, w->surface);
        w->surface_fresh = false;
        if (!w->minimized)
            gui_damage(w->x, w->y, w->w, w->h);
    }
}
