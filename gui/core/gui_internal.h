/*
 * IMPERIAL COMMAND CENTER - internal interfaces shared by the compositor,
 * window manager, widgets and applications.
 *
 * Model: every window owns a backing surface (client area only). An app
 * repaints its surface when the window is marked dirty; the compositor
 * redraws only damaged screen rectangles by blitting the wallpaper, window
 * frames and surfaces, then the taskbar, launcher, toasts and cursor.
 * All GUI state is owned by the single "command-center" kernel thread;
 * input arrives from IRQ handlers through a lock-free-ish event ring.
 */
#ifndef VADOS_GUI_INTERNAL_H
#define VADOS_GUI_INTERNAL_H

#include "fb.h"
#include "gui.h"
#include "input.h"
#include "log.h"
#include "theme.h"
#include "types.h"
#include "abi/vados_abi.h"

#define TITLE_H    28
#define BORDER     1
#define TASKBAR_H  44
#define ICON_CELL_W 96
#define ICON_CELL_H 78

enum { M_DOWN, M_UP, M_MOVE, M_WHEEL, M_DOUBLE };

struct window;

enum app_icon {
    ICON_TERMINAL, ICON_FLEET, ICON_ARCHIVES, ICON_MONITOR, ICON_DROIDS,
    ICON_NETWORK, ICON_ALERTS, ICON_SETTINGS, ICON_EDITOR, ICON_CONSOLE, ICON_POWER,
};

struct app_def {
    const char *name;           /* window title / launcher label */
    const char *desc;
    enum app_icon icon;
    bool single_instance;
    struct window *(*open)(const char *arg);
    const char *label;          /* short desktop icon label */
};

struct window {
    int id;
    char title[64];
    int x, y, w, h;             /* client area, screen coordinates */
    int min_w, min_h;
    bool minimized, maximized;
    int rx, ry, rw, rh;         /* geometry before maximize */
    const struct app_def *app;
    void *state;
    struct canvas *surface;
    bool dirty;                 /* surface must be repainted */
    bool surface_fresh;         /* surface was (re)created: repaint everything */
    uint64_t opened_ms;
    bool anim_done;             /* open animation finished and final frame shown */
    void (*paint)(struct window *w, struct canvas *c);
    void (*key)(struct window *w, const struct key_event *ev);
    void (*mouse)(struct window *w, int x, int y, int kind, uint8_t buttons, int wheel);
    void (*tick)(struct window *w, uint64_t now_ms);
    void (*destroy)(struct window *w);
    void (*resized)(struct window *w);
    struct window *above, *below;
};

/* ---- window manager (gui/window_manager/wm.c) ---- */
struct window *wm_create(const struct app_def *app, const char *title, int w, int h);
void wm_close(struct window *w);
void wm_focus(struct window *w);            /* raise + focus (un-minimises) */
struct window *wm_focused(void);
struct window *wm_bottom(void);
struct window *wm_top(void);
struct window *wm_find_app(const struct app_def *app);
struct window *wm_window_at(int x, int y);  /* frame hit test, top-most */
void wm_invalidate(struct window *w);
void wm_set_title(struct window *w, const char *title);
void wm_minimize(struct window *w);
void wm_toggle_maximize(struct window *w);
void wm_move(struct window *w, int x, int y);
void wm_frame_rect(const struct window *w, int *x, int *y, int *fw, int *fh);
void wm_focus_next(void);
int  wm_count(void);
void wm_draw_frame(struct canvas *c, struct window *w, bool focused);
/* title bar hit: 0 none, 1 drag area, 2 close, 3 maximize, 4 minimize */
int  wm_titlebar_hit(const struct window *w, int x, int y);
void wm_tick_all(uint64_t now);
void wm_paint_dirty(void);
void wm_invalidate_all(void);

/* ---- compositor / shell (gui/core) ---- */
void gui_damage(int x, int y, int w, int h);
void gui_damage_all(void);
int  gui_screen_w(void);
int  gui_screen_h(void);
struct window *gui_launch(const struct app_def *app, const char *arg);
void gui_switch_to_console(void);
void gui_theme_changed(void);
void gui_toast(enum log_level level, const char *title, const char *text);

/* metrics sampled once per second by the GUI thread */
#define GUI_HIST 120
struct gui_metrics {
    uint8_t cpu[GUI_HIST];      /* % busy, oldest first */
    uint8_t mem[GUI_HIST];      /* % of RAM in use */
    uint32_t net_rx[GUI_HIST];  /* packets per second */
    int cpu_now, mem_now;
    uint64_t ctx_per_sec, irq_per_sec, sys_per_sec;
};
const struct gui_metrics *gui_metrics(void);

/* persistent settings: /disk/VADOS.CFG */
struct gui_config {
    bool vader;
    bool animations;
    bool sound;
    int mouse_speed;
};
struct gui_config *gui_config(void);
int  gui_config_save(void);              /* 0 or -errno */
void gui_config_apply(void);

/* shell parts (gui/core/desktop_shell.c) */
void taskbar_draw(struct canvas *c);
bool taskbar_click(int x, int y);
void launcher_draw(struct canvas *c);
bool launcher_is_open(void);
void launcher_toggle(void);
void launcher_close(void);
bool launcher_click(int x, int y);       /* true if consumed */
void launcher_key(const struct key_event *ev);
void launcher_rect(int *x, int *y, int *w, int *h);
void toasts_draw(struct canvas *c);
void toasts_tick(uint64_t now);
void desktop_draw_icons(struct canvas *c);
bool desktop_click(int x, int y, bool dbl);
void desktop_key(const struct key_event *ev);

/* ---- widgets (gui/widgets/widgets.c) ---- */
struct ui_rect { int x, y, w, h; };
static inline bool ui_hit(struct ui_rect r, int x, int y)
{
    return x >= r.x && y >= r.y && x < r.x + r.w && y < r.y + r.h;
}
extern const struct font *ui_font, *ui_bold, *ui_big;
void ui_clear(struct canvas *c);
void ui_panel(struct canvas *c, int x, int y, int w, int h, const char *title);
void ui_button(struct canvas *c, struct ui_rect r, const char *label, bool primary, bool enabled);
void ui_bar(struct canvas *c, int x, int y, int w, int h, uint64_t value, uint64_t max, uint32_t color);
void ui_graph(struct canvas *c, int x, int y, int w, int h, const uint8_t *samples, int n, uint32_t color);
void ui_graph32(struct canvas *c, int x, int y, int w, int h, const uint32_t *samples, int n, uint32_t color);
void ui_toggle(struct canvas *c, int x, int y, bool on, bool focused);
void ui_icon(struct canvas *c, int cx, int cy, int size, enum app_icon icon, uint32_t color);
void ui_text_clipped(struct canvas *c, int x, int y, int max_w, const char *s, const struct font *f, uint32_t color);
void ui_kv(struct canvas *c, int x, int y, int key_w, const char *key, const char *value);
void ui_row_highlight(struct canvas *c, int x, int y, int w, int h, bool selected, bool focused);
void ui_status_dot(struct canvas *c, int cx, int cy, uint32_t color);

/* single-line text input */
struct ui_edit {
    char buf[200];
    int len, cur;
};
void ui_edit_set(struct ui_edit *e, const char *s);
/* Returns true if the text or cursor changed. Enter/Esc are not consumed. */
bool ui_edit_key(struct ui_edit *e, const struct key_event *ev);
void ui_edit_draw(struct canvas *c, struct ui_rect r, const struct ui_edit *e, bool focused, const char *placeholder);

/* ---- applications (gui/applications) ---- */
extern const struct app_def app_terminal, app_fleet, app_archives, app_monitor, app_droids,
    app_network, app_alerts, app_settings, app_editor;
extern const struct app_def *const gui_apps[];
extern const int gui_app_count;
/* open a file in a new editor window */
struct window *editor_open_path(const char *path);

#endif
