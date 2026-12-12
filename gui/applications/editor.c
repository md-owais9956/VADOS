/*
 * Text Editor: flat-buffer editor with line numbers, scrolling and
 * load/save through the VFS. Ctrl+S save, Ctrl+Shift+S / Ctrl+A save as,
 * Ctrl+O open, Ctrl+N new.
 */
#include "../core/gui_internal.h"
#include "heap.h"
#include "kprintf.h"
#include "kstring.h"
#include "vfs.h"

#define MAX_FILE (512 * 1024)
#define GUTTER 52
#define LINE_H 16

enum ed_prompt { EP_NONE, EP_SAVE_AS, EP_OPEN };

struct editor {
    char *buf;
    size_t len, cap;
    size_t cur;
    int top_line;           /* first visible line */
    int left_col;
    bool modified;
    char path[VADOS_PATH_MAX];
    char status[128];
    uint32_t status_color;
    enum ed_prompt prompt;
    struct ui_edit edit;
    int want_col;           /* remembered column for vertical moves */
};

static void ed_status(struct editor *e, uint32_t color, const char *msg)
{
    strlcpy(e->status, msg, sizeof(e->status));
    e->status_color = color;
}

static void update_title(struct window *w)
{
    struct editor *e = w->state;
    char t[64];
    const char *name = e->path[0] ? strrchr(e->path, '/') + 1 : "untitled";
    snprintf(t, sizeof(t), "TEXT EDITOR - %s%s", name, e->modified ? " *" : "");
    wm_set_title(w, t);
}

static bool reserve(struct editor *e, size_t need)
{
    if (need <= e->cap)
        return true;
    if (need > MAX_FILE)
        return false;
    size_t cap = MAX(need, e->cap * 2);
    cap = MIN(cap, (size_t)MAX_FILE);
    char *nb = krealloc(e->buf, cap);
    if (!nb)
        return false;
    e->buf = nb;
    e->cap = cap;
    return true;
}

static int load(struct editor *e, const char *path)
{
    void *data;
    size_t size;
    int r = vfs_read_file(path, "/", &data, &size, MAX_FILE);
    if (r < 0)
        return r;
    if (!reserve(e, size + 1)) {
        kfree(data);
        return -EFBIG;
    }
    memcpy(e->buf, data, size);
    kfree(data);
    e->len = size;
    e->cur = 0;
    e->top_line = 0;
    e->left_col = 0;
    e->modified = false;
    strlcpy(e->path, path, sizeof(e->path));
    return 0;
}

static int save(struct editor *e)
{
    int r = vfs_write_file(e->path, "/", e->buf, e->len, false);
    if (r == 0) {
        vfs_sync_all();
        e->modified = false;
    }
    return r;
}

/* line/column of an offset */
static void pos_of(struct editor *e, size_t off, int *line, int *col)
{
    int l = 0, c = 0;
    for (size_t i = 0; i < off && i < e->len; i++) {
        if (e->buf[i] == '\n') {
            l++;
            c = 0;
        } else {
            c++;
        }
    }
    *line = l;
    *col = c;
}

static size_t line_start(struct editor *e, size_t off)
{
    while (off > 0 && e->buf[off - 1] != '\n')
        off--;
    return off;
}

static size_t line_end(struct editor *e, size_t off)
{
    while (off < e->len && e->buf[off] != '\n')
        off++;
    return off;
}

static int count_lines(struct editor *e)
{
    int n = 1;
    for (size_t i = 0; i < e->len; i++)
        n += e->buf[i] == '\n';
    return n;
}

static void insert(struct editor *e, const char *s, size_t n)
{
    if (!reserve(e, e->len + n + 1)) {
        ed_status(e, theme_get()->critical, "File too large (limit 512 KiB).");
        return;
    }
    memmove(e->buf + e->cur + n, e->buf + e->cur, e->len - e->cur);
    memcpy(e->buf + e->cur, s, n);
    e->len += n;
    e->cur += n;
    e->modified = true;
}

static void delete_range(struct editor *e, size_t from, size_t to)
{
    if (to <= from || to > e->len)
        return;
    memmove(e->buf + from, e->buf + to, e->len - to);
    e->len -= to - from;
    e->cur = from;
    e->modified = true;
}

static void move_vertical(struct editor *e, int lines)
{
    size_t ls = line_start(e, e->cur);
    if (e->want_col < 0)
        e->want_col = (int)(e->cur - ls);
    while (lines < 0 && ls > 0) {
        ls = line_start(e, ls - 1);
        lines++;
    }
    while (lines > 0) {
        size_t le = line_end(e, ls);
        if (le >= e->len)
            break;
        ls = le + 1;
        lines--;
    }
    size_t le = line_end(e, ls);
    e->cur = MIN(ls + (size_t)e->want_col, le);
}

static void ed_paint(struct window *w, struct canvas *c)
{
    struct editor *e = w->state;
    const struct theme *th = theme_get();
    int text_h = c->h - 48;
    int rows = text_h / LINE_H;
    int cols = (c->w - GUTTER - 10) / 8;
    int cl, cc;
    pos_of(e, e->cur, &cl, &cc);
    if (cl < e->top_line) e->top_line = cl;
    if (cl >= e->top_line + rows) e->top_line = cl - rows + 1;
    if (cc < e->left_col) e->left_col = cc;
    if (cc >= e->left_col + cols) e->left_col = cc - cols + 1;

    gfx_fill_rect(c, 0, 0, c->w, text_h, th->bg);
    gfx_fill_rect(c, 0, 0, GUTTER - 6, text_h, th->bg2);
    gfx_vline(c, GUTTER - 6, 0, text_h, th->dark_red);
    /* find the first visible line */
    size_t off = 0;
    for (int l = 0; l < e->top_line && off < e->len; off++)
        if (e->buf[off] == '\n')
            l++;
    char num[16];
    int total_lines = count_lines(e);
    for (int row = 0; row < rows; row++) {
        int line = e->top_line + row;
        int y = row * LINE_H + 2;
        if (line >= total_lines || off > e->len)
            break;
        snprintf(num, sizeof(num), "%4d", line + 1);
        gfx_text(c, 4, y, num, ui_font, line == cl ? th->red : th->steel);
        if (line == cl)
            gfx_fill_rect(c, GUTTER - 4, y, c->w - GUTTER + 4, LINE_H, gfx_mix(th->bg, th->panel, 160));
        size_t le = line_end(e, off);
        size_t start = off + (size_t)e->left_col;
        if (start < le)
            gfx_text_n(c, GUTTER, y, e->buf + start, MIN(le - start, (size_t)cols), ui_font, th->text);
        if (line == cl && wm_focused() == w && e->prompt == EP_NONE)
            gfx_fill_rect(c, GUTTER + (cc - e->left_col) * 8, y, 2, LINE_H, th->red);
        off = le + 1;
    }
    /* status bar */
    gfx_fill_rect(c, 0, text_h, c->w, 48, th->panel);
    gfx_hline(c, 0, text_h, c->w, th->dark_red);
    if (e->prompt != EP_NONE) {
        gfx_text(c, 8, text_h + 4, e->prompt == EP_OPEN ? "Open file (absolute path), Enter to confirm, Esc to cancel:"
                                                         : "Save as (absolute path), Enter to confirm, Esc to cancel:", ui_font, th->text2);
        ui_edit_draw(c, (struct ui_rect){ 6, text_h + 22, c->w - 12, 22 }, &e->edit, true, NULL);
        return;
    }
    char info[96];
    snprintf(info, sizeof(info), "Ln %d, Col %d  |  %zu bytes  |  %d lines", cl + 1, cc + 1, e->len, count_lines(e));
    gfx_text(c, 8, text_h + 6, e->path[0] ? e->path : "(untitled - Ctrl+S to choose a path)", ui_bold, th->text);
    gfx_text(c, c->w - 8 - gfx_text_width(info, ui_font), text_h + 6, info, ui_font, th->text2);
    gfx_text(c, 8, text_h + 26, e->status[0] ? e->status : "Ctrl+S save   Ctrl+A save as   Ctrl+O open   Ctrl+N new",
             ui_font, e->status[0] ? e->status_color : th->steel);
}

static void do_save(struct window *w)
{
    struct editor *e = w->state;
    const struct theme *th = theme_get();
    if (!e->path[0]) {
        e->prompt = EP_SAVE_AS;
        ui_edit_set(&e->edit, "/disk/");
        return;
    }
    int r = save(e);
    char msg[128];
    if (r < 0)
        snprintf(msg, sizeof(msg), "Save failed: %s", vfs_strerror(r));
    else
        snprintf(msg, sizeof(msg), "Saved %zu bytes to %s", e->len, e->path);
    ed_status(e, r < 0 ? th->critical : th->success, msg);
    update_title(w);
}

static void ed_key(struct window *w, const struct key_event *ev)
{
    struct editor *e = w->state;
    const struct theme *th = theme_get();
    if (!ev->pressed)
        return;
    if (e->prompt != EP_NONE) {
        if (ev->key == KEY_ESC) {
            e->prompt = EP_NONE;
        } else if (ev->key == KEY_ENTER) {
            enum ed_prompt p = e->prompt;
            e->prompt = EP_NONE;
            char norm[VADOS_PATH_MAX], msg[160];
            if (vfs_normalize("/", e->edit.buf, norm, sizeof(norm)) < 0) {
                ed_status(e, th->critical, "Invalid path.");
            } else if (p == EP_SAVE_AS) {
                strlcpy(e->path, norm, sizeof(e->path));
                do_save(w);
            } else {
                int r = load(e, norm);
                if (r < 0)
                    snprintf(msg, sizeof(msg), "Cannot open %s: %s", norm, vfs_strerror(r));
                else
                    snprintf(msg, sizeof(msg), "Opened %s", norm);
                ed_status(e, r < 0 ? th->critical : th->success, msg);
                update_title(w);
            }
        } else {
            ui_edit_key(&e->edit, ev);
        }
        wm_invalidate(w);
        return;
    }
    bool ctrl = ev->mods & MOD_CTRL;
    bool vertical = false;
    e->status[0] = 0;
    if (ctrl) {
        switch (ev->key) {
        case 's': case 'S':
            if (ev->mods & MOD_SHIFT) {
                e->prompt = EP_SAVE_AS;
                ui_edit_set(&e->edit, e->path[0] ? e->path : "/disk/");
            } else {
                do_save(w);
            }
            break;
        case 'a': case 'A':
            e->prompt = EP_SAVE_AS;
            ui_edit_set(&e->edit, e->path[0] ? e->path : "/disk/");
            break;
        case 'o': case 'O':
            e->prompt = EP_OPEN;
            ui_edit_set(&e->edit, e->path[0] ? e->path : "/");
            break;
        case 'n': case 'N':
            e->len = e->cur = 0;
            e->path[0] = 0;
            e->modified = false;
            e->top_line = e->left_col = 0;
            update_title(w);
            break;
        case KEY_HOME: e->cur = 0; break;
        case KEY_END: e->cur = e->len; break;
        default: return;
        }
        wm_invalidate(w);
        return;
    }
    switch (ev->key) {
    case KEY_LEFT: if (e->cur > 0) e->cur--; break;
    case KEY_RIGHT: if (e->cur < e->len) e->cur++; break;
    case KEY_UP: move_vertical(e, -1); vertical = true; break;
    case KEY_DOWN: move_vertical(e, 1); vertical = true; break;
    case KEY_PGUP: move_vertical(e, -((w->h - 48) / LINE_H - 1)); vertical = true; break;
    case KEY_PGDN: move_vertical(e, (w->h - 48) / LINE_H - 1); vertical = true; break;
    case KEY_HOME: e->cur = line_start(e, e->cur); break;
    case KEY_END: e->cur = line_end(e, e->cur); break;
    case KEY_BACKSPACE: if (e->cur > 0) delete_range(e, e->cur - 1, e->cur); break;
    case KEY_DELETE: if (e->cur < e->len) delete_range(e, e->cur, e->cur + 1); break;
    case KEY_ENTER: insert(e, "\n", 1); break;
    case KEY_TAB: insert(e, "    ", 4); break;
    default:
        if (ev->key >= 32 && ev->key < 127 && !(ev->mods & MOD_ALT)) {
            char ch = (char)ev->key;
            insert(e, &ch, 1);
        } else {
            return;
        }
    }
    if (!vertical)
        e->want_col = -1;
    update_title(w);
    wm_invalidate(w);
}

static void ed_mouse(struct window *w, int x, int y, int kind, uint8_t b, int wheel)
{
    UNUSED(b);
    struct editor *e = w->state;
    if (kind == M_WHEEL) {
        move_vertical(e, wheel * 3);
        wm_invalidate(w);
        return;
    }
    if (kind != M_DOWN || y >= w->h - 48)
        return;
    int line = e->top_line + y / LINE_H;
    int col = e->left_col + MAX(0, (x - GUTTER + 4) / 8);
    size_t off = 0;
    for (int l = 0; l < line && off < e->len; off++)
        if (e->buf[off] == '\n')
            l++;
    size_t le = line_end(e, off);
    e->cur = MIN(off + (size_t)col, le);
    e->want_col = -1;
    wm_invalidate(w);
}

static void ed_destroy(struct window *w)
{
    struct editor *e = w->state;
    kfree(e->buf);
    kfree(e);
}

struct window *editor_open_path(const char *path)
{
    struct editor *e = kzalloc(sizeof(*e));
    if (!e)
        return NULL;
    e->want_col = -1;
    if (!reserve(e, 4096)) {
        kfree(e);
        return NULL;
    }
    struct window *w = wm_create(&app_editor, "TEXT EDITOR", 760, 520);
    if (!w) {
        kfree(e->buf);
        kfree(e);
        return NULL;
    }
    w->state = e;
    w->paint = ed_paint;
    w->key = ed_key;
    w->mouse = ed_mouse;
    w->destroy = ed_destroy;
    if (path) {
        int r = load(e, path);
        if (r < 0) {
            char msg[160];
            snprintf(msg, sizeof(msg), "Cannot open %s: %s", path, vfs_strerror(r));
            ed_status(e, theme_get()->critical, msg);
        } else {
            ed_status(e, theme_get()->steel, "");
        }
    }
    update_title(w);
    return w;
}

static struct window *ed_open(const char *arg)
{
    return editor_open_path(arg);
}

const struct app_def app_editor = {
    "Text Editor", "Edit and save text files", ICON_EDITOR, false, ed_open, "Editor",
};
