#ifndef VADOS_FB_H
#define VADOS_FB_H

#include "types.h"
#include "../drivers/framebuffer/font.h"

/* A drawable surface. Pixels are always 0x00RRGGBB; fb_present() converts to
 * the hardware format if the framebuffer uses a different channel layout. */
struct canvas {
    uint32_t *px;
    int w, h;
    int stride;                 /* pixels per row */
    int clip_x0, clip_y0, clip_x1, clip_y1;  /* clip rectangle, exclusive end */
};

struct fb_info {
    uint64_t phys;
    uint32_t width, height;
    uint32_t pitch;             /* bytes per row */
    uint16_t bpp;
    uint8_t red_shift, green_shift, blue_shift;
    bool native_rgb;            /* 0x00RRGGBB layout: no conversion needed */
};

bool fb_init(void *address, uint32_t width, uint32_t height, uint32_t pitch, uint16_t bpp,
             uint8_t rs, uint8_t gs, uint8_t bs);
bool fb_ready(void);
const struct fb_info *fb_get_info(void);
/* Canvas aliasing the hardware framebuffer (only valid for 32 bpp RGB). */
struct canvas *fb_screen(void);
/* Copy a rectangle of `src` (same size as the screen) to the framebuffer. */
void fb_present(const struct canvas *src, int x, int y, int w, int h);

/* ---- canvas drawing (kernel/drivers/framebuffer/gfx.c) ---------------- */
void canvas_init(struct canvas *c, uint32_t *px, int w, int h, int stride);
struct canvas *canvas_create(int w, int h);      /* heap-backed */
void canvas_destroy(struct canvas *c);
void canvas_set_clip(struct canvas *c, int x, int y, int w, int h);
void canvas_reset_clip(struct canvas *c);

void gfx_pixel(struct canvas *c, int x, int y, uint32_t color);
void gfx_fill_rect(struct canvas *c, int x, int y, int w, int h, uint32_t color);
void gfx_rect(struct canvas *c, int x, int y, int w, int h, uint32_t color);
void gfx_hline(struct canvas *c, int x, int y, int w, uint32_t color);
void gfx_vline(struct canvas *c, int x, int y, int h, uint32_t color);
void gfx_line(struct canvas *c, int x0, int y0, int x1, int y1, uint32_t color);
/* alpha: 0 (transparent) .. 255 (opaque) */
void gfx_blend_rect(struct canvas *c, int x, int y, int w, int h, uint32_t color, uint8_t alpha);
void gfx_gradient_v(struct canvas *c, int x, int y, int w, int h, uint32_t top, uint32_t bottom);
void gfx_circle(struct canvas *c, int cx, int cy, int r, uint32_t color);
void gfx_fill_circle(struct canvas *c, int cx, int cy, int r, uint32_t color);
void gfx_ring(struct canvas *c, int cx, int cy, int r_outer, int r_inner, uint32_t color);
void gfx_fill_polygon(struct canvas *c, const int *xs, const int *ys, int n, uint32_t color);
void gfx_blit(struct canvas *dst, int dx, int dy, const struct canvas *src, int sx, int sy, int w, int h);

/* Text. `bg` may be GFX_TRANSPARENT. */
#define GFX_TRANSPARENT 0xFF000000u
void gfx_char(struct canvas *c, int x, int y, char ch, const struct font *f, uint32_t fg, uint32_t bg);
int  gfx_text(struct canvas *c, int x, int y, const char *s, const struct font *f, uint32_t fg);
int  gfx_text_n(struct canvas *c, int x, int y, const char *s, size_t n, const struct font *f, uint32_t fg);
int  gfx_text_width(const char *s, const struct font *f);
void gfx_text_centered(struct canvas *c, int cx, int y, const char *s, const struct font *f, uint32_t fg);
/* Letter-spaced text for the Imperial display style. */
int  gfx_text_spaced(struct canvas *c, int x, int y, const char *s, const struct font *f, uint32_t fg, int spacing);

uint32_t gfx_mix(uint32_t a, uint32_t b, uint8_t t);   /* t=0 -> a, 255 -> b */

/* Original VADOS emblem (procedural vector art). */
void logo_draw(struct canvas *c, int cx, int cy, int radius, uint32_t primary, uint32_t secondary, uint32_t bg);

#endif
