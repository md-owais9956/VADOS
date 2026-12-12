/*
 * Software 2D rasteriser used by the console, the panic screen and the GUI.
 * All drawing honours the canvas clip rectangle. Integer arithmetic only:
 * the kernel is built without SSE/x87.
 */
#include "fb.h"
#include "heap.h"
#include "kstring.h"

void canvas_init(struct canvas *c, uint32_t *px, int w, int h, int stride)
{
    c->px = px;
    c->w = w;
    c->h = h;
    c->stride = stride;
    canvas_reset_clip(c);
}

struct canvas *canvas_create(int w, int h)
{
    struct canvas *c = kmalloc(sizeof(*c));
    if (!c)
        return NULL;
    uint32_t *px = kmalloc((size_t)w * (size_t)h * 4);
    if (!px) {
        kfree(c);
        return NULL;
    }
    canvas_init(c, px, w, h, w);
    return c;
}

void canvas_destroy(struct canvas *c)
{
    if (!c)
        return;
    kfree(c->px);
    kfree(c);
}

void canvas_reset_clip(struct canvas *c)
{
    c->clip_x0 = 0;
    c->clip_y0 = 0;
    c->clip_x1 = c->w;
    c->clip_y1 = c->h;
}

void canvas_set_clip(struct canvas *c, int x, int y, int w, int h)
{
    c->clip_x0 = MAX(x, 0);
    c->clip_y0 = MAX(y, 0);
    c->clip_x1 = MIN(x + w, c->w);
    c->clip_y1 = MIN(y + h, c->h);
}

static inline bool clip_rect(const struct canvas *c, int *x, int *y, int *w, int *h)
{
    int x0 = MAX(*x, c->clip_x0), y0 = MAX(*y, c->clip_y0);
    int x1 = MIN(*x + *w, c->clip_x1), y1 = MIN(*y + *h, c->clip_y1);
    if (x1 <= x0 || y1 <= y0)
        return false;
    *x = x0;
    *y = y0;
    *w = x1 - x0;
    *h = y1 - y0;
    return true;
}

void gfx_pixel(struct canvas *c, int x, int y, uint32_t color)
{
    if (x >= c->clip_x0 && x < c->clip_x1 && y >= c->clip_y0 && y < c->clip_y1)
        c->px[(uint64_t)y * c->stride + x] = color;
}

void gfx_fill_rect(struct canvas *c, int x, int y, int w, int h, uint32_t color)
{
    if (!clip_rect(c, &x, &y, &w, &h))
        return;
    for (int row = y; row < y + h; row++)
        memset32(c->px + (uint64_t)row * c->stride + x, color, (size_t)w);
}

void gfx_hline(struct canvas *c, int x, int y, int w, uint32_t color)
{
    gfx_fill_rect(c, x, y, w, 1, color);
}

void gfx_vline(struct canvas *c, int x, int y, int h, uint32_t color)
{
    gfx_fill_rect(c, x, y, 1, h, color);
}

void gfx_rect(struct canvas *c, int x, int y, int w, int h, uint32_t color)
{
    gfx_hline(c, x, y, w, color);
    gfx_hline(c, x, y + h - 1, w, color);
    gfx_vline(c, x, y, h, color);
    gfx_vline(c, x + w - 1, y, h, color);
}

void gfx_line(struct canvas *c, int x0, int y0, int x1, int y1, uint32_t color)
{
    int dx = x1 > x0 ? x1 - x0 : x0 - x1;
    int dy = y1 > y0 ? y0 - y1 : y1 - y0;
    int sx = x0 < x1 ? 1 : -1, sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;
    for (;;) {
        gfx_pixel(c, x0, y0, color);
        if (x0 == x1 && y0 == y1)
            break;
        int e2 = 2 * err;
        if (e2 >= dy) { err += dy; x0 += sx; }
        if (e2 <= dx) { err += dx; y0 += sy; }
    }
}

uint32_t gfx_mix(uint32_t a, uint32_t b, uint8_t t)
{
    uint32_t inv = 255u - t;
    uint32_t r = (((a >> 16) & 0xFF) * inv + ((b >> 16) & 0xFF) * t) / 255;
    uint32_t g = (((a >> 8) & 0xFF) * inv + ((b >> 8) & 0xFF) * t) / 255;
    uint32_t bl = ((a & 0xFF) * inv + (b & 0xFF) * t) / 255;
    return (r << 16) | (g << 8) | bl;
}

void gfx_blend_rect(struct canvas *c, int x, int y, int w, int h, uint32_t color, uint8_t alpha)
{
    if (!clip_rect(c, &x, &y, &w, &h))
        return;
    for (int row = y; row < y + h; row++) {
        uint32_t *p = c->px + (uint64_t)row * c->stride + x;
        for (int i = 0; i < w; i++)
            p[i] = gfx_mix(p[i], color, alpha);
    }
}

void gfx_gradient_v(struct canvas *c, int x, int y, int w, int h, uint32_t top, uint32_t bottom)
{
    for (int i = 0; i < h; i++)
        gfx_hline(c, x, y + i, w, gfx_mix(top, bottom, (uint8_t)(h > 1 ? i * 255 / (h - 1) : 0)));
}

void gfx_circle(struct canvas *c, int cx, int cy, int r, uint32_t color)
{
    int x = r, y = 0, err = 1 - r;
    while (x >= y) {
        gfx_pixel(c, cx + x, cy + y, color); gfx_pixel(c, cx - x, cy + y, color);
        gfx_pixel(c, cx + x, cy - y, color); gfx_pixel(c, cx - x, cy - y, color);
        gfx_pixel(c, cx + y, cy + x, color); gfx_pixel(c, cx - y, cy + x, color);
        gfx_pixel(c, cx + y, cy - x, color); gfx_pixel(c, cx - y, cy - x, color);
        y++;
        if (err < 0) {
            err += 2 * y + 1;
        } else {
            x--;
            err += 2 * (y - x) + 1;
        }
    }
}

static int isqrt(int v)
{
    if (v <= 0)
        return 0;
    int r = 0, bit = 1 << 30;
    while (bit > v)
        bit >>= 2;
    while (bit) {
        if (v >= r + bit) {
            v -= r + bit;
            r = (r >> 1) + bit;
        } else {
            r >>= 1;
        }
        bit >>= 2;
    }
    return r;
}

void gfx_fill_circle(struct canvas *c, int cx, int cy, int r, uint32_t color)
{
    for (int dy = -r; dy <= r; dy++) {
        int half = isqrt(r * r - dy * dy);
        gfx_hline(c, cx - half, cy + dy, 2 * half + 1, color);
    }
}

void gfx_ring(struct canvas *c, int cx, int cy, int r_outer, int r_inner, uint32_t color)
{
    for (int dy = -r_outer; dy <= r_outer; dy++) {
        int ho = isqrt(r_outer * r_outer - dy * dy);
        if (dy > -r_inner && dy < r_inner) {
            int hi = isqrt(r_inner * r_inner - dy * dy);
            gfx_hline(c, cx - ho, cy + dy, ho - hi, color);
            gfx_hline(c, cx + hi + 1, cy + dy, ho - hi, color);
        } else {
            gfx_hline(c, cx - ho, cy + dy, 2 * ho + 1, color);
        }
    }
}

/* Scanline polygon fill (even-odd rule), up to 32 vertices. */
void gfx_fill_polygon(struct canvas *c, const int *xs, const int *ys, int n, uint32_t color)
{
    if (n < 3 || n > 32)
        return;
    int ymin = ys[0], ymax = ys[0];
    for (int i = 1; i < n; i++) {
        ymin = MIN(ymin, ys[i]);
        ymax = MAX(ymax, ys[i]);
    }
    int nodes[32];
    for (int y = ymin; y <= ymax; y++) {
        int count = 0;
        for (int i = 0, j = n - 1; i < n; j = i++) {
            if ((ys[i] <= y && ys[j] > y) || (ys[j] <= y && ys[i] > y))
                nodes[count++] = xs[i] + (y - ys[i]) * (xs[j] - xs[i]) / (ys[j] - ys[i]);
        }
        for (int i = 1; i < count; i++) {           /* insertion sort */
            int v = nodes[i], k = i - 1;
            while (k >= 0 && nodes[k] > v) {
                nodes[k + 1] = nodes[k];
                k--;
            }
            nodes[k + 1] = v;
        }
        for (int i = 0; i + 1 < count; i += 2)
            gfx_hline(c, nodes[i], y, nodes[i + 1] - nodes[i], color);
    }
}

void gfx_blit(struct canvas *dst, int dx, int dy, const struct canvas *src, int sx, int sy, int w, int h)
{
    /* clip against the source */
    if (sx < 0) { w += sx; dx -= sx; sx = 0; }
    if (sy < 0) { h += sy; dy -= sy; sy = 0; }
    w = MIN(w, src->w - sx);
    h = MIN(h, src->h - sy);
    /* clip against the destination */
    int ox = dx, oy = dy;
    if (!clip_rect(dst, &dx, &dy, &w, &h))
        return;
    sx += dx - ox;
    sy += dy - oy;
    for (int row = 0; row < h; row++)
        memcpy(dst->px + (uint64_t)(dy + row) * dst->stride + dx,
               src->px + (uint64_t)(sy + row) * src->stride + sx, (size_t)w * 4);
}

void gfx_char(struct canvas *c, int x, int y, char ch, const struct font *f, uint32_t fg, uint32_t bg)
{
    const uint8_t *g = font_glyph(f, (uint8_t)ch);
    int fw = (int)f->width, fh = (int)f->height;
    /* fast reject when fully clipped */
    if (x >= c->clip_x1 || y >= c->clip_y1 || x + fw <= c->clip_x0 || y + fh <= c->clip_y0)
        return;
    bool inside = x >= c->clip_x0 && y >= c->clip_y0 && x + fw <= c->clip_x1 && y + fh <= c->clip_y1;
    for (int row = 0; row < fh; row++) {
        const uint8_t *bits = g + row * f->bytes_per_row;
        uint32_t *line = c->px + (uint64_t)(y + row) * c->stride + x;
        for (int col = 0; col < fw; col++) {
            bool on = bits[col >> 3] & (0x80 >> (col & 7));
            uint32_t color = on ? fg : bg;
            if (color == GFX_TRANSPARENT)
                continue;
            if (inside)
                line[col] = color;
            else
                gfx_pixel(c, x + col, y + row, color);
        }
    }
}

int gfx_text_n(struct canvas *c, int x, int y, const char *s, size_t n, const struct font *f, uint32_t fg)
{
    int start = x;
    for (size_t i = 0; i < n && s[i]; i++) {
        gfx_char(c, x, y, s[i], f, fg, GFX_TRANSPARENT);
        x += (int)f->width;
    }
    return x - start;
}

int gfx_text(struct canvas *c, int x, int y, const char *s, const struct font *f, uint32_t fg)
{
    return gfx_text_n(c, x, y, s, SIZE_MAX, f, fg);
}

int gfx_text_width(const char *s, const struct font *f)
{
    return (int)(strlen(s) * f->width);
}

void gfx_text_centered(struct canvas *c, int cx, int y, const char *s, const struct font *f, uint32_t fg)
{
    gfx_text(c, cx - gfx_text_width(s, f) / 2, y, s, f, fg);
}

int gfx_text_spaced(struct canvas *c, int x, int y, const char *s, const struct font *f, uint32_t fg, int spacing)
{
    int start = x;
    for (; *s; s++) {
        gfx_char(c, x, y, *s, f, fg, GFX_TRANSPARENT);
        x += (int)f->width + spacing;
    }
    return x - start;
}
