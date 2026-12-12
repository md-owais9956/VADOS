#ifndef VADOS_THEME_H
#define VADOS_THEME_H

#include "types.h"

/* The VADOS palette. All UI code takes colours from the active theme so that
 * Vader Mode can switch the whole system at once. */
struct theme {
    const char *name;
    uint32_t bg;            /* #090B10 */
    uint32_t bg2;           /* #151923 */
    uint32_t panel;         /* #1C222D */
    uint32_t red;           /* #E32636 imperial red */
    uint32_t dark_red;      /* #841B27 */
    uint32_t steel;         /* #8C929E */
    uint32_t text;          /* #E8E8E8 */
    uint32_t text2;         /* #A1A8B3 */
    uint32_t amber;         /* #FFB000 */
    uint32_t critical;      /* #FF3030 */
    uint32_t success;       /* muted green used only for health indicators */
    uint32_t grid;          /* subtle tactical grid lines */
    uint32_t term_palette[16];
    bool animations;
    bool vader;
};

#define COLOR_BG        0x090B10
#define COLOR_BG2       0x151923
#define COLOR_PANEL     0x1C222D
#define COLOR_RED       0xE32636
#define COLOR_DARK_RED  0x841B27
#define COLOR_STEEL     0x8C929E
#define COLOR_TEXT      0xE8E8E8
#define COLOR_TEXT2     0xA1A8B3
#define COLOR_AMBER     0xFFB000
#define COLOR_CRITICAL  0xFF3030

const struct theme *theme_get(void);
void theme_set_vader(bool on);
bool theme_is_vader(void);
void theme_set_animations(bool on);

#endif
