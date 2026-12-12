/* Droid services: small kernel workers managed by DROID CONTROL. */
#include "droids.h"
#include "heap.h"
#include "kprintf.h"
#include "kstring.h"
#include "log.h"
#include "pmm.h"
#include "process.h"
#include "sched.h"
#include "timer.h"
#include "vfs.h"

struct droid {
    const char *name;
    const char *role;
    int (*fn)(void *self);
    struct process *proc;
    volatile bool running;
    uint64_t work;
    uint64_t started_ms;
    char status[64];
};

static int probe_droid(void *arg);
static int astromech_droid(void *arg);
static int sentry_droid(void *arg);
static int courier_droid(void *arg);

static struct droid droids[] = {
    { "probe",     "system health probe: memory & heap integrity", probe_droid, NULL, false, 0, 0, "" },
    { "astromech", "compute worker: prime number search (CPU load)", astromech_droid, NULL, false, 0, 0, "" },
    { "sentry",    "watchdog: scheduler liveness heartbeat", sentry_droid, NULL, false, 0, 0, "" },
    { "courier",   "archivist: appends status reports to /tmp/courier.log", courier_droid, NULL, false, 0, 0, "" },
};

size_t droid_count(void) { return ARRAY_SIZE(droids); }

bool droid_get(size_t i, struct droid_info *out)
{
    if (i >= ARRAY_SIZE(droids))
        return false;
    struct droid *d = &droids[i];
    out->name = d->name;
    out->role = d->role;
    out->running = d->running;
    out->pid = d->running && d->proc ? d->proc->pid : 0;
    out->work_units = d->work;
    out->started_ms = d->started_ms;
    strlcpy(out->status, d->running ? d->status : "offline", sizeof(out->status));
    return true;
}

static struct droid *find(const char *name)
{
    for (size_t i = 0; i < ARRAY_SIZE(droids); i++)
        if (strcmp(droids[i].name, name) == 0)
            return &droids[i];
    return NULL;
}

static int droid_entry(void *arg)
{
    struct droid *d = arg;
    int r = d->fn(d);
    d->running = false;
    d->proc = NULL;
    klog_info("DROID: %s-droid powered down", d->name);
    return r;
}

int droid_start(const char *name)
{
    struct droid *d = find(name);
    if (!d)
        return -ENOENT;
    if (d->running)
        return -EBUSY;
    char pname[32];
    snprintf(pname, sizeof(pname), "%s-droid", d->name);
    d->running = true;
    d->work = 0;
    d->started_ms = timer_ms();
    strlcpy(d->status, "activating", sizeof(d->status));
    d->proc = process_create_kernel(pname, droid_entry, d, PROC_FLAG_KILLABLE);
    if (!d->proc) {
        d->running = false;
        return -ENOMEM;
    }
    klog_info("DROID: %s-droid activated (pid %d)", d->name, d->proc->pid);
    return d->proc->pid;
}

int droid_stop(const char *name)
{
    struct droid *d = find(name);
    if (!d)
        return -ENOENT;
    if (!d->running || !d->proc)
        return -ESRCH;
    return process_kill(d->proc->pid);
}

void droids_autostart(void)
{
    droid_start("probe");
    droid_start("sentry");
}

/* ---- droid behaviours ------------------------------------------------- */

static int probe_droid(void *arg)
{
    struct droid *d = arg;
    bool warned = false;
    while (!process_should_exit()) {
        struct pmm_stats ps;
        pmm_get_stats(&ps);
        int heap_problems = heap_check();
        uint64_t free_pct = ps.total_pages ? ps.free_pages * 100 / ps.total_pages : 0;
        snprintf(d->status, sizeof(d->status), "RAM free %lu%%, heap %s", free_pct,
                 heap_problems ? "CORRUPT" : "intact");
        if (heap_problems)
            notify_post(LOG_ERROR, "HEAP INTEGRITY", "probe-droid found %d corrupted slab(s)", heap_problems);
        if (free_pct < 10 && !warned) {
            notify_post(LOG_WARN, "LOW MEMORY", "only %lu%% of physical memory is free", free_pct);
            warned = true;
        } else if (free_pct >= 15) {
            warned = false;
        }
        d->work++;
        sched_sleep_ms(1000);
    }
    return 0;
}

static int astromech_droid(void *arg)
{
    struct droid *d = arg;
    uint64_t candidate = 3, found = 1, largest = 2;
    while (!process_should_exit()) {
        /* deliberately CPU-bound: preemption keeps the system responsive */
        bool prime = true;
        for (uint64_t k = 3; k * k <= candidate; k += 2)
            if (candidate % k == 0) {
                prime = false;
                break;
            }
        if (prime) {
            found++;
            largest = candidate;
        }
        candidate += 2;
        d->work++;
        if ((d->work & 0x3FF) == 0)
            snprintf(d->status, sizeof(d->status), "%lu primes found, largest %lu", found, largest);
    }
    return 0;
}

static int sentry_droid(void *arg)
{
    struct droid *d = arg;
    uint64_t last = timer_ms();
    while (!process_should_exit()) {
        sched_sleep_ms(500);
        uint64_t now = timer_ms();
        uint64_t late = now - last > 500 ? now - last - 500 : 0;
        last = now;
        d->work++;
        snprintf(d->status, sizeof(d->status), "heartbeat %lu, wake-up latency %lu ms", d->work, late);
        if (late > 2000)
            notify_post(LOG_WARN, "SCHEDULER LATENCY", "sentry woke %lu ms late", late);
    }
    return 0;
}

static int courier_droid(void *arg)
{
    struct droid *d = arg;
    while (!process_should_exit()) {
        char line[96];
        struct pmm_stats ps;
        pmm_get_stats(&ps);
        int n = snprintf(line, sizeof(line), "[%lu ms] courier report #%lu: %lu tasks, %lu KiB free\n",
                         timer_ms(), d->work + 1, process_count(), ps.free_pages * 4);
        int r = vfs_write_file("/tmp/courier.log", "/", line, (size_t)n, true);
        d->work++;
        snprintf(d->status, sizeof(d->status), r == 0 ? "%lu reports filed" : "write failed (%lu)", d->work);
        sched_sleep_ms(2000);
    }
    return 0;
}
