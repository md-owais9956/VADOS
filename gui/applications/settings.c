/* SYSTEM CONFIGURATION: theme, animations, sound, mouse speed; saved to /disk/VADOS.CFG. */
#include "../core/gui_internal.h"
#include "fb.h"
#include "heap.h"
#include "kprintf.h"
#include "kstring.h"
#include "pmm.h"
#include "sound.h"
#include "version.h"
#include "vfs.h"

enum { S_VADER, S_ANIM, S_SOUND, S_MOUSE, S_COUNT };
#define ROW_Y0 50
#define ROW_H 56

struct settings {
    int sel;
    char status[128];
    uint32_t status_color;
    struct ui_rect rows[S_COUNT], b_save, b_minus, b_plus;
};

static void change(struct window *w, int item, int dir)
{
    struct gui_config *cfg = gui_config();
    switch (item) {
    case S_VADER: cfg->vader = !cfg->vader; break;
    case S_ANIM: cfg->animations = !cfg->animations; break;
    case S_SOUND:
        cfg->sound = !cfg->sound;
        break;
    case S_MOUSE: cfg->mouse_speed = CLAMP(cfg->mouse_speed + dir * 25, 25, 400); break;
    }
    gui_config_apply();
    if (item == S_SOUND && cfg->sound)
        sound_play(SOUND_CLICK);
    struct settings *s = w->state;
    s->status[0] = 0;
    wm_invalidate(w);
}

static void save(struct window *w)
{
    struct settings *s = w->state;
    const struct theme *th = theme_get();
    int r = gui_config_save();
    if (r < 0)
        snprintf(s->status, sizeof(s->status), "Save failed: %s (persistent storage at /disk required)", vfs_strerror(r));
    else
        strlcpy(s->status, "Configuration saved to /disk/VADOS.CFG", sizeof(s->status));
    s->status_color = r < 0 ? th->critical : th->success;
    wm_invalidate(w);
}

static void st_paint(struct window *w, struct canvas *c)
{
    struct settings *s = w->state;
    const struct theme *th = theme_get();
    struct gui_config *cfg = gui_config();
    ui_clear(c);
    gfx_fill_rect(c, 0, 0, c->w, 36, th->panel);
    gfx_text_spaced(c, 12, 10, "SYSTEM CONFIGURATION", ui_bold, th->text2, 1);
    static const char *const names[S_COUNT] = { "Vader Mode", "Animations", "Sound effects", "Mouse speed" };
    static const char *const descs[S_COUNT] = {
        "Darker palette, red-only accents, reduced decoration",
        "Window open effects (always off in Vader Mode)",
        "Original PC-speaker tones for startup, alerts and clicks",
        "Pointer acceleration factor",
    };
    char buf[64];
    for (int i = 0; i < S_COUNT; i++) {
        int y = ROW_Y0 + i * ROW_H;
        s->rows[i] = (struct ui_rect){ 6, y, c->w - 12, ROW_H - 6 };
        ui_row_highlight(c, 6, y, c->w - 12, ROW_H - 6, i == s->sel, wm_focused() == w);
        gfx_text(c, 20, y + 8, names[i], ui_bold, th->text);
        gfx_text(c, 20, y + 28, descs[i], ui_font, th->steel);
        int cx = c->w - 80;
        if (i == S_MOUSE) {
            s->b_minus = (struct ui_rect){ c->w - 170, y + 12, 28, 24 };
            s->b_plus = (struct ui_rect){ c->w - 54, y + 12, 28, 24 };
            ui_button(c, s->b_minus, "-", false, cfg->mouse_speed > 25);
            ui_button(c, s->b_plus, "+", false, cfg->mouse_speed < 400);
            snprintf(buf, sizeof(buf), "%d%%", cfg->mouse_speed);
            gfx_text_centered(c, c->w - 98, y + 16, buf, ui_bold, th->text);
        } else {
            bool on = i == S_VADER ? cfg->vader : i == S_ANIM ? cfg->animations : cfg->sound;
            ui_toggle(c, cx, y + 14, on, i == s->sel);
        }
    }
    int y = ROW_Y0 + S_COUNT * ROW_H + 6;
    s->b_save = (struct ui_rect){ 20, y, 180, 28 };
    ui_button(c, s->b_save, "SAVE CONFIGURATION", true, true);
    if (s->status[0])
        ui_text_clipped(c, 212, y + 6, c->w - 220, s->status, ui_font, s->status_color);

    ui_panel(c, 10, y + 44, c->w - 20, c->h - y - 54, "SYSTEM");
    const struct fb_info *fi = fb_get_info();
    struct pmm_stats ps;
    pmm_get_stats(&ps);
    snprintf(buf, sizeof(buf), "VADOS %s \"%s\"", VADOS_VERSION, VADOS_CODENAME);
    ui_kv(c, 22, y + 74, 120, "Release", buf);
    snprintf(buf, sizeof(buf), "%ux%u, %u bpp", fi->width, fi->height, fi->bpp);
    ui_kv(c, 22, y + 94, 120, "Display", buf);
    snprintf(buf, sizeof(buf), "%lu MiB usable", ps.total_pages * PAGE_SIZE >> 20);
    ui_kv(c, 22, y + 114, 120, "Memory", buf);
    ui_kv(c, 22, y + 134, 120, "Theme", th->name);
    gfx_text(c, 22, c->h - 26, "Up/Down select   Space/Left/Right change   S save", ui_font, th->steel);
}

static void st_key(struct window *w, const struct key_event *ev)
{
    struct settings *s = w->state;
    if (!ev->pressed)
        return;
    switch (ev->key) {
    case KEY_UP: s->sel = (s->sel + S_COUNT - 1) % S_COUNT; break;
    case KEY_DOWN: s->sel = (s->sel + 1) % S_COUNT; break;
    case ' ': case KEY_ENTER: case KEY_RIGHT: change(w, s->sel, 1); return;
    case KEY_LEFT: change(w, s->sel, -1); return;
    case 's': case 'S': save(w); return;
    default: return;
    }
    wm_invalidate(w);
}

static void st_mouse(struct window *w, int x, int y, int kind, uint8_t b, int wheel)
{
    UNUSED(b); UNUSED(wheel);
    struct settings *s = w->state;
    if (kind != M_DOWN && kind != M_DOUBLE)
        return;
    if (ui_hit(s->b_save, x, y)) {
        save(w);
        return;
    }
    if (ui_hit(s->b_minus, x, y)) {
        s->sel = S_MOUSE;
        change(w, S_MOUSE, -1);
        return;
    }
    if (ui_hit(s->b_plus, x, y)) {
        s->sel = S_MOUSE;
        change(w, S_MOUSE, 1);
        return;
    }
    for (int i = 0; i < S_COUNT; i++)
        if (ui_hit(s->rows[i], x, y)) {
            s->sel = i;
            if (i != S_MOUSE && x > w->w - 100)
                change(w, i, 1);
        }
    wm_invalidate(w);
}

static void st_destroy(struct window *w) { kfree(w->state); }

static struct window *st_open(const char *arg)
{
    UNUSED(arg);
    struct settings *s = kzalloc(sizeof(*s));
    struct window *w = s ? wm_create(&app_settings, "SYSTEM CONFIGURATION", 620, 500) : NULL;
    if (!w) {
        kfree(s);
        return NULL;
    }
    w->state = s;
    w->paint = st_paint;
    w->key = st_key;
    w->mouse = st_mouse;
    w->destroy = st_destroy;
    return w;
}

const struct app_def app_settings = {
    "System Config", "Theme, Vader Mode, animations, sound, mouse", ICON_SETTINGS, true, st_open, "Settings",
};
