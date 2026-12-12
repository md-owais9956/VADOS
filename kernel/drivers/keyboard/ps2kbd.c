/*
 * PS/2 keyboard driver (i8042 controller, IRQ 1).
 *
 * The controller translates the keyboard's output to scan code set 1, which
 * this driver decodes, including 0xE0-prefixed extended keys. Modifier state
 * is tracked here and attached to every event.
 */
#include "input.h"
#include "cpu.h"
#include "interrupts.h"
#include "log.h"

#define PS2_DATA   0x60
#define PS2_STATUS 0x64
#define PS2_CMD    0x64

static const char normal_map[128] = {
    0, 27, '1', '2', '3', '4', '5', '6', '7', '8', '9', '0', '-', '=', '\b',
    '\t', 'q', 'w', 'e', 'r', 't', 'y', 'u', 'i', 'o', 'p', '[', ']', '\n',
    0, 'a', 's', 'd', 'f', 'g', 'h', 'j', 'k', 'l', ';', '\'', '`',
    0, '\\', 'z', 'x', 'c', 'v', 'b', 'n', 'm', ',', '.', '/', 0,
    '*', 0, ' ',
};

static const char shift_map[128] = {
    0, 27, '!', '@', '#', '$', '%', '^', '&', '*', '(', ')', '_', '+', '\b',
    '\t', 'Q', 'W', 'E', 'R', 'T', 'Y', 'U', 'I', 'O', 'P', '{', '}', '\n',
    0, 'A', 'S', 'D', 'F', 'G', 'H', 'J', 'K', 'L', ':', '"', '~',
    0, '|', 'Z', 'X', 'C', 'V', 'B', 'N', 'M', '<', '>', '?', 0,
    '*', 0, ' ',
};

static uint8_t mods;
static bool extended;

static uint16_t translate(uint8_t code, bool ext)
{
    if (ext) {
        switch (code) {
        case 0x48: return KEY_UP;
        case 0x50: return KEY_DOWN;
        case 0x4B: return KEY_LEFT;
        case 0x4D: return KEY_RIGHT;
        case 0x47: return KEY_HOME;
        case 0x4F: return KEY_END;
        case 0x49: return KEY_PGUP;
        case 0x51: return KEY_PGDN;
        case 0x52: return KEY_INSERT;
        case 0x53: return KEY_DELETE;
        case 0x1C: return KEY_ENTER;
        case 0x35: return '/';
        case 0x1D: return KEY_LCTRL;
        case 0x38: return KEY_LALT;
        case 0x5B: case 0x5C: return KEY_SUPER;
        default: return KEY_NONE;
        }
    }
    switch (code) {
    case 0x2A: return KEY_LSHIFT;
    case 0x36: return KEY_RSHIFT;
    case 0x1D: return KEY_LCTRL;
    case 0x38: return KEY_LALT;
    case 0x3A: return KEY_CAPSLOCK;
    case 0x3B: case 0x3C: case 0x3D: case 0x3E: case 0x3F:
    case 0x40: case 0x41: case 0x42: case 0x43: case 0x44:
        return (uint16_t)(KEY_F1 + (code - 0x3B));
    case 0x57: return KEY_F11;
    case 0x58: return KEY_F12;
    default:
        break;
    }
    if (code >= 128)
        return KEY_NONE;
    char c = normal_map[code];
    if (!c)
        return KEY_NONE;
    bool shift = mods & MOD_SHIFT;
    if (c >= 'a' && c <= 'z' && (mods & MOD_CAPS))
        shift = !shift;
    return (uint16_t)(uint8_t)(shift ? shift_map[code] : c);
}

static void keyboard_irq(struct interrupt_frame *f)
{
    UNUSED(f);
    uint8_t status = inb(PS2_STATUS);
    if (!(status & 0x01) || (status & 0x20))
        return; /* nothing pending, or the byte belongs to the mouse (IRQ 12) */
    uint8_t sc = inb(PS2_DATA);
    if (sc == 0xE0) {
        extended = true;
        return;
    }
    bool released = sc & 0x80;
    uint8_t code = sc & 0x7F;
    uint16_t key = translate(code, extended);
    extended = false;

    switch (key) {
    case KEY_LSHIFT:
    case KEY_RSHIFT:
        mods = released ? (mods & ~MOD_SHIFT) : (mods | MOD_SHIFT);
        return;
    case KEY_LCTRL:
        mods = released ? (mods & ~MOD_CTRL) : (mods | MOD_CTRL);
        return;
    case KEY_LALT:
        mods = released ? (mods & ~MOD_ALT) : (mods | MOD_ALT);
        return;
    case KEY_CAPSLOCK:
        if (!released)
            mods ^= MOD_CAPS;
        return;
    case KEY_NONE:
        return;
    default:
        break;
    }
    struct key_event ev = { key, mods, !released };
    input_key(&ev);
}

static void ps2_wait_write(void)
{
    for (int i = 0; i < 100000 && (inb(PS2_STATUS) & 0x02); i++)
        cpu_pause();
}

void keyboard_init(void)
{
    /* drain stale bytes */
    for (int i = 0; i < 32 && (inb(PS2_STATUS) & 0x01); i++)
        inb(PS2_DATA);
    /* make sure the first port and its interrupt are enabled, translation on */
    ps2_wait_write();
    outb(PS2_CMD, 0x20);
    for (int i = 0; i < 100000 && !(inb(PS2_STATUS) & 0x01); i++)
        cpu_pause();
    uint8_t cfg = inb(PS2_DATA);
    cfg |= 0x01 | 0x40;     /* IRQ1 enable, scan code translation */
    cfg &= (uint8_t)~0x10;  /* first port clock enabled */
    ps2_wait_write();
    outb(PS2_CMD, 0x60);
    ps2_wait_write();
    outb(PS2_DATA, cfg);
    ps2_wait_write();
    outb(PS2_CMD, 0xAE);    /* enable first port */

    irq_register(IRQ_KEYBOARD, keyboard_irq);
    klog_ok("KEYBOARD: PS/2 keyboard online (scan code set 1, IRQ 1)");
}
