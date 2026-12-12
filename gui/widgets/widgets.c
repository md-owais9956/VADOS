/* Imperial Command Center widget toolkit: immediate-mode drawing helpers. */
#include "../core/gui_internal.h"
#include "kstring.h"

const struct font *ui_font = &font_term16;
const struct font *ui_bold = &font_term16b;
const struct font *ui_big = &font_term32b;

void ui_clear(struct canvas *c)
{
    gfx_fill_rect(c, 0, 0, c->w, c->h, theme_get()->bg2);
}

void ui_panel(struct canvas *c, int x, int y, int w, int h, const char *title)
{
    const struct theme *th = theme_get();
    gfx_fill_rect(c, x, y, w, h, th->panel);
    gfx_rect(c, x, y, w, h, gfx_mix(th->panel, th->steel, 60));
    if (title) {
        gfx_fill_rect(c, x, y, 3, 22, th->red);
        gfx_text_spaced(c, x + 10, y + 3, title, ui_bold, th->text2, 1);
        gfx_hline(c, x + 1, y + 22, w - 2, gfx_mix(th->panel, th->steel, 40));
    }
}

void ui_button(struct canvas *c, struct ui_rect r, const char *label, bool primary, bool enabled)
{
    const struct theme *th = theme_get();
    uint32_t bg = primary ? th->dark_red : gfx_mix(th->panel, th->steel, 30);
    uint32_t border = primary ? th->red : gfx_mix(th->panel, th->steel, 110);
    uint32_t fg = enabled ? th->text : th->steel;
    if (!enabled) {
        bg = th->panel;
        border = gfx_mix(th->panel, th->steel, 60);
    }
    gfx_fill_rect(c, r.x, r.y, r.w, r.h, bg);
    gfx_rect(c, r.x, r.y, r.w, r.h, border);
    if (primary && enabled)
        gfx_hline(c, r.x + 1, r.y + r.h - 2, r.w - 2, th->red);
    int tw = gfx_text_width(label, ui_bold);
    gfx_text(c, r.x + (r.w - tw) / 2, r.y + (r.h - 16) / 2, label, ui_bold, fg);
}

void ui_bar(struct canvas *c, int x, int y, int w, int h, uint64_t value, uint64_t max, uint32_t color)
{
    const struct theme *th = theme_get();
    gfx_fill_rect(c, x, y, w, h, th->bg);
    gfx_rect(c, x, y, w, h, gfx_mix(th->bg, th->steel, 70));
    if (max == 0)
        return;
    int fill = (int)((value > max ? max : value) * (uint64_t)(w - 2) / max);
    gfx_fill_rect(c, x + 1, y + 1, fill, h - 2, color);
    /* segment ticks for the tactical look */
    for (int i = 1; i < 10; i++)
        gfx_vline(c, x + i * w / 10, y + 1, h - 2, th->bg);
}

static void graph_frame(struct canvas *c, int x, int y, int w, int h)
{
    const struct theme *th = theme_get();
    gfx_fill_rect(c, x, y, w, h, th->bg);
    for (int i = 1; i < 4; i++)
        gfx_hline(c, x + 1, y + i * h / 4, w - 2, gfx_mix(th->bg, th->steel, 28));
    for (int i = 1; i < 12; i++)
        gfx_vline(c, x + i * w / 12, y + 1, h - 2, gfx_mix(th->bg, th->steel, 16));
    gfx_rect(c, x, y, w, h, gfx_mix(th->bg, th->steel, 70));
}

void ui_graph(struct canvas *c, int x, int y, int w, int h, const uint8_t *samples, int n, uint32_t color)
{
    graph_frame(c, x, y, w, h);
    if (n < 2)
        return;
    uint32_t fill = gfx_mix(theme_get()->bg, color, 70);
    int px = -1, py = 0;
    for (int i = 0; i < n; i++) {
        int sx = x + 1 + i * (w - 3) / (n - 1);
        int v = samples[i] > 100 ? 100 : samples[i];
        int sy = y + h - 2 - v * (h - 3) / 100;
        if (px >= 0) {
            for (int xx = px; xx <= sx; xx++) {
                int yy = py + (sy - py) * (xx - px) / (sx - px ? sx - px : 1);
                gfx_vline(c, xx, yy, y + h - 1 - yy, fill);
            }
            gfx_line(c, px, py, sx, sy, color);
        }
        px = sx;
        py = sy;
    }
}

void ui_graph32(struct canvas *c, int x, int y, int w, int h, const uint32_t *samples, int n, uint32_t color)
{
    uint32_t max = 1;
    for (int i = 0; i < n; i++)
        max = MAX(max, samples[i]);
    uint8_t scaled[GUI_HIST];
    n = MIN(n, GUI_HIST);
    for (int i = 0; i < n; i++)
        scaled[i] = (uint8_t)(samples[i] * 100u / max);
    ui_graph(c, x, y, w, h, scaled, n, color);
}

void ui_toggle(struct canvas *c, int x, int y, bool on, bool focused)
{
    const struct theme *th = theme_get();
    uint32_t track = on ? th->dark_red : th->bg;
    gfx_fill_rect(c, x, y, 44, 20, track);
    gfx_rect(c, x, y, 44, 20, focused ? th->red : gfx_mix(th->bg, th->steel, 120));
    gfx_fill_rect(c, on ? x + 26 : x + 4, y + 4, 14, 12, on ? th->red : th->steel);
}

void ui_text_clipped(struct canvas *c, int x, int y, int max_w, const char *s, const struct font *f, uint32_t color)
{
    int maxc = max_w / (int)f->width;
    int len = (int)strlen(s);
    if (len <= maxc) {
        gfx_text(c, x, y, s, f, color);
        return;
    }
    if (maxc <= 2)
        return;
    gfx_text_n(c, x, y, s, (size_t)(maxc - 2), f, color);
    gfx_text(c, x + (maxc - 2) * (int)f->width, y, "..", f, theme_get()->steel);
}

void ui_kv(struct canvas *c, int x, int y, int key_w, const char *key, const char *value)
{
    const struct theme *th = theme_get();
    gfx_text(c, x, y, key, ui_font, th->text2);
    gfx_text(c, x + key_w, y, value, ui_font, th->text);
}

void ui_row_highlight(struct canvas *c, int x, int y, int w, int h, bool selected, bool focused)
{
    const struct theme *th = theme_get();
    if (!selected)
        return;
    gfx_fill_rect(c, x, y, w, h, focused ? gfx_mix(th->bg2, th->dark_red, 150) : gfx_mix(th->bg2, th->steel, 40));
    gfx_fill_rect(c, x, y, 3, h, th->red);
}

void ui_status_dot(struct canvas *c, int cx, int cy, uint32_t color)
{
    gfx_fill_circle(c, cx, cy, 4, color);
}

/* ---- icons: original procedural glyphs ---- */
void ui_icon(struct canvas *c, int cx, int cy, int s, enum app_icon icon, uint32_t col)
{
    const struct theme *th = theme_get();
    int h = s / 2;
    uint32_t dim = gfx_mix(th->bg, col, 90);
    switch (icon) {
    case ICON_TERMINAL:
        gfx_rect(c, cx - h, cy - h + 3, s, s - 6, col);
        gfx_fill_rect(c, cx - h, cy - h + 3, s, 5, dim);
        gfx_line(c, cx - h + 6, cy - 3, cx - h + 12, cy + 2, col);
        gfx_line(c, cx - h + 12, cy + 2, cx - h + 6, cy + 7, col);
        gfx_hline(c, cx - 1, cy + 7, h - 2, col);
        break;
    case ICON_FLEET:
        for (int i = 0; i < 3; i++) {
            int yy = cy - h + 4 + i * (s - 8) / 3;
            gfx_fill_rect(c, cx - h + 2, yy, 6, 6, i == 0 ? th->red : col);
            gfx_hline(c, cx - h + 12, yy + 3, s - 16 - i * 5, col);
        }
        break;
    case ICON_ARCHIVES: {
        int xs[] = { cx - h, cx - h + s / 3, cx - h + s / 3 + 4, cx + h, cx + h, cx - h };
        int ys[] = { cy - h + 6, cy - h + 6, cy - h + 10, cy - h + 10, cy + h - 4, cy + h - 4 };
        gfx_fill_polygon(c, xs, ys, 6, dim);
        gfx_rect(c, cx - h, cy - h + 10, s, s - 14, col);
        gfx_hline(c, cx - h + 4, cy + 2, s - 8, col);
        break;
    }
    case ICON_MONITOR:
        gfx_rect(c, cx - h, cy - h + 4, s, s - 8, dim);
        gfx_line(c, cx - h + 2, cy + 2, cx - 6, cy + 2, col);
        gfx_line(c, cx - 6, cy + 2, cx - 2, cy - h + 8, col);
        gfx_line(c, cx - 2, cy - h + 8, cx + 3, cy + h - 8, col);
        gfx_line(c, cx + 3, cy + h - 8, cx + 7, cy + 2, col);
        gfx_line(c, cx + 7, cy + 2, cx + h - 2, cy + 2, col);
        break;
    case ICON_DROIDS:
        gfx_ring(c, cx, cy, h - 1, h - 4, col);
        gfx_fill_circle(c, cx, cy, h / 3, dim);
        gfx_fill_circle(c, cx, cy, h / 6, th->red);
        gfx_vline(c, cx, cy - h - 3, 4, col);
        break;
    case ICON_NETWORK:
        gfx_line(c, cx, cy - h + 3, cx - h + 3, cy + h - 4, col);
        gfx_line(c, cx, cy - h + 3, cx + h - 3, cy + h - 4, col);
        gfx_line(c, cx - h + 3, cy + h - 4, cx + h - 3, cy + h - 4, col);
        gfx_fill_circle(c, cx, cy - h + 3, 3, th->red);
        gfx_fill_circle(c, cx - h + 3, cy + h - 4, 3, col);
        gfx_fill_circle(c, cx + h - 3, cy + h - 4, 3, col);
        break;
    case ICON_ALERTS: {
        int xs[] = { cx, cx + h, cx - h };
        int ys[] = { cy - h + 2, cy + h - 3, cy + h - 3 };
        gfx_fill_polygon(c, xs, ys, 3, dim);
        gfx_line(c, xs[0], ys[0], xs[1], ys[1], col);
        gfx_line(c, xs[1], ys[1], xs[2], ys[2], col);
        gfx_line(c, xs[2], ys[2], xs[0], ys[0], col);
        gfx_fill_rect(c, cx - 1, cy - 4, 3, 8, th->amber);
        gfx_fill_rect(c, cx - 1, cy + 6, 3, 3, th->amber);
        break;
    }
    case ICON_SETTINGS:
        gfx_ring(c, cx, cy, h - 3, h - 7, col);
        for (int i = 0; i < 4; i++) {
            static const int dx[] = { 0, 1, 0, -1 }, dy[] = { -1, 0, 1, 0 };
            gfx_fill_rect(c, cx + dx[i] * (h - 3) - 2, cy + dy[i] * (h - 3) - 2, 5, 5, col);
        }
        gfx_fill_circle(c, cx, cy, 3, th->red);
        break;
    case ICON_EDITOR:
        gfx_rect(c, cx - h + 4, cy - h + 2, s - 8, s - 4, col);
        for (int i = 0; i < 4; i++)
            gfx_hline(c, cx - h + 8, cy - h + 8 + i * 6, s - 16 - (i & 1) * 6, i == 0 ? th->red : dim);
        break;
    case ICON_CONSOLE:
        gfx_rect(c, cx - h, cy - h + 4, s, s - 8, col);
        gfx_text(c, cx - 8, cy - 8, ">_", ui_bold, col);
        break;
    case ICON_POWER:
        gfx_ring(c, cx, cy + 1, h - 3, h - 6, col);
        gfx_fill_rect(c, cx - 3, cy - h, 6, h, th->bg2);
        gfx_fill_rect(c, cx - 1, cy - h + 1, 3, h - 2, th->red);
        break;
    }
}

/* ---- text input ---- */
void ui_edit_set(struct ui_edit *e, const char *s)
{
    strlcpy(e->buf, s, sizeof(e->buf));
    e->len = (int)strlen(e->buf);
    e->cur = e->len;
}

bool ui_edit_key(struct ui_edit *e, const struct key_event *ev)
{
    if (!ev->pressed)
        return false;
    switch (ev->key) {
    case KEY_LEFT: if (e->cur > 0) { e->cur--; return true; } return false;
    case KEY_RIGHT: if (e->cur < e->len) { e->cur++; return true; } return false;
    case KEY_HOME: e->cur = 0; return true;
    case KEY_END: e->cur = e->len; return true;
    case KEY_BACKSPACE:
        if (e->cur == 0)
            return false;
        memmove(e->buf + e->cur - 1, e->buf + e->cur, (size_t)(e->len - e->cur + 1));
        e->cur--;
        e->len--;
        return true;
    case KEY_DELETE:
        if (e->cur >= e->len)
            return false;
        memmove(e->buf + e->cur, e->buf + e->cur + 1, (size_t)(e->len - e->cur));
        e->len--;
        return true;
    default:
        break;
    }
    if (ev->key >= 32 && ev->key < 127 && !(ev->mods & (MOD_CTRL | MOD_ALT)) && e->len < (int)sizeof(e->buf) - 1) {
        memmove(e->buf + e->cur + 1, e->buf + e->cur, (size_t)(e->len - e->cur + 1));
        e->buf[e->cur++] = (char)ev->key;
        e->len++;
        return true;
    }
    return false;
}

void ui_edit_draw(struct canvas *c, struct ui_rect r, const struct ui_edit *e, bool focused, const char *placeholder)
{
    const struct theme *th = theme_get();
    gfx_fill_rect(c, r.x, r.y, r.w, r.h, th->bg);
    gfx_rect(c, r.x, r.y, r.w, r.h, focused ? th->red : gfx_mix(th->bg, th->steel, 90));
    int maxc = (r.w - 12) / 8;
    int start = e->cur > maxc - 1 ? e->cur - (maxc - 1) : 0;
    int ty = r.y + (r.h - 16) / 2;
    if (e->len == 0 && !focused && placeholder)
        gfx_text(c, r.x + 6, ty, placeholder, ui_font, th->steel);
    else
        gfx_text_n(c, r.x + 6, ty, e->buf + start, (size_t)MIN(e->len - start, maxc), ui_font, th->text);
    if (focused)
        gfx_fill_rect(c, r.x + 6 + (e->cur - start) * 8, ty + 1, 2, 15, th->red);
}
