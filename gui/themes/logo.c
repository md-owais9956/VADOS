/*
 * The VADOS emblem: an original geometric design (not a reproduction of any
 * Star Wars insignia). A pointy-top hexagonal frame encloses an upward wedge
 * evoking a capital ship seen from above, split by a vertical "visor" slit,
 * with a horizontal command bar beneath it.
 *
 * The same geometry is exported as docs/assets/vados-logo.svg.
 */
#include "fb.h"

/* cos/sin of 30 degrees scaled by 1000 */
#define C30 866
#define S30 500

static void hexagon(int cx, int cy, int r, int *xs, int *ys)
{
    xs[0] = cx;                 ys[0] = cy - r;
    xs[1] = cx + r * C30 / 1000; ys[1] = cy - r * S30 / 1000;
    xs[2] = cx + r * C30 / 1000; ys[2] = cy + r * S30 / 1000;
    xs[3] = cx;                 ys[3] = cy + r;
    xs[4] = cx - r * C30 / 1000; ys[4] = cy + r * S30 / 1000;
    xs[5] = cx - r * C30 / 1000; ys[5] = cy - r * S30 / 1000;
}

void logo_draw(struct canvas *c, int cx, int cy, int r, uint32_t primary, uint32_t secondary, uint32_t bg)
{
    int xs[8], ys[8];

    /* outer hexagonal frame: filled primary hexagon with a bg hexagon cut out */
    hexagon(cx, cy, r, xs, ys);
    gfx_fill_polygon(c, xs, ys, 6, primary);
    hexagon(cx, cy, r - r / 9 - 1, xs, ys);
    gfx_fill_polygon(c, xs, ys, 6, bg);
    /* thin inner hairline */
    hexagon(cx, cy, r - r / 5, xs, ys);
    gfx_fill_polygon(c, xs, ys, 6, secondary);
    hexagon(cx, cy, r - r / 5 - 2, xs, ys);
    gfx_fill_polygon(c, xs, ys, 6, bg);

    /* the wedge */
    int top = cy - r * 58 / 100;
    int base = cy + r * 30 / 100;
    int half = r * 44 / 100;
    int wx[4] = { cx, cx + half, cx, cx - half };
    int wy[4] = { top, base, base - r / 7, base };
    gfx_fill_polygon(c, wx, wy, 4, secondary);

    /* visor slit through the wedge */
    int slit_w = MAX(2, r / 14);
    gfx_fill_rect(c, cx - slit_w / 2, top + r / 6, slit_w, (base - r / 7) - (top + r / 6), primary);

    /* command bar */
    int bar_y = cy + r * 42 / 100;
    gfx_fill_rect(c, cx - half, bar_y, 2 * half + 1, MAX(2, r / 12), primary);
    /* side ticks */
    gfx_fill_rect(c, cx - half - r / 6, bar_y, r / 10, MAX(2, r / 12), secondary);
    gfx_fill_rect(c, cx + half + r / 6 - r / 10 + 1, bar_y, r / 10, MAX(2, r / 12), secondary);
}
