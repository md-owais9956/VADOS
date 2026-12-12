/* IMPERIAL ALERTS: notification history and the kernel system log. */
#include "../core/gui_internal.h"
#include "heap.h"
#include "kprintf.h"
#include "kstring.h"
#include "log.h"

#define ROW_H 18

struct alerts {
    int tab;                /* 0 notifications, 1 system log */
    int scroll;             /* lines from the newest */
    bool warn_only;
    uint64_t seen_log, seen_note;
    struct ui_rect t_notes, t_log, b_filter;
};

static uint32_t level_color(int level)
{
    const struct theme *th = theme_get();
    switch (level) {
    case LOG_ERROR: return th->critical;
    case LOG_WARN: return th->amber;
    case LOG_OK: return th->success;
    case LOG_DEBUG: return th->steel;
    default: return th->text2;
    }
}

static void tab(struct canvas *c, struct ui_rect r, const char *label, bool active)
{
    const struct theme *th = theme_get();
    gfx_fill_rect(c, r.x, r.y, r.w, r.h, active ? th->bg2 : th->panel);
    if (active)
        gfx_fill_rect(c, r.x, r.y, r.w, 2, th->red);
    gfx_text_centered(c, r.x + r.w / 2, r.y + 7, label, ui_bold, active ? th->text : th->steel);
}

static void al_paint(struct window *w, struct canvas *c)
{
    struct alerts *a = w->state;
    const struct theme *th = theme_get();
    ui_clear(c);
    gfx_fill_rect(c, 0, 0, c->w, 32, th->panel);
    a->t_notes = (struct ui_rect){ 0, 0, 170, 32 };
    a->t_log = (struct ui_rect){ 170, 0, 150, 32 };
    a->b_filter = (struct ui_rect){ c->w - 170, 4, 160, 24 };
    tab(c, a->t_notes, "NOTIFICATIONS", a->tab == 0);
    tab(c, a->t_log, "SYSTEM LOG", a->tab == 1);
    ui_button(c, a->b_filter, a->warn_only ? "SHOW ALL" : "WARNINGS ONLY", false, true);

    int rows = (c->h - 40 - 24) / ROW_H;
    char buf[200];
    /* gather the visible slice newest-last */
    if (a->tab == 0) {
        uint64_t next = notify_next_id();
        a->seen_note = next;
        struct notification n;
        /* collect matching ids */
        static uint64_t ids[NOTIFY_MAX];
        int cnt = 0;
        for (uint64_t id = next > NOTIFY_MAX ? next - NOTIFY_MAX : 0; notify_read(id, &n); id = n.id + 1)
            if (!a->warn_only || n.level >= LOG_WARN)
                ids[cnt++] = n.id;
        a->scroll = CLAMP(a->scroll, 0, MAX(0, cnt * 2 - rows));
        int y = 40, start = MAX(0, cnt - (rows / 2) - a->scroll / 2);
        for (int i = start; i < cnt && y + 2 * ROW_H <= c->h - 24; i++) {
            if (!notify_read(ids[i], &n))
                continue;
            gfx_fill_rect(c, 8, y + 2, 3, 2 * ROW_H - 4, level_color(n.level));
            snprintf(buf, sizeof(buf), "T+%5lu.%03lus  %s", n.ms / 1000, n.ms % 1000, n.title);
            ui_text_clipped(c, 18, y, c->w - 28, buf, ui_bold, th->text);
            ui_text_clipped(c, 18, y + ROW_H, c->w - 28, n.text, ui_font, th->text2);
            y += 2 * ROW_H + 4;
        }
        if (cnt == 0)
            gfx_text(c, 18, 44, "No notifications.", ui_font, th->steel);
    } else {
        uint64_t first = log_first_seq(), next = log_next_seq();
        a->seen_log = next;
        static uint64_t seqs[LOG_RECORDS];
        int cnt = 0;
        struct log_record r;
        for (uint64_t s = first; s < next; s++)
            if (log_read(s, &r) && (!a->warn_only || r.level >= LOG_WARN))
                seqs[cnt++] = s;
        a->scroll = CLAMP(a->scroll, 0, MAX(0, cnt - rows));
        int start = MAX(0, cnt - rows - a->scroll);
        for (int i = 0; i < rows && start + i < cnt; i++) {
            if (!log_read(seqs[start + i], &r))
                continue;
            int y = 40 + i * ROW_H;
            snprintf(buf, sizeof(buf), "[%5lu.%03lu]", r.ms / 1000, r.ms % 1000);
            gfx_text(c, 8, y, buf, ui_font, th->steel);
            gfx_text(c, 112, y, log_level_tag((enum log_level)r.level), ui_font, level_color(r.level));
            ui_text_clipped(c, 164, y, c->w - 172, r.msg, ui_font, th->text2);
        }
    }
    gfx_fill_rect(c, 0, c->h - 22, c->w, 22, th->panel);
    snprintf(buf, sizeof(buf), "Errors %lu   Warnings %lu   |   Tab: switch view   W: filter   PgUp/PgDn: scroll",
             log_count_level(LOG_ERROR), log_count_level(LOG_WARN));
    gfx_text(c, 8, c->h - 19, buf, ui_font, th->steel);
}

static void al_key(struct window *w, const struct key_event *ev)
{
    struct alerts *a = w->state;
    if (!ev->pressed)
        return;
    switch (ev->key) {
    case KEY_TAB: case KEY_LEFT: case KEY_RIGHT: a->tab ^= 1; a->scroll = 0; break;
    case 'w': case 'W': a->warn_only = !a->warn_only; a->scroll = 0; break;
    case KEY_UP: a->scroll++; break;
    case KEY_DOWN: a->scroll--; break;
    case KEY_PGUP: a->scroll += 10; break;
    case KEY_PGDN: a->scroll -= 10; break;
    case KEY_END: a->scroll = 0; break;
    default: return;
    }
    if (a->scroll < 0)
        a->scroll = 0;
    wm_invalidate(w);
}

static void al_mouse(struct window *w, int x, int y, int kind, uint8_t b, int wheel)
{
    UNUSED(b);
    struct alerts *a = w->state;
    if (kind == M_WHEEL) {
        a->scroll = MAX(0, a->scroll - wheel * 3);
    } else if (kind == M_DOWN) {
        if (ui_hit(a->t_notes, x, y)) { a->tab = 0; a->scroll = 0; }
        else if (ui_hit(a->t_log, x, y)) { a->tab = 1; a->scroll = 0; }
        else if (ui_hit(a->b_filter, x, y)) { a->warn_only = !a->warn_only; a->scroll = 0; }
        else return;
    } else {
        return;
    }
    wm_invalidate(w);
}

static void al_tick(struct window *w, uint64_t now)
{
    UNUSED(now);
    struct alerts *a = w->state;
    if ((a->tab == 0 && notify_next_id() != a->seen_note) || (a->tab == 1 && log_next_seq() != a->seen_log))
        wm_invalidate(w);
}

static void al_destroy(struct window *w) { kfree(w->state); }

static struct window *al_open(const char *arg)
{
    UNUSED(arg);
    struct alerts *a = kzalloc(sizeof(*a));
    struct window *w = a ? wm_create(&app_alerts, "IMPERIAL ALERTS", 760, 480) : NULL;
    if (!w) {
        kfree(a);
        return NULL;
    }
    w->state = a;
    w->paint = al_paint;
    w->key = al_key;
    w->mouse = al_mouse;
    w->tick = al_tick;
    w->destroy = al_destroy;
    return w;
}

const struct app_def app_alerts = {
    "Imperial Alerts", "Notifications and the system log", ICON_ALERTS, true, al_open, "Alerts",
};
