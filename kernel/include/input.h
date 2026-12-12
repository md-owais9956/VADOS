/* Unified input events from the keyboard, mouse and serial console. */
#ifndef VADOS_INPUT_H
#define VADOS_INPUT_H

#include "types.h"

/* Key codes: printable ASCII is passed through; specials start at 0x100. */
enum {
    KEY_NONE = 0,
    KEY_BACKSPACE = '\b',
    KEY_TAB = '\t',
    KEY_ENTER = '\n',
    KEY_ESC = 0x1B,
    KEY_UP = 0x100, KEY_DOWN, KEY_LEFT, KEY_RIGHT,
    KEY_HOME, KEY_END, KEY_PGUP, KEY_PGDN, KEY_INSERT, KEY_DELETE,
    KEY_F1, KEY_F2, KEY_F3, KEY_F4, KEY_F5, KEY_F6,
    KEY_F7, KEY_F8, KEY_F9, KEY_F10, KEY_F11, KEY_F12,
    KEY_LSHIFT, KEY_RSHIFT, KEY_LCTRL, KEY_LALT, KEY_CAPSLOCK, KEY_SUPER,
};

#define MOD_SHIFT 0x01
#define MOD_CTRL  0x02
#define MOD_ALT   0x04
#define MOD_CAPS  0x08

struct key_event {
    uint16_t key;
    uint8_t mods;
    bool pressed;
};

#define MOUSE_LEFT   0x01
#define MOUSE_RIGHT  0x02
#define MOUSE_MIDDLE 0x04

struct mouse_event {
    int dx, dy;          /* screen-space: +x right, +y down */
    int wheel;
    uint8_t buttons;
};

void keyboard_init(void);
bool mouse_init(void);
bool mouse_present(void);

/* Routing: the console tty by default, the GUI when it is running. */
typedef void (*key_sink_t)(const struct key_event *ev);
typedef void (*mouse_sink_t)(const struct mouse_event *ev);
void input_set_key_sink(key_sink_t sink);
void input_set_mouse_sink(mouse_sink_t sink);
void input_key(const struct key_event *ev);
void input_mouse(const struct mouse_event *ev);
uint64_t input_key_count(void);
uint64_t input_mouse_count(void);

/* Mouse tuning (System Configuration) */
void mouse_set_speed(int percent);
int mouse_get_speed(void);

#endif
