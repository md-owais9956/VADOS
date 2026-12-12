/* Linear framebuffer driver (provided by Limine via VBE/GOP). */
#include "fb.h"
#include "kstring.h"
#include "vmm.h"

static struct fb_info info;
static struct canvas screen;
static uint8_t *fb_base;
static bool ready;

bool fb_init(void *address, uint32_t width, uint32_t height, uint32_t pitch, uint16_t bpp,
             uint8_t rs, uint8_t gs, uint8_t bs)
{
    if (!address || bpp != 32 || width == 0 || height == 0)
        return false;
    fb_base = address;
    info.phys = (uint64_t)address - hhdm_offset();
    info.width = width;
    info.height = height;
    info.pitch = pitch;
    info.bpp = bpp;
    info.red_shift = rs;
    info.green_shift = gs;
    info.blue_shift = bs;
    info.native_rgb = (rs == 16 && gs == 8 && bs == 0);
    canvas_init(&screen, (uint32_t *)address, (int)width, (int)height, (int)(pitch / 4));
    ready = true;
    return true;
}

bool fb_ready(void) { return ready; }
const struct fb_info *fb_get_info(void) { return &info; }
struct canvas *fb_screen(void) { return &screen; }

static inline uint32_t to_native(uint32_t rgb)
{
    uint32_t r = (rgb >> 16) & 0xFF, g = (rgb >> 8) & 0xFF, b = rgb & 0xFF;
    return (r << info.red_shift) | (g << info.green_shift) | (b << info.blue_shift);
}

void fb_present(const struct canvas *src, int x, int y, int w, int h)
{
    if (!ready)
        return;
    if (x < 0) { w += x; x = 0; }
    if (y < 0) { h += y; y = 0; }
    if (x + w > (int)info.width) w = (int)info.width - x;
    if (y + h > (int)info.height) h = (int)info.height - y;
    if (x + w > src->w) w = src->w - x;
    if (y + h > src->h) h = src->h - y;
    if (w <= 0 || h <= 0)
        return;

    for (int row = y; row < y + h; row++) {
        uint32_t *dst = (uint32_t *)(fb_base + (uint64_t)row * info.pitch) + x;
        const uint32_t *s = src->px + (uint64_t)row * src->stride + x;
        if (info.native_rgb) {
            memcpy(dst, s, (size_t)w * 4);
        } else {
            for (int i = 0; i < w; i++)
                dst[i] = to_native(s[i]);
        }
    }
}
