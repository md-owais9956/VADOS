/* Character-cell terminal model with a minimal ANSI escape parser. */
#include "term.h"
#include "heap.h"
#include "kstring.h"
#include "cpu.h"

struct term *term_create(int cols, int rows)
{
    struct term *t = kzalloc(sizeof(*t));
    if (!t)
        return NULL;
    t->cells = kzalloc(sizeof(struct term_cell) * (size_t)(cols * rows));
    if (!t->cells) {
        kfree(t);
        return NULL;
    }
    t->cols = cols;
    t->rows = rows;
    t->default_fg = t->fg = TC_TEXT;
    t->default_bg = t->bg = TC_BLACK;
    term_clear(t);
    return t;
}

void term_destroy(struct term *t)
{
    if (!t)
        return;
    kfree(t->cells);
    kfree(t);
}

static void mark_dirty(struct term *t, int y0, int y1)
{
    if (t->dirty_y0 >= t->dirty_y1) {
        t->dirty_y0 = y0;
        t->dirty_y1 = y1;
    } else {
        t->dirty_y0 = MIN(t->dirty_y0, y0);
        t->dirty_y1 = MAX(t->dirty_y1, y1);
    }
    t->version++;
}

static void clear_cells(struct term *t, int from, int count)
{
    for (int i = from; i < from + count; i++) {
        t->cells[i].ch = ' ';
        t->cells[i].fg = t->fg;
        t->cells[i].bg = t->bg;
    }
}

void term_clear(struct term *t)
{
    uint64_t f = irq_save();
    clear_cells(t, 0, t->cols * t->rows);
    t->cx = t->cy = 0;
    mark_dirty(t, 0, t->rows);
    irq_restore(f);
}

static void scroll_up(struct term *t)
{
    memmove(t->cells, t->cells + t->cols, sizeof(struct term_cell) * (size_t)(t->cols * (t->rows - 1)));
    clear_cells(t, t->cols * (t->rows - 1), t->cols);
    mark_dirty(t, 0, t->rows);
}

static void newline(struct term *t)
{
    t->cx = 0;
    if (++t->cy >= t->rows) {
        t->cy = t->rows - 1;
        scroll_up(t);
    }
}

static void apply_sgr(struct term *t)
{
    if (t->esc_count == 0) {
        t->fg = t->default_fg;
        t->bg = t->default_bg;
        return;
    }
    for (int i = 0; i < t->esc_count; i++) {
        int p = t->esc_params[i];
        if (p == 0) {
            t->fg = t->default_fg;
            t->bg = t->default_bg;
        } else if (p >= 30 && p <= 37) {
            t->fg = (uint8_t)(p - 30);
        } else if (p >= 90 && p <= 97) {
            t->fg = (uint8_t)(p - 90 + 8);
        } else if (p >= 40 && p <= 47) {
            t->bg = (uint8_t)(p - 40);
        } else if (p >= 100 && p <= 107) {
            t->bg = (uint8_t)(p - 100 + 8);
        } else if (p == 39) {
            t->fg = t->default_fg;
        } else if (p == 49) {
            t->bg = t->default_bg;
        }
    }
}

static void put_locked(struct term *t, char c)
{
    if (t->esc_state == 1) {
        if (c == '[') {
            t->esc_state = 2;
            t->esc_count = 0;
            t->esc_params[0] = 0;
        } else {
            t->esc_state = 0;
        }
        return;
    }
    if (t->esc_state == 2) {
        if (isdigit(c)) {
            if (t->esc_count == 0)
                t->esc_count = 1;
            int *p = &t->esc_params[t->esc_count - 1];
            if (*p < 1000)
                *p = *p * 10 + (c - '0');
            return;
        }
        if (c == ';') {
            if (t->esc_count == 0)
                t->esc_count = 1;
            if (t->esc_count < 4)
                t->esc_params[t->esc_count++] = 0;
            return;
        }
        t->esc_state = 0;
        switch (c) {
        case 'm':
            apply_sgr(t);
            break;
        case 'J':
            if (t->esc_count && t->esc_params[0] == 2) {
                clear_cells(t, 0, t->cols * t->rows);
                t->cx = t->cy = 0;
                mark_dirty(t, 0, t->rows);
            }
            break;
        case 'H':
            t->cx = t->cy = 0;
            break;
        case 'K':
            clear_cells(t, t->cy * t->cols + t->cx, t->cols - t->cx);
            mark_dirty(t, t->cy, t->cy + 1);
            break;
        default:
            break;
        }
        return;
    }

    switch (c) {
    case '\x1b':
        t->esc_state = 1;
        return;
    case '\n':
        mark_dirty(t, t->cy, t->cy + 1);
        newline(t);
        mark_dirty(t, t->cy, t->cy + 1);
        return;
    case '\r':
        t->cx = 0;
        mark_dirty(t, t->cy, t->cy + 1);
        return;
    case '\b':
        if (t->cx > 0)
            t->cx--;
        mark_dirty(t, t->cy, t->cy + 1);
        return;
    case '\t': {
        int next = (t->cx + 8) & ~7;
        while (t->cx < next && t->cx < t->cols)
            put_locked(t, ' ');
        return;
    }
    default:
        break;
    }
    if (!isprint((unsigned char)c))
        return;
    if (t->cx >= t->cols)
        newline(t);
    struct term_cell *cell = &t->cells[t->cy * t->cols + t->cx];
    cell->ch = c;
    cell->fg = t->fg;
    cell->bg = t->bg;
    t->cx++;
    mark_dirty(t, t->cy, t->cy + 1);
}

void term_putc(struct term *t, char c)
{
    uint64_t f = irq_save();
    put_locked(t, c);
    irq_restore(f);
}

void term_write(struct term *t, const char *s, size_t len)
{
    uint64_t f = irq_save();
    for (size_t i = 0; i < len; i++)
        put_locked(t, s[i]);
    irq_restore(f);
}

bool term_is_dirty(const struct term *t)
{
    return t->dirty_y0 < t->dirty_y1;
}

int term_render(struct term *t, struct canvas *c, int x, int y, const struct font *f,
                 const uint32_t *palette, bool show_cursor, bool full)
{
    uint64_t fl = irq_save();
    int y0 = full ? 0 : t->dirty_y0;
    int y1 = full ? t->rows : t->dirty_y1;
    t->dirty_y0 = t->dirty_y1 = 0;
    irq_restore(fl);
    if (y0 >= y1)
        return -1;

    int fw = (int)f->width, fh = (int)f->height;
    for (int row = y0; row < y1 && row < t->rows; row++) {
        for (int col = 0; col < t->cols; col++) {
            struct term_cell cell = t->cells[row * t->cols + col];
            uint32_t fg = palette[cell.fg & 15], bg = palette[cell.bg & 15];
            if (show_cursor && row == t->cy && col == t->cx) {
                uint32_t tmp = fg;
                fg = bg;
                bg = palette[TC_RED];
                if (cell.ch == ' ')
                    fg = tmp;
            }
            gfx_char(c, x + col * fw, y + row * fh, cell.ch, f, fg, bg);
        }
    }
    /* cursor past the last column of the row */
    if (show_cursor && t->cx >= t->cols && t->cy >= y0 && t->cy < y1)
        gfx_fill_rect(c, x + (t->cols - 1) * fw, y + t->cy * fh + fh - 2, fw, 2, palette[TC_RED]);
    return (y0 << 16) | MIN(y1, t->rows);
}
