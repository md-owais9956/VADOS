/*
 * IMPERIAL COMMAND CENTER - compositor, input dispatch and main loop.
 */
#include "gui_internal.h"
#include "heap.h"
#include "interrupts.h"
#include "kprintf.h"
#include "kstring.h"
#include "log.h"
#include "net.h"
#include "pmm.h"
#include "process.h"
#include "sched.h"
#include "sound.h"
#include "cpu.h"
#include "sync.h"
#include "timer.h"
#include "tty.h"
#include "vfs.h"

static bool running, visible;
static struct canvas *back, *wallpaper;
static int sw, sh;

int gui_screen_w(void) { return sw; }
int gui_screen_h(void) { return sh; }
bool gui_running(void) { return running && visible; }

/* ---- input event ring (filled from IRQ context) ---- */
struct gui_event {
    bool is_key;
    struct key_event key;
    struct mouse_event mouse;
};
#define EVQ 256
static struct gui_event evq[EVQ];
static volatile uint32_t ev_head, ev_tail;
static struct semaphore ev_sem = SEMAPHORE_INIT(0);

static void push_event(const struct gui_event *e)
{
    uint64_t f = irq_save();
    if (ev_head - ev_tail < EVQ) {
        evq[ev_head % EVQ] = *e;
        ev_head++;
        sem_up(&ev_sem);
    }
    irq_restore(f);
}

static void key_sink(const struct key_event *ev)
{
    struct gui_event e = { .is_key = true, .key = *ev };
    push_event(&e);
}

static void mouse_sink(const struct mouse_event *ev)
{
    struct gui_event e = { .is_key = false, .mouse = *ev };
    push_event(&e);
}

static bool pop_event(struct gui_event *out)
{
    uint64_t f = irq_save();
    bool ok = ev_tail != ev_head;
    if (ok) {
        *out = evq[ev_tail % EVQ];
        ev_tail++;
    }
    irq_restore(f);
    return ok;
}

/* ---- damage tracking ---- */
#define MAX_DAMAGE 12
static struct ui_rect damage[MAX_DAMAGE];
static int ndamage;

static bool rects_touch(struct ui_rect a, struct ui_rect b)
{
    return a.x <= b.x + b.w && b.x <= a.x + a.w && a.y <= b.y + b.h && b.y <= a.y + a.h;
}

static struct ui_rect rect_union(struct ui_rect a, struct ui_rect b)
{
    int x0 = MIN(a.x, b.x), y0 = MIN(a.y, b.y);
    int x1 = MAX(a.x + a.w, b.x + b.w), y1 = MAX(a.y + a.h, b.y + b.h);
    return (struct ui_rect){ x0, y0, x1 - x0, y1 - y0 };
}

void gui_damage(int x, int y, int w, int h)
{
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > sw) w = sw - x;
    if (y + h > sh) h = sh - y;
    if (w <= 0 || h <= 0)
        return;
    struct ui_rect r = { x, y, w, h };
    for (int i = 0; i < ndamage; i++) {
        if (rects_touch(damage[i], r)) {
            r = rect_union(damage[i], r);
            damage[i] = damage[--ndamage];
            i = -1;     /* the grown rect may now touch others */
        }
    }
    if (ndamage == MAX_DAMAGE) {
        for (int i = 1; i < ndamage; i++)
            damage[0] = rect_union(damage[0], damage[i]);
        ndamage = 1;
        damage[0] = rect_union(damage[0], r);
        return;
    }
    damage[ndamage++] = r;
}

void gui_damage_all(void) { gui_damage(0, 0, sw, sh); }

/* ---- metrics ---- */
static struct gui_metrics metrics;
const struct gui_metrics *gui_metrics(void) { return &metrics; }

static void sample_metrics(void)
{
    static uint64_t last_idle, last_total, last_ctx, last_irq, last_sys, last_rx;
    struct sched_stats st;
    sched_get_stats(&st);
    uint64_t di = st.idle_ticks - last_idle, dt = st.total_ticks - last_total;
    int cpu = dt ? (int)(100 - di * 100 / dt) : 0;
    if (last_total == 0)
        cpu = 0;
    metrics.ctx_per_sec = st.context_switches - last_ctx;
    last_idle = st.idle_ticks;
    last_total = st.total_ticks;
    last_ctx = st.context_switches;
    uint64_t irqs = 0;
    for (uint8_t i = 0; i < 16; i++)
        irqs += irq_count(i);
    metrics.irq_per_sec = irqs - last_irq;
    last_irq = irqs;
    uint64_t sys = syscall_count();
    metrics.sys_per_sec = sys - last_sys;
    last_sys = sys;
    struct pmm_stats ps;
    pmm_get_stats(&ps);
    int mem = ps.total_pages ? (int)(ps.used_pages * 100 / ps.total_pages) : 0;
    struct netif *nif = net_default();
    uint64_t rx = nif ? nif->rx_packets : 0;
    memmove(metrics.cpu, metrics.cpu + 1, GUI_HIST - 1);
    memmove(metrics.mem, metrics.mem + 1, GUI_HIST - 1);
    memmove(metrics.net_rx, metrics.net_rx + 1, (GUI_HIST - 1) * sizeof(uint32_t));
    metrics.cpu[GUI_HIST - 1] = (uint8_t)CLAMP(cpu, 0, 100);
    metrics.mem[GUI_HIST - 1] = (uint8_t)CLAMP(mem, 0, 100);
    metrics.net_rx[GUI_HIST - 1] = (uint32_t)(rx - last_rx);
    last_rx = rx;
    metrics.cpu_now = cpu;
    metrics.mem_now = mem;
}

/* ---- configuration (/disk/VADOS.CFG) ---- */
static struct gui_config config = { .vader = false, .animations = true, .sound = false, .mouse_speed = 100 };
struct gui_config *gui_config(void) { return &config; }
#define CONFIG_PATH "/disk/VADOS.CFG"

void gui_config_apply(void)
{
    theme_set_animations(config.animations);
    if (theme_is_vader() != config.vader) {
        theme_set_vader(config.vader);
        gui_theme_changed();
    }
    sound_set_enabled(config.sound);
    mouse_set_speed(config.mouse_speed);
}

static void config_load(void)
{
    void *data;
    size_t size;
    config.vader = theme_is_vader();    /* boot option "vader" wins when no file */
    if (vfs_read_file(CONFIG_PATH, "/", &data, &size, 4096) < 0)
        return;
    char *s = data;
    char line[64];
    size_t i = 0;
    while (i < size) {
        size_t n = 0;
        while (i < size && s[i] != '\n' && n < sizeof(line) - 1)
            line[n++] = s[i++];
        while (i < size && s[i] != '\n')
            i++;
        i++;
        line[n] = 0;
        char *eq = strchr(line, '=');
        if (!eq)
            continue;
        *eq = 0;
        int64_t v = 0;
        if (!parse_i64(eq + 1, &v))
            continue;
        if (strcmp(line, "vader") == 0) config.vader = v != 0;
        else if (strcmp(line, "animations") == 0) config.animations = v != 0;
        else if (strcmp(line, "sound") == 0) config.sound = v != 0;
        else if (strcmp(line, "mouse_speed") == 0) config.mouse_speed = (int)CLAMP(v, 25, 400);
    }
    kfree(data);
    klog_info("COMMAND CENTER: settings loaded from %s", CONFIG_PATH);
}

int gui_config_save(void)
{
    char buf[160];
    int n = snprintf(buf, sizeof(buf), "# VADOS Imperial Command Center settings\nvader=%d\nanimations=%d\nsound=%d\nmouse_speed=%d\n",
                     config.vader, config.animations, config.sound, config.mouse_speed);
    int r = vfs_write_file(CONFIG_PATH, "/", buf, (size_t)n, false);
    if (r == 0)
        vfs_sync_all();
    return r;
}

/* ---- wallpaper ---- */
static void render_wallpaper(void)
{
    const struct theme *th = theme_get();
    struct canvas *c = wallpaper;
    gfx_gradient_v(c, 0, 0, sw, sh, th->bg2, th->bg);
    if (!th->vader) {
        for (int x = 0; x < sw; x += 40)
            gfx_vline(c, x, 0, sh, th->grid);
        for (int y = 0; y < sh; y += 40)
            gfx_hline(c, 0, y, sw, th->grid);
    } else {
        /* Vader Mode: faint horizontal scan lines, no grid */
        for (int y = 0; y < sh; y += 4)
            gfx_hline(c, 0, y, sw, gfx_mix(th->bg, th->dark_red, 18));
    }
    int cx = sw / 2 + 120, cy = (sh - TASKBAR_H) / 2;
    int r = MIN(sw, sh) / 4;
    logo_draw(c, cx, cy, r, gfx_mix(th->bg, th->red, 60), gfx_mix(th->bg, th->steel, 34), th->bg);
    gfx_text_spaced(c, cx - 120, cy + r + 24, "V A D O S", ui_big, gfx_mix(th->bg, th->text, 70), 4);
    gfx_text_centered(c, cx, cy + r + 64, th->vader ? "VADER MODE // POWER THROUGH ORDER" : "IMPERIAL COMMAND CENTER",
                      ui_bold, gfx_mix(th->bg, th->steel, 120));
    /* corner brackets */
    uint32_t br = gfx_mix(th->bg, th->red, 120);
    gfx_hline(c, sw - 220, 16, 200, br);
    gfx_vline(c, sw - 20, 16, 40, br);
    gfx_text(c, sw - 216, 24, "SECTOR 7G // TACTICAL", ui_font, gfx_mix(th->bg, th->steel, 120));
}

void gui_theme_changed(void)
{
    if (!running)
        return;
    render_wallpaper();
    wm_invalidate_all();
    gui_damage_all();
}

/* ---- toasts are kept here so any part of the GUI can post one ---- */
void gui_toast(enum log_level level, const char *title, const char *text)
{
    notify_post(level, title, "%s", text);
}

/* ---- cursor ---- */
static int mx, my;
static uint8_t mbuttons;
static const char *const cursor_shape[] = {
    "X...........",
    "XX..........",
    "XRX.........",
    "XRRX........",
    "XRRRX.......",
    "XRRRRX......",
    "XRRRRRX.....",
    "XRRRRRRX....",
    "XRRRRRRRX...",
    "XRRRRRRRRX..",
    "XRRRRRXXXXX.",
    "XRRXRRX.....",
    "XRX.XRRX....",
    "XX..XRRX....",
    "X....XRRX...",
    ".....XRRX...",
    "......XX....",
};
#define CURSOR_W 12
#define CURSOR_H 17

static void draw_cursor(struct canvas *c)
{
    const struct theme *th = theme_get();
    for (int y = 0; y < CURSOR_H; y++)
        for (int x = 0; x < CURSOR_W; x++) {
            char p = cursor_shape[y][x];
            if (p == 'X')
                gfx_pixel(c, mx + x, my + y, 0x000000);
            else if (p == 'R')
                gfx_pixel(c, mx + x, my + y, y < 2 ? th->text : (x + y) % 5 == 0 ? th->red : th->text);
        }
}

/* ---- composition ---- */
static void draw_window_anim(struct canvas *c, struct window *w, uint64_t now)
{
    const struct theme *th = theme_get();
    uint64_t t = now - w->opened_ms;
    int fx, fy, fw, fh;
    wm_frame_rect(w, &fx, &fy, &fw, &fh);
    int pct = (int)(t * 100 / 180);
    int aw = fw * (40 + pct * 60 / 100) / 100, ah = fh * (40 + pct * 60 / 100) / 100;
    int ax = fx + (fw - aw) / 2, ay = fy + (fh - ah) / 2;
    gfx_blend_rect(c, ax, ay, aw, ah, th->panel, (uint8_t)(80 + pct));
    gfx_rect(c, ax, ay, aw, ah, th->red);
    gfx_rect(c, ax + 3, ay + 3, aw - 6, ah - 6, th->dark_red);
}

static void compose(struct ui_rect r, uint64_t now)
{
    canvas_set_clip(back, r.x, r.y, r.w, r.h);
    gfx_blit(back, r.x, r.y, wallpaper, r.x, r.y, r.w, r.h);
    desktop_draw_icons(back);
    struct window *focus = wm_focused();
    for (struct window *w = wm_bottom(); w; w = w->above) {
        if (w->minimized)
            continue;
        if (!w->anim_done) {
            if (theme_get()->animations && now - w->opened_ms < 180) {
                draw_window_anim(back, w, now);
                continue;
            }
        }
        wm_draw_frame(back, w, w == focus);
        gfx_blit(back, w->x, w->y, w->surface, 0, 0, w->w, w->h);
    }
    taskbar_draw(back);
    launcher_draw(back);
    toasts_draw(back);
    draw_cursor(back);
    canvas_reset_clip(back);
    fb_present(back, r.x, r.y, r.w, r.h);
}

static void flush(uint64_t now)
{
    /* Keep animating windows damaged until one frame has been composed
     * after the animation ended, however slowly frames are produced. */
    for (struct window *w = wm_bottom(); w; w = w->above) {
        if (w->anim_done || w->minimized)
            continue;
        int fx, fy, fw, fh;
        wm_frame_rect(w, &fx, &fy, &fw, &fh);
        gui_damage(fx - 8, fy - 8, fw + 16, fh + 16);
        if (!theme_get()->animations || now - w->opened_ms >= 180)
            w->anim_done = true;    /* this flush draws the final frame */
    }
    /* window set or focus changed: the taskbar buttons must follow at once */
    static int last_count = -1;
    static struct window *last_focus;
    static bool last_min;
    struct window *focus = wm_focused();
    int count = wm_count();
    bool any_min = false;
    for (struct window *w = wm_bottom(); w; w = w->above)
        any_min |= w->minimized;
    if (count != last_count || focus != last_focus || any_min != last_min) {
        last_count = count;
        last_focus = focus;
        last_min = any_min;
        gui_damage(0, sh - TASKBAR_H, sw, TASKBAR_H);
    }
    wm_paint_dirty();
    int n = ndamage;
    struct ui_rect list[MAX_DAMAGE];
    memcpy(list, damage, sizeof(list));
    ndamage = 0;
    for (int i = 0; i < n; i++)
        compose(list[i], now);
}

/* ---- input dispatch ---- */
static struct window *drag_win, *press_win;
static int drag_dx, drag_dy;
static uint64_t last_click_ms;
static int last_click_x, last_click_y;

static void cursor_damage(void) { gui_damage(mx - 1, my - 1, CURSOR_W + 2, CURSOR_H + 2); }

static void handle_mouse(const struct mouse_event *ev)
{
    int ox = mx, oy = my;
    mx = CLAMP(mx + ev->dx, 0, sw - 1);
    my = CLAMP(my + ev->dy, 0, sh - 1);
    uint8_t pressed = (uint8_t)(ev->buttons & ~mbuttons);
    uint8_t released = (uint8_t)(mbuttons & ~ev->buttons);
    mbuttons = ev->buttons;
    if (mx != ox || my != oy) {
        gui_damage(ox - 1, oy - 1, CURSOR_W + 2, CURSOR_H + 2);
        cursor_damage();
        if (drag_win)
            wm_move(drag_win, mx - drag_dx, my - drag_dy);
        else if (press_win && press_win->mouse && (mbuttons & MOUSE_LEFT))
            press_win->mouse(press_win, mx - press_win->x, my - press_win->y, M_MOVE, mbuttons, 0);
    }
    if (ev->wheel) {
        struct window *w = wm_window_at(mx, my);
        if (w && w->mouse)
            w->mouse(w, mx - w->x, my - w->y, M_WHEEL, mbuttons, ev->wheel);
    }
    if (pressed & MOUSE_LEFT) {
        uint64_t now = timer_ms();
        bool dbl = now - last_click_ms < 500 && ABS(mx - last_click_x) < 6 && ABS(my - last_click_y) < 6;
        last_click_ms = dbl ? 0 : now;
        last_click_x = mx;
        last_click_y = my;
        if (launcher_is_open()) {
            if (launcher_click(mx, my))
                return;
            launcher_close();
        }
        if (my >= sh - TASKBAR_H) {
            taskbar_click(mx, my);
            return;
        }
        struct window *w = wm_window_at(mx, my);
        if (w) {
            wm_focus(w);
            int hit = wm_titlebar_hit(w, mx, my);
            if (hit == 1) {
                if (dbl) {
                    wm_toggle_maximize(w);
                } else if (!w->maximized) {
                    drag_win = w;
                    drag_dx = mx - w->x;
                    drag_dy = my - w->y;
                }
            } else if (hit == 2) {
                wm_close(w);
            } else if (hit == 3) {
                wm_toggle_maximize(w);
            } else if (hit == 4) {
                wm_minimize(w);
            } else if (mx >= w->x && my >= w->y && mx < w->x + w->w && my < w->y + w->h) {
                press_win = w;
                if (w->mouse)
                    w->mouse(w, mx - w->x, my - w->y, dbl ? M_DOUBLE : M_DOWN, mbuttons, 0);
            }
            return;
        }
        desktop_click(mx, my, dbl);
    }
    if (released & MOUSE_LEFT) {
        drag_win = NULL;
        if (press_win && press_win->mouse)
            press_win->mouse(press_win, mx - press_win->x, my - press_win->y, M_UP, mbuttons, 0);
        press_win = NULL;
    }
}

static void handle_key(const struct key_event *ev)
{
    if (!ev->pressed)
        return;
    bool alt = ev->mods & MOD_ALT, ctrl = ev->mods & MOD_CTRL;
    /* global shortcuts */
    if (ev->key == KEY_SUPER || (alt && ev->key == KEY_F1) || (ctrl && ev->key == KEY_ESC)) {
        launcher_toggle();
        return;
    }
    if (alt && ev->key == KEY_TAB) {
        launcher_close();
        wm_focus_next();
        return;
    }
    if (alt && ev->key == KEY_F4) {
        if (wm_focused())
            wm_close(wm_focused());
        return;
    }
    if (alt && ev->key == KEY_F10) {
        if (wm_focused())
            wm_toggle_maximize(wm_focused());
        return;
    }
    if (ctrl && alt && (ev->key == 't' || ev->key == 'T')) {
        gui_launch(&app_terminal, NULL);
        return;
    }
    if (ctrl && alt && ev->key == KEY_F1) {
        gui_switch_to_console();
        return;
    }
    if (launcher_is_open()) {
        launcher_key(ev);
        return;
    }
    struct window *w = wm_focused();
    if (w) {
        if (w->key)
            w->key(w, ev);
        return;
    }
    desktop_key(ev);
}

struct window *gui_launch(const struct app_def *app, const char *arg)
{
    if (app->single_instance) {
        struct window *w = wm_find_app(app);
        if (w) {
            wm_focus(w);
            return w;
        }
    }
    struct window *w = app->open(arg);
    if (!w) {
        notify_post(LOG_ERROR, "Command Center", "Could not open %s (out of memory?)", app->name);
        return NULL;
    }
    sound_play(SOUND_CLICK);
    return w;
}

void gui_switch_to_console(void)
{
    visible = false;
    launcher_close();
    console_set_active(true);
    klog_info("COMMAND CENTER: switched to text console (type 'gui' or press Ctrl+Alt+F7 to return)");
}

static void show(void)
{
    visible = true;
    console_set_active(false);
    input_set_key_sink(key_sink);
    input_set_mouse_sink(mouse_sink);
    gui_damage_all();
    sem_up(&ev_sem);
}

/* ---- main loop ---- */
static int gui_thread(void *arg)
{
    UNUSED(arg);
    uint64_t last_tick = 0, last_sec = 0;
    sample_metrics();
    gui_launch(&app_monitor, NULL);
    struct window *term = gui_launch(&app_terminal, NULL);
    if (term)
        wm_focus(term);
    for (;;) {
        sem_down(&ev_sem, 33);
        if (!visible)
            continue;
        struct gui_event e;
        int budget = 64;
        while (budget-- > 0 && pop_event(&e)) {
            if (e.is_key) {
                handle_key(&e.key);
            } else {
                /* coalesce consecutive motion-only packets */
                struct gui_event n;
                while (e.mouse.wheel == 0 && ev_tail != ev_head) {
                    uint64_t f = irq_save();
                    n = evq[ev_tail % EVQ];
                    bool merge = !n.is_key && n.mouse.buttons == e.mouse.buttons && n.mouse.wheel == 0;
                    if (merge) {
                        e.mouse.dx += n.mouse.dx;
                        e.mouse.dy += n.mouse.dy;
                        ev_tail++;
                    }
                    irq_restore(f);
                    if (!merge)
                        break;
                }
                handle_mouse(&e.mouse);
            }
            if (!visible)
                break;
        }
        if (!visible)
            continue;
        uint64_t now = timer_ms();
        if (now - last_sec >= 1000) {
            last_sec = now;
            sample_metrics();
            gui_damage(0, sh - TASKBAR_H, sw, TASKBAR_H);   /* clock + tray */
        }
        if (now - last_tick >= 100) {
            last_tick = now;
            wm_tick_all(now);
            toasts_tick(now);
        }
        flush(now);
    }
    return 0;
}

int gui_start(void)
{
    if (!fb_ready())
        return -ENODEV;
    if (running) {
        if (visible)
            return -EBUSY;
        show();
        return 0;
    }
    struct canvas *screen = fb_screen();
    sw = screen->w;
    sh = screen->h;
    back = canvas_create(sw, sh);
    wallpaper = canvas_create(sw, sh);
    if (!back || !wallpaper) {
        canvas_destroy(back);
        canvas_destroy(wallpaper);
        back = wallpaper = NULL;
        return -ENOMEM;
    }
    config_load();
    theme_set_animations(config.animations);
    theme_set_vader(config.vader);
    sound_set_enabled(config.sound);
    mouse_set_speed(config.mouse_speed);
    render_wallpaper();
    mx = sw / 2;
    my = sh / 2;
    running = true;
    if (!process_create_kernel("command-center", gui_thread, NULL, PROC_FLAG_PROTECTED)) {
        running = false;
        return -ENOMEM;
    }
    show();
    klog_ok("IMPERIAL COMMAND CENTER ONLINE (%dx%d, %s)", sw, sh, theme_get()->name);
    sound_play(SOUND_STARTUP);
    return 0;
}

/* Diagnostic snapshot of the window list for the shell ('gui windows').
 * Interrupts are disabled while copying so the GUI thread cannot modify
 * the list underneath us on this single-CPU kernel. */
int gui_describe(char *buf, size_t size)
{
    if (!running)
        return snprintf(buf, size, "Command Center not running\n");
    uint64_t f = irq_save();
    struct window *focus = wm_focused();
    int n = snprintf(buf, size, "Command Center %s, theme %s, %d window(s), launcher %s, pointer %d,%d\n",
                     visible ? "visible" : "hidden (text console active)", theme_get()->name, wm_count(),
                     launcher_is_open() ? "open" : "closed", mx, my);
    for (struct window *w = wm_top(); w && (size_t)n < size; w = w->below)
        n += snprintf(buf + n, size - (size_t)n, "  #%d %-28s %4dx%-4d at %4d,%-4d%s%s%s\n", w->id, w->title, w->w, w->h,
                      w->x, w->y, w == focus ? " [focused]" : "", w->minimized ? " [minimized]" : "",
                      w->maximized ? " [maximized]" : "");
    irq_restore(f);
    return n;
}
