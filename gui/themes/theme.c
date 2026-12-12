/* Imperial (default) and Vader Mode colour themes. */
#include "theme.h"

static struct theme imperial = {
    .name = "IMPERIAL COMMAND",
    .bg = COLOR_BG, .bg2 = COLOR_BG2, .panel = COLOR_PANEL,
    .red = COLOR_RED, .dark_red = COLOR_DARK_RED, .steel = COLOR_STEEL,
    .text = COLOR_TEXT, .text2 = COLOR_TEXT2, .amber = COLOR_AMBER,
    .critical = COLOR_CRITICAL, .success = 0x4FBF85, .grid = 0x121620,
    .term_palette = {
        COLOR_BG, COLOR_RED, 0x4FBF85, COLOR_AMBER, COLOR_STEEL, COLOR_DARK_RED, COLOR_TEXT2, COLOR_TEXT,
        0x5A606B, COLOR_CRITICAL, 0x7FE0A8, 0xFFD060, 0xB8BEC8, 0xC0303F, 0xC8CED8, 0xFFFFFF,
    },
    .animations = true,
    .vader = false,
};

/* Vader Mode: deeper blacks, red-only accents, reduced decoration. */
static struct theme vader = {
    .name = "VADER MODE",
    .bg = 0x000000, .bg2 = 0x07080B, .panel = 0x0D0F14,
    .red = 0xFF1A2E, .dark_red = 0x6A0F18, .steel = 0x6C717B,
    .text = 0xF2F2F2, .text2 = 0x9298A2, .amber = COLOR_AMBER,
    .critical = COLOR_CRITICAL, .success = 0xC8CED8, .grid = 0x000000,
    .term_palette = {
        0x000000, 0xFF1A2E, 0xD0D4DA, COLOR_AMBER, 0x6C717B, 0x6A0F18, 0x9298A2, 0xF2F2F2,
        0x41454D, COLOR_CRITICAL, 0xFFFFFF, 0xFFD060, 0xA0A6B0, 0xB01020, 0xC8CED8, 0xFFFFFF,
    },
    .animations = false,
    .vader = true,
};

static struct theme *active = &imperial;

const struct theme *theme_get(void) { return active; }
bool theme_is_vader(void) { return active->vader; }

void theme_set_vader(bool on)
{
    active = on ? &vader : &imperial;
}

void theme_set_animations(bool on)
{
    imperial.animations = on;
    vader.animations = false; /* Vader Mode always reduces visual distractions */
}
