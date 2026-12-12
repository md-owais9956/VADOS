/* IMPERIAL ARCHIVES: file manager over the VFS (ramfs, initrd, devfs, FAT32). */
#include "../core/gui_internal.h"
#include "heap.h"
#include "kprintf.h"
#include "kstring.h"
#include "vfs.h"

#define MAXE 256
#define ROW_H 20
#define LIST_Y 74

struct entry {
    char name[96];
    uint32_t mode;
    uint64_t size;
};

enum prompt_kind { P_NONE, P_MKDIR, P_NEWFILE, P_RENAME };

struct archives {
    char cwd[VADOS_PATH_MAX];
    struct entry *ents;
    int n, sel, scroll;
    char status[128];
    uint32_t status_color;
    bool confirm_delete;
    enum prompt_kind prompt;
    struct ui_edit edit;
    struct ui_rect b_up, b_open, b_mkdir, b_new, b_del, b_refresh, path_r;
    char fsinfo[96];
};

static int entry_cmp(const struct entry *a, const struct entry *b)
{
    bool da = a->mode & VADOS_S_IFDIR, db = b->mode & VADOS_S_IFDIR;
    if (da != db)
        return da ? -1 : 1;
    return strcmp(a->name, b->name);
}

static void status(struct archives *a, uint32_t color, const char *msg)
{
    strlcpy(a->status, msg, sizeof(a->status));
    a->status_color = color;
}

static void load_dir(struct archives *a)
{
    const struct theme *th = theme_get();
    a->n = 0;
    struct file *f;
    int r = vfs_open(a->cwd, O_RDONLY | O_DIRECTORY, "/", &f);
    if (r < 0) {
        char msg[128];
        snprintf(msg, sizeof(msg), "Cannot open %s: %s", a->cwd, vfs_strerror(r));
        status(a, th->critical, msg);
        return;
    }
    struct vados_dirent *de = kmalloc(sizeof(*de));
    for (uint64_t i = 0; a->n < MAXE && vfs_readdir(f, i, de) == 0; i++) {
        strlcpy(a->ents[a->n].name, de->name, sizeof(a->ents[a->n].name));
        a->ents[a->n].mode = de->mode;
        a->ents[a->n].size = de->size;
        a->n++;
    }
    kfree(de);
    vfs_close(f);
    /* insertion sort: directories first, then by name */
    for (int i = 1; i < a->n; i++) {
        struct entry tmp = a->ents[i];
        int j = i - 1;
        while (j >= 0 && entry_cmp(&a->ents[j], &tmp) > 0) {
            a->ents[j + 1] = a->ents[j];
            j--;
        }
        a->ents[j + 1] = tmp;
    }
    a->sel = CLAMP(a->sel, 0, MAX(0, a->n - 1));
    /* capacity of the containing mount */
    size_t nm;
    const struct fs_mount *m = vfs_mounts(&nm), *best = NULL;
    size_t best_len = 0;
    for (size_t i = 0; i < nm; i++) {
        size_t l = strlen(m[i].path);
        bool match = strcmp(m[i].path, "/") == 0 || (strncmp(a->cwd, m[i].path, l) == 0 && (a->cwd[l] == 0 || a->cwd[l] == '/'));
        if (match && l >= best_len) {
            best = &m[i];
            best_len = l;
        }
    }
    a->fsinfo[0] = 0;
    if (best) {
        uint64_t total = 0, free_b = 0;
        if (best->statfs && best->statfs((struct fs_mount *)best, &total, &free_b) == 0) {
            char t[16], fr[16];
            format_size(t, sizeof(t), total);
            format_size(fr, sizeof(fr), free_b);
            snprintf(a->fsinfo, sizeof(a->fsinfo), "%s on %s  |  %s free of %s%s", best->fstype, best->path, fr, t,
                     best->readonly ? "  |  read-only" : "");
        } else {
            snprintf(a->fsinfo, sizeof(a->fsinfo), "%s on %s%s", best->fstype, best->path, best->readonly ? " (read-only)" : "");
        }
    }
}

static void child_path(struct archives *a, const char *name, char *out, size_t n)
{
    if (strcmp(a->cwd, "/") == 0)
        snprintf(out, n, "/%s", name);
    else
        snprintf(out, n, "%s/%s", a->cwd, name);
}

static void go_up(struct archives *a)
{
    char tmp[VADOS_PATH_MAX];
    if (vfs_normalize(a->cwd, "..", tmp, sizeof(tmp)) == 0)
        strlcpy(a->cwd, tmp, sizeof(a->cwd));
    a->sel = 0;
    a->scroll = 0;
    load_dir(a);
}

static void open_selected(struct archives *a)
{
    if (a->n == 0)
        return;
    struct entry *e = &a->ents[a->sel];
    char path[VADOS_PATH_MAX];
    child_path(a, e->name, path, sizeof(path));
    if (e->mode & VADOS_S_IFDIR) {
        strlcpy(a->cwd, path, sizeof(a->cwd));
        a->sel = 0;
        a->scroll = 0;
        load_dir(a);
        status(a, theme_get()->steel, "");
    } else if (e->mode & VADOS_S_IFCHR) {
        status(a, theme_get()->amber, "Device files cannot be opened in the editor.");
    } else {
        editor_open_path(path);
    }
}

static void delete_selected(struct archives *a)
{
    const struct theme *th = theme_get();
    if (a->n == 0)
        return;
    struct entry *e = &a->ents[a->sel];
    if (!a->confirm_delete) {
        a->confirm_delete = true;
        char msg[128];
        snprintf(msg, sizeof(msg), "Delete '%s'? Press DELETE again to confirm.", e->name);
        status(a, th->amber, msg);
        return;
    }
    a->confirm_delete = false;
    char path[VADOS_PATH_MAX], msg[160];
    child_path(a, e->name, path, sizeof(path));
    int r = vfs_unlink(path, "/");
    if (r < 0)
        snprintf(msg, sizeof(msg), "Delete failed: %s", vfs_strerror(r));
    else
        snprintf(msg, sizeof(msg), "Deleted %s", path);
    status(a, r < 0 ? th->critical : th->success, msg);
    load_dir(a);
}

static void finish_prompt(struct archives *a)
{
    const struct theme *th = theme_get();
    enum prompt_kind k = a->prompt;
    a->prompt = P_NONE;
    if (a->edit.len == 0 || strchr(a->edit.buf, '/')) {
        status(a, th->amber, "Invalid name.");
        return;
    }
    char path[VADOS_PATH_MAX], msg[160];
    child_path(a, a->edit.buf, path, sizeof(path));
    int r = k == P_MKDIR ? vfs_mkdir(path, "/") : vfs_write_file(path, "/", "", 0, false);
    if (r < 0)
        snprintf(msg, sizeof(msg), "Could not create %s: %s", path, vfs_strerror(r));
    else
        snprintf(msg, sizeof(msg), "Created %s", path);
    status(a, r < 0 ? th->critical : th->success, msg);
    load_dir(a);
    for (int i = 0; i < a->n; i++)
        if (strcmp(a->ents[i].name, a->edit.buf) == 0)
            a->sel = i;
}

static void begin_prompt(struct archives *a, enum prompt_kind k)
{
    a->prompt = k;
    ui_edit_set(&a->edit, "");
    status(a, theme_get()->text2, k == P_MKDIR ? "New folder name (Enter to create, Esc to cancel):"
                                               : "New file name (Enter to create, Esc to cancel):");
}

static void arch_paint(struct window *w, struct canvas *c)
{
    struct archives *a = w->state;
    const struct theme *th = theme_get();
    ui_clear(c);
    gfx_fill_rect(c, 0, 0, c->w, 36, th->panel);
    int bx = 8;
    a->b_up = (struct ui_rect){ bx, 6, 52, 24 }; bx += 58;
    a->b_open = (struct ui_rect){ bx, 6, 64, 24 }; bx += 70;
    a->b_mkdir = (struct ui_rect){ bx, 6, 108, 24 }; bx += 114;
    a->b_new = (struct ui_rect){ bx, 6, 92, 24 }; bx += 98;
    a->b_del = (struct ui_rect){ bx, 6, 80, 24 }; bx += 86;
    a->b_refresh = (struct ui_rect){ bx, 6, 84, 24 };
    ui_button(c, a->b_up, "UP", false, strcmp(a->cwd, "/") != 0);
    ui_button(c, a->b_open, "OPEN", true, a->n > 0);
    ui_button(c, a->b_mkdir, "NEW FOLDER", false, true);
    ui_button(c, a->b_new, "NEW FILE", false, true);
    ui_button(c, a->b_del, "DELETE", false, a->n > 0);
    ui_button(c, a->b_refresh, "REFRESH", false, true);
    a->path_r = (struct ui_rect){ 8, 42, c->w - 16, 24 };
    gfx_fill_rect(c, a->path_r.x, a->path_r.y, a->path_r.w, a->path_r.h, th->bg);
    gfx_rect(c, a->path_r.x, a->path_r.y, a->path_r.w, a->path_r.h, gfx_mix(th->bg, th->steel, 80));
    gfx_text(c, 16, 46, "ARCHIVE", ui_bold, th->red);
    ui_text_clipped(c, 84, 46, c->w - 100, a->cwd, ui_font, th->text);

    int list_bottom = c->h - 52;
    int visible = (list_bottom - LIST_Y) / ROW_H;
    if (a->sel < a->scroll) a->scroll = a->sel;
    if (a->sel >= a->scroll + visible) a->scroll = a->sel - visible + 1;
    char buf[64];
    for (int row = 0; row < visible && a->scroll + row < a->n; row++) {
        int i = a->scroll + row;
        struct entry *e = &a->ents[i];
        int y = LIST_Y + row * ROW_H;
        ui_row_highlight(c, 4, y, c->w - 8, ROW_H, i == a->sel, wm_focused() == w);
        bool dir = e->mode & VADOS_S_IFDIR, dev = e->mode & VADOS_S_IFCHR;
        if (dir)
            ui_icon(c, 20, y + 10, 14, ICON_ARCHIVES, th->amber);
        else
            ui_icon(c, 20, y + 10, 14, dev ? ICON_SETTINGS : ICON_EDITOR, dev ? th->steel : th->text2);
        ui_text_clipped(c, 38, y + 2, c->w - 200, e->name, ui_font, dir ? th->text : th->text2);
        if (dir)
            strlcpy(buf, "<DIR>", sizeof(buf));
        else if (dev)
            strlcpy(buf, "device", sizeof(buf));
        else
            format_size(buf, sizeof(buf), e->size);
        gfx_text(c, c->w - 12 - gfx_text_width(buf, ui_font), y + 2, buf, ui_font, th->steel);
    }
    if (a->n == 0)
        gfx_text(c, 20, LIST_Y + 4, "(empty)", ui_font, th->steel);

    gfx_fill_rect(c, 0, c->h - 50, c->w, 50, th->panel);
    if (a->prompt != P_NONE) {
        gfx_text(c, 10, c->h - 46, a->status, ui_font, th->text2);
        ui_edit_draw(c, (struct ui_rect){ 8, c->h - 28, c->w - 16, 22 }, &a->edit, true, NULL);
    } else {
        gfx_text(c, 10, c->h - 44, a->status[0] ? a->status : "Enter: open   Backspace: up   N: new folder   F: new file   Del: delete",
                 ui_font, a->status[0] ? a->status_color : th->steel);
        snprintf(buf, sizeof(buf), "%d item(s)", a->n);
        gfx_text(c, 10, c->h - 22, buf, ui_font, th->steel);
        ui_text_clipped(c, 120, c->h - 22, c->w - 130, a->fsinfo, ui_font, th->steel);
    }
}

static void arch_key(struct window *w, const struct key_event *ev)
{
    struct archives *a = w->state;
    if (!ev->pressed)
        return;
    if (a->prompt != P_NONE) {
        if (ev->key == KEY_ENTER)
            finish_prompt(a);
        else if (ev->key == KEY_ESC) {
            a->prompt = P_NONE;
            status(a, theme_get()->steel, "");
        } else
            ui_edit_key(&a->edit, ev);
        wm_invalidate(w);
        return;
    }
    if (ev->key != KEY_DELETE)
        a->confirm_delete = false;
    switch (ev->key) {
    case KEY_UP: if (a->sel > 0) a->sel--; break;
    case KEY_DOWN: if (a->sel < a->n - 1) a->sel++; break;
    case KEY_HOME: a->sel = 0; break;
    case KEY_END: a->sel = MAX(0, a->n - 1); break;
    case KEY_PGUP: a->sel = MAX(0, a->sel - 10); break;
    case KEY_PGDN: a->sel = MAX(0, MIN(a->n - 1, a->sel + 10)); break;
    case KEY_ENTER: open_selected(a); break;
    case KEY_BACKSPACE: go_up(a); break;
    case KEY_DELETE: delete_selected(a); break;
    case 'n': case 'N': begin_prompt(a, P_MKDIR); break;
    case 'f': case 'F': begin_prompt(a, P_NEWFILE); break;
    case 'r': case 'R': load_dir(a); break;
    default: return;
    }
    wm_invalidate(w);
}

static void arch_mouse(struct window *w, int x, int y, int kind, uint8_t b, int wheel)
{
    UNUSED(b);
    struct archives *a = w->state;
    if (kind == M_WHEEL) {
        a->sel = CLAMP(a->sel + wheel * 3, 0, MAX(0, a->n - 1));
        wm_invalidate(w);
        return;
    }
    if (kind != M_DOWN && kind != M_DOUBLE)
        return;
    if (a->prompt != P_NONE && y < w->h - 50)
        a->prompt = P_NONE;
    if (ui_hit(a->b_up, x, y)) go_up(a);
    else if (ui_hit(a->b_open, x, y)) open_selected(a);
    else if (ui_hit(a->b_mkdir, x, y)) begin_prompt(a, P_MKDIR);
    else if (ui_hit(a->b_new, x, y)) begin_prompt(a, P_NEWFILE);
    else if (ui_hit(a->b_del, x, y)) delete_selected(a);
    else if (ui_hit(a->b_refresh, x, y)) load_dir(a);
    else if (y >= LIST_Y && y < w->h - 52) {
        int i = a->scroll + (y - LIST_Y) / ROW_H;
        if (i < a->n) {
            a->sel = i;
            a->confirm_delete = false;
            if (kind == M_DOUBLE)
                open_selected(a);
        }
    }
    wm_invalidate(w);
}

static void arch_destroy(struct window *w)
{
    struct archives *a = w->state;
    kfree(a->ents);
    kfree(a);
}

static struct window *arch_open(const char *arg)
{
    struct archives *a = kzalloc(sizeof(*a));
    if (!a)
        return NULL;
    a->ents = kcalloc(MAXE, sizeof(struct entry));
    struct window *w = a->ents ? wm_create(&app_archives, "IMPERIAL ARCHIVES", 700, 500) : NULL;
    if (!w) {
        kfree(a->ents);
        kfree(a);
        return NULL;
    }
    struct vados_stat st;
    strlcpy(a->cwd, arg ? arg : (vfs_stat("/disk", "/", &st) == 0 ? "/disk" : "/"), sizeof(a->cwd));
    load_dir(a);
    w->state = a;
    w->paint = arch_paint;
    w->key = arch_key;
    w->mouse = arch_mouse;
    w->destroy = arch_destroy;
    return w;
}

const struct app_def app_archives = {
    "Imperial Archives", "File manager: browse, create, open, delete", ICON_ARCHIVES, false, arch_open, "Archives",
};
