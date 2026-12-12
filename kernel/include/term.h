/*
 * Character-cell terminal model. Output from the shell and user programs is
 * written into a `struct term`; the boot console and GUI terminal windows
 * render it. Supports a small ANSI subset: SGR colours (ESC[...m),
 * clear screen (ESC[2J), cursor home (ESC[H), and clear to end of line (ESC[K).
 */
#ifndef VADOS_TERM_H
#define VADOS_TERM_H

#include "types.h"
#include "fb.h"

struct term_cell {
    char ch;
    uint8_t fg;     /* palette index 0-15 */
    uint8_t bg;
    uint8_t pad;
};

struct term {
    int cols, rows;
    struct term_cell *cells;
    int cx, cy;
    uint8_t fg, bg;
    uint8_t default_fg, default_bg;
    int esc_state;
    int esc_params[4];
    int esc_count;
    int dirty_y0, dirty_y1;     /* dirty row range, y1 exclusive; y0>=y1 means clean */
    uint64_t version;           /* bumps on every change */
    uint64_t lock_flags;
};

/* Palette indices (ANSI-compatible order). */
enum {
    TC_BLACK = 0, TC_RED, TC_GREEN, TC_AMBER, TC_STEEL, TC_DARKRED, TC_DIM, TC_TEXT,
    TC_GREY, TC_CRIT, TC_BGREEN, TC_YELLOW, TC_BSTEEL, TC_BDARKRED, TC_BDIM, TC_WHITE,
};

struct term *term_create(int cols, int rows);
void term_destroy(struct term *t);
void term_write(struct term *t, const char *s, size_t len);
void term_putc(struct term *t, char c);
void term_clear(struct term *t);
/* Render dirty rows (or everything if `full`) at (x, y). Clears dirty state.
 * Returns the rendered row range packed as (y0 << 16) | y1, or -1 if none. */
int term_render(struct term *t, struct canvas *c, int x, int y, const struct font *f,
                 const uint32_t *palette, bool show_cursor, bool full);
bool term_is_dirty(const struct term *t);

#endif
