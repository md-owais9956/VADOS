/*
 * DROID CONTROL - managed kernel services.
 *
 * A droid is a named, restartable kernel thread with a status line. The
 * service manager starts and stops them (cooperatively, via the kill flag),
 * and counts their work so the GUI and shell can display real activity.
 */
#ifndef VADOS_DROIDS_H
#define VADOS_DROIDS_H

#include "types.h"

struct droid_info {
    const char *name;
    const char *role;
    bool running;
    int pid;
    uint64_t work_units;
    uint64_t started_ms;
    char status[64];
};

size_t droid_count(void);
bool droid_get(size_t index, struct droid_info *out);
int droid_start(const char *name);
int droid_stop(const char *name);
void droids_autostart(void);

#endif
