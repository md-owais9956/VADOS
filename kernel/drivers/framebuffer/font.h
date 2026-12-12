#ifndef VADOS_FONT_H
#define VADOS_FONT_H

#include <stdint.h>

/* Monospaced bitmap font. Rows are MSB-first, `bytes_per_row` bytes each. */
struct font {
    uint32_t width;
    uint32_t height;
    uint32_t bytes_per_row;
    uint32_t first;     /* first code point present */
    uint32_t last;      /* last code point present  */
    const uint8_t *bits;
};

extern const struct font font_term16;      /* 8x16  regular  */
extern const struct font font_term16b;     /* 8x16  bold     */
extern const struct font font_term32b;     /* 16x32 bold     */

static inline const uint8_t *font_glyph(const struct font *f, uint32_t c)
{
    if (c < f->first || c > f->last)
        c = '?';
    return f->bits + (c - f->first) * f->height * f->bytes_per_row;
}

#endif
