/* Taskbar, launcher, notification toasts and desktop icons. */
#include "gui_internal.h"
#include "kprintf.h"
#include "kstring.h"
#include "log.h"
#include "net.h"
#include "pmm.h"
#include "power.h"
#include "timer.h"
#include "vfs.h"

/* ---- desktop icons ---- */
static int icon_sel = 0;

static struct ui_rect icon_rect(int i)
{
    int per_col = (gui_screen_h() - TASKBAR_H - 24) / ICON_CELL_H;
    if (per_col < 1)
        per_col = 1;
    return (struct ui_rect){ 16 + (i / per_col) * ICON_CELL_W, 16 + (i % per_col) * ICON_CELL_H, ICON_CELL_W - 8, ICON_CELL_H - 6 };
}

void desktop_draw_icons(struct canvas *c)
{
    const struct theme *th = theme_get();
    bool desktop_focus = wm_focused() == NULL && !launcher_is_open();
    for (int i = 0; i < gui_app_count; i++) {
        struct ui_rect r = icon_rect(i);
        if (r.x >= c->clip_x1 || r.y >= c->clip_y1 || r.x + r.w <= c->clip_x0 || r.y + r.h <= c->clip_y0)
            continue;
        bool sel = i == icon_sel;
        if (sel) {
            gfx_blend_rect(c, r.x, r.y, r.w, r.h, th->dark_red, desktop_focus ? 120 : 60);
            gfx_rect(c, r.x, r.y, r.w, r.h, desktop_focus ? th->red : th->dark_red);
        }
        gfx_blend_rect(c, r.x + r.w / 2 - 22, r.y + 6, 44, 40, th->panel, 200);
        gfx_rect(c, r.x + r.w / 2 - 22, r.y + 6, 44, 40, gfx_mix(th->panel, th->steel, 80));
        ui_icon(c, r.x + r.w / 2, r.y + 26, 26, gui_apps[i]->icon, sel ? th->red : th->text2);
        char shortn[13];
        strlcpy(shortn, gui_apps[i]->label, sizeof(shortn));
        int tw = gfx_text_width(shortn, ui_font);
        gfx_text(c, r.x + (r.w - tw) / 2 + 1, r.y + 53, shortn, ui_font, 0x000000);
        gfx_text(c, r.x + (r.w - tw) / 2, r.y + 52, shortn, ui_font, sel ? th->text : th->text2);
    }
}

static void damage_icon(int i)
{
    struct ui_rect r = icon_rect(i);
    gui_damage(r.x - 1, r.y - 1, r.w + 2, r.h + 2);
}

bool desktop_click(int x, int y, bool dbl)
{
    for (int i = 0; i < gui_app_count; i++) {
        if (ui_hit(icon_rect(i), x, y)) {
            damage_icon(icon_sel);
            icon_sel = i;
            damage_icon(i);
            if (dbl)
                gui_launch(gui_apps[i], NULL);
            return true;
        }
    }
    return false;
}

void desktop_key(const struct key_event *ev)
{
    int per_col = (gui_screen_h() - TASKBAR_H - 24) / ICON_CELL_H;
    int old = icon_sel;
    switch (ev->key) {
    case KEY_UP: icon_sel--; break;
    case KEY_DOWN: icon_sel++; break;
    case KEY_LEFT: icon_sel -= per_col; break;
    case KEY_RIGHT: icon_sel += per_col; break;
    case KEY_ENTER: gui_launch(gui_apps[icon_sel], NULL); return;
    default: return;
    }
    icon_sel = CLAMP(icon_sel, 0, gui_app_count - 1);
    damage_icon(old);
    damage_icon(icon_sel);
}

/* ---- launcher ---- */
enum { LX_CONSOLE = 0, LX_REBOOT, LX_SHUTDOWN, LX_COUNT };
static const char *const extra_names[LX_COUNT] = { "Text Console", "Restart", "Shut Down" };
static const enum app_icon extra_icons[LX_COUNT] = { ICON_CONSOLE, ICON_POWER, ICON_POWER };
static bool launcher_open;
static int launcher_sel;
#define LAUNCHER_ROW 44
#define LAUNCHER_W 360

bool launcher_is_open(void) { return launcher_open; }

void launcher_rect(int *x, int *y, int *w, int *h)
{
    int rows = gui_app_count + LX_COUNT;
    *w = LAUNCHER_W;
    *h = 64 + rows * LAUNCHER_ROW + 14;
    *x = 0;
    *y = gui_screen_h() - TASKBAR_H - *h;
}

static void damage_launcher(void)
{
    int x, y, w, h;
    launcher_rect(&x, &y, &w, &h);
    gui_damage(x, y, w + 8, h);
    gui_damage(0, gui_screen_h() - TASKBAR_H, 140, TASKBAR_H);
}

void launcher_toggle(void)
{
    launcher_open = !launcher_open;
    launcher_sel = 0;
    damage_launcher();
    damage_icon(icon_sel);
}

void launcher_close(void)
{
    if (launcher_open)
        launcher_toggle();
}

static void launcher_activate(int i)
{
    launcher_close();
    if (i < gui_app_count) {
        gui_launch(gui_apps[i], NULL);
        return;
    }
    switch (i - gui_app_count) {
    case LX_CONSOLE:
        gui_switch_to_console();
        break;
    case LX_REBOOT:
        vfs_sync_all();
        power_reboot();
    case LX_SHUTDOWN:
        vfs_sync_all();
        power_shutdown();
    }
}

void launcher_draw(struct canvas *c)
{
    if (!launcher_open)
        return;
    const struct theme *th = theme_get();
    int x, y, w, h;
    launcher_rect(&x, &y, &w, &h);
    gfx_blend_rect(c, x + w, y + 8, 8, h - 8, 0x000000, 110);
    gfx_fill_rect(c, x, y, w, h, th->bg2);
    gfx_rect(c, x, y, w, h, th->red);
    gfx_fill_rect(c, x, y, w, 3, th->red);
    logo_draw(c, x + 32, y + 32, 18, th->red, th->steel, th->bg2);
    gfx_text_spaced(c, x + 62, y + 14, "IMPERIAL COMMAND", ui_bold, th->text, 2);
    gfx_text(c, x + 62, y + 32, "Select a station  (arrows, Enter)", ui_font, th->steel);
    int rows = gui_app_count + LX_COUNT;
    for (int i = 0; i < rows; i++) {
        int ry = y + 60 + i * LAUNCHER_ROW + (i >= gui_app_count ? 8 : 0);
        if (i == gui_app_count)
            gfx_hline(c, x + 12, ry - 5, w - 24, gfx_mix(th->bg2, th->steel, 60));
        bool sel = i == launcher_sel;
        ui_row_highlight(c, x + 4, ry, w - 8, LAUNCHER_ROW - 4, sel, true);
        const char *name = i < gui_app_count ? gui_apps[i]->name : extra_names[i - gui_app_count];
        const char *desc = i < gui_app_count ? gui_apps[i]->desc : "";
        enum app_icon ic = i < gui_app_count ? gui_apps[i]->icon : extra_icons[i - gui_app_count];
        ui_icon(c, x + 28, ry + 20, 22, ic, sel ? th->red : th->text2);
        gfx_text(c, x + 52, ry + (desc[0] ? 3 : 11), name, ui_bold, sel ? th->text : th->text2);
        if (desc[0])
            ui_text_clipped(c, x + 52, ry + 20, w - 64, desc, ui_font, th->steel);
    }
}

bool launcher_click(int px, int py)
{
    int x, y, w, h;
    launcher_rect(&x, &y, &w, &h);
    if (px < x || py < y || px >= x + w || py >= y + h)
        return false;
    int rows = gui_app_count + LX_COUNT;
    for (int i = 0; i < rows; i++) {
        int ry = y + 60 + i * LAUNCHER_ROW + (i >= gui_app_count ? 8 : 0);
        if (py >= ry && py < ry + LAUNCHER_ROW - 4) {
            launcher_activate(i);
            return true;
        }
    }
    return true;
}

void launcher_key(const struct key_event *ev)
{
    int rows = gui_app_count + LX_COUNT;
    switch (ev->key) {
    case KEY_ESC: launcher_close(); return;
    case KEY_UP: launcher_sel = (launcher_sel + rows - 1) % rows; break;
    case KEY_DOWN: launcher_sel = (launcher_sel + 1) % rows; break;
    case KEY_HOME: launcher_sel = 0; break;
    case KEY_END: launcher_sel = rows - 1; break;
    case KEY_ENTER: launcher_activate(launcher_sel); return;
    default: return;
    }
    damage_launcher();
}

/* ---- taskbar ---- */
#define TB_START_W 128
#define TB_BTN_MAX 168
#define TB_BTN_MIN 40

/* Button width so that every window fits between the start button and the tray. */
static int tb_button_width(void)
{
    int n = wm_count();
    int avail = gui_screen_w() - 520 - (TB_START_W + 4);
    if (n == 0)
        return TB_BTN_MAX;
    return CLAMP(avail / n, TB_BTN_MIN, TB_BTN_MAX);
}

void taskbar_draw(struct canvas *c)
{
    const struct theme *th = theme_get();
    int sw = gui_screen_w(), y = gui_screen_h() - TASKBAR_H;
    if (c->clip_y1 <= y)
        return;
    gfx_fill_rect(c, 0, y, sw, TASKBAR_H, th->bg);
    gfx_hline(c, 0, y, sw, th->dark_red);
    gfx_hline(c, 0, y + 1, sw, gfx_mix(th->bg, th->red, 60));
    /* start button */
    uint32_t sb = launcher_open ? th->dark_red : th->panel;
    gfx_fill_rect(c, 4, y + 5, TB_START_W - 8, TASKBAR_H - 10, sb);
    gfx_rect(c, 4, y + 5, TB_START_W - 8, TASKBAR_H - 10, launcher_open ? th->red : gfx_mix(th->panel, th->steel, 70));
    logo_draw(c, 24, y + TASKBAR_H / 2, 11, th->red, th->steel, sb);
    gfx_text_spaced(c, 42, y + 14, "VADOS", ui_bold, th->text, 3);
    /* window buttons */
    int bx = TB_START_W + 4, bw = tb_button_width();
    struct window *focus = wm_focused();
    for (struct window *w = wm_bottom(); w; w = w->above) {
        if (bx + bw > sw - 520)
            break;
        bool f = w == focus;
        uint32_t bg = f ? gfx_mix(th->panel, th->dark_red, 90) : th->panel;
        gfx_fill_rect(c, bx, y + 5, bw - 6, TASKBAR_H - 10, bg);
        if (f)
            gfx_fill_rect(c, bx, y + TASKBAR_H - 8, bw - 6, 3, th->red);
        if (w->app)
            ui_icon(c, bx + 16, y + TASKBAR_H / 2, 16, w->app->icon, w->minimized ? th->steel : th->red);
        if (bw > 72)
            ui_text_clipped(c, bx + 30, y + 14, bw - 42, w->title, ui_font, w->minimized ? th->steel : th->text);
        bx += bw;
    }
    /* tray: network, cpu, memory, clock */
    char buf[48];
    int tx = sw - 412;
    struct netif *nif = net_default();
    char ip[16];
    ui_status_dot(c, tx + 6, y + 22, nif && nif->configured ? th->success : nif ? th->amber : th->critical);
    snprintf(buf, sizeof(buf), "NET %s", nif && nif->configured ? ip_to_str(nif->ip, ip) : nif ? "NO LEASE" : "OFFLINE");
    gfx_text(c, tx + 16, y + 14, buf, ui_font, th->text2);
    const struct gui_metrics *m = gui_metrics();
    snprintf(buf, sizeof(buf), "CPU %3d%%", m->cpu_now);
    gfx_text(c, tx + 166, y + 6, buf, ui_font, m->cpu_now > 85 ? th->critical : th->text2);
    ui_bar(c, tx + 166, y + 26, 64, 8, (uint64_t)m->cpu_now, 100, th->red);
    snprintf(buf, sizeof(buf), "MEM %3d%%", m->mem_now);
    gfx_text(c, tx + 240, y + 6, buf, ui_font, th->text2);
    ui_bar(c, tx + 240, y + 26, 64, 8, (uint64_t)m->mem_now, 100, th->steel);
    struct rtc_time t;
    rtc_read(&t);
    snprintf(buf, sizeof(buf), "%02u:%02u:%02u", t.hour, t.minute, t.second);
    gfx_text(c, sw - 92, y + 6, buf, ui_bold, th->text);
    snprintf(buf, sizeof(buf), "%04u-%02u-%02u", t.year, t.month, t.day);
    gfx_text(c, sw - 92, y + 24, buf, ui_font, th->steel);
    if (th->vader) {
        gfx_fill_rect(c, tx - 100, y + 12, 88, 20, th->dark_red);
        gfx_text(c, tx - 96, y + 14, "VADER MODE", ui_font, th->text);
    }
}

bool taskbar_click(int x, int y)
{
    UNUSED(y);
    if (x < TB_START_W) {
        launcher_toggle();
        return true;
    }
    int bx = TB_START_W + 4, bw = tb_button_width();
    struct window *focus = wm_focused();
    for (struct window *w = wm_bottom(); w; w = w->above) {
        if (bx + bw > gui_screen_w() - 520)
            break;
        if (x >= bx && x < bx + bw - 6) {
            if (w == focus)
                wm_minimize(w);
            else
                wm_focus(w);
            gui_damage(0, gui_screen_h() - TASKBAR_H, gui_screen_w(), TASKBAR_H);
            return true;
        }
        bx += bw;
    }
    return false;
}

/* ---- toasts (fed from the kernel notification ring) ---- */
#define MAX_TOASTS 4
#define TOAST_W 360
#define TOAST_H 62
#define TOAST_MS 6000
static struct { struct notification n; uint64_t shown; } toasts[MAX_TOASTS];
static int ntoasts;
static uint64_t next_note;
static bool toasts_primed;

static void damage_toasts(void)
{
    gui_damage(gui_screen_w() - TOAST_W - 20, 10, TOAST_W + 20, MAX_TOASTS * (TOAST_H + 8) + 10);
}

void toasts_tick(uint64_t now)
{
    if (!toasts_primed) {
        /* only notifications raised after the desktop started become toasts */
        next_note = notify_next_id();
        toasts_primed = true;
    }
    bool changed = false;
    struct notification n;
    while (notify_read(next_note, &n)) {
        next_note = n.id + 1;
        if (ntoasts == MAX_TOASTS) {
            memmove(&toasts[0], &toasts[1], sizeof(toasts[0]) * (MAX_TOASTS - 1));
            ntoasts--;
        }
        toasts[ntoasts].n = n;
        toasts[ntoasts].shown = now;
        ntoasts++;
        changed = true;
    }
    while (ntoasts > 0 && now - toasts[0].shown > TOAST_MS) {
        memmove(&toasts[0], &toasts[1], sizeof(toasts[0]) * (MAX_TOASTS - 1));
        ntoasts--;
        changed = true;
    }
    if (changed)
        damage_toasts();
}

void toasts_draw(struct canvas *c)
{
    const struct theme *th = theme_get();
    int x = gui_screen_w() - TOAST_W - 16;
    for (int i = 0; i < ntoasts; i++) {
        int y = 16 + i * (TOAST_H + 8);
        uint32_t accent = toasts[i].n.level >= LOG_ERROR ? th->critical : toasts[i].n.level == LOG_WARN ? th->amber
                          : toasts[i].n.level == LOG_OK ? th->success : th->steel;
        gfx_blend_rect(c, x + 5, y + 5, TOAST_W, TOAST_H, 0x000000, 100);
        gfx_fill_rect(c, x, y, TOAST_W, TOAST_H, th->panel);
        gfx_rect(c, x, y, TOAST_W, TOAST_H, gfx_mix(th->panel, accent, 140));
        gfx_fill_rect(c, x, y, 4, TOAST_H, accent);
        ui_icon(c, x + 26, y + 22, 20, ICON_ALERTS, accent);
        ui_text_clipped(c, x + 48, y + 8, TOAST_W - 56, toasts[i].n.title, ui_bold, th->text);
        ui_text_clipped(c, x + 48, y + 28, TOAST_W - 56, toasts[i].n.text, ui_font, th->text2);
        char ts[24];
        snprintf(ts, sizeof(ts), "T+%lus", toasts[i].n.ms / 1000);
        gfx_text(c, x + TOAST_W - 8 - gfx_text_width(ts, ui_font), y + 44, ts, ui_font, th->steel);
    }
}
