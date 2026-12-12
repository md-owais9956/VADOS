#ifndef VADOS_SELFTEST_H
#define VADOS_SELFTEST_H

#include "types.h"

struct tty;

/* Run the in-kernel diagnostic suite, printing to `out` (and the serial log).
 * Returns the number of failed checks. */
int selftest_run(struct tty *out, bool verbose);
/* Boot-time mode (cmdline "selftest"): run, report, exit QEMU via isa-debug-exit. */
void selftest_start_boot(void);

#endif
