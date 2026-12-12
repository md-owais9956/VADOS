/* IMPERIAL COMMAND CENTER - the native framebuffer desktop. */
#ifndef VADOS_GUI_H
#define VADOS_GUI_H

#include "types.h"

/* Start the desktop (takes over the framebuffer from the text console).
 * Returns 0, -EBUSY if already running, or -ENODEV without a framebuffer. */
int gui_start(void);
bool gui_running(void);
/* Human-readable window list (shell: gui windows). */
int gui_describe(char *buf, size_t size);

#endif
