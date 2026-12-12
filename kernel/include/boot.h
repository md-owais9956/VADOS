#ifndef VADOS_BOOT_H
#define VADOS_BOOT_H

#include "types.h"

/* Kernel command line from limine.conf (e.g. "gui selftest quiet vader"). */
const char *boot_cmdline(void);
bool cmdline_has(const char *option);
const char *boot_loader_name(void);
const char *boot_firmware_name(void);

#endif
