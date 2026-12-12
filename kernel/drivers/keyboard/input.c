/* Input router: forwards device events to whoever currently owns input. */
#include "input.h"

static key_sink_t key_sink;
static mouse_sink_t mouse_sink;
static uint64_t keys_seen, mouse_seen;

void input_set_key_sink(key_sink_t sink) { key_sink = sink; }
void input_set_mouse_sink(mouse_sink_t sink) { mouse_sink = sink; }
uint64_t input_key_count(void) { return keys_seen; }
uint64_t input_mouse_count(void) { return mouse_seen; }

void input_key(const struct key_event *ev)
{
    keys_seen++;
    if (key_sink)
        key_sink(ev);
}

void input_mouse(const struct mouse_event *ev)
{
    mouse_seen++;
    if (mouse_sink)
        mouse_sink(ev);
}
