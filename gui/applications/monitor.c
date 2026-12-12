/* IMPERIAL CORE MONITOR: live CPU, memory, scheduler and device telemetry. */
#include "../core/gui_internal.h"
#include "blockdev.h"
#include "cpu.h"
#include "heap.h"
#include "interrupts.h"
#include "kprintf.h"
#include "kstring.h"
#include "net.h"
#include "pmm.h"
#include "power.h"
#include "process.h"
#include "sched.h"
#include "timer.h"

struct monitor { uint64_t last; };

static void mon_paint(struct window *w, struct canvas *c)
{
    const struct theme *th = theme_get();
    const struct gui_metrics *m = gui_metrics();
    ui_clear(c);
    char buf[128], a[16], b[16];
    int half = (c->w - 30) / 2;
    int lx = 10, rx = 20 + half;

    /* CPU */
    ui_panel(c, lx, 10, half, 170, "CPU LOAD");
    snprintf(buf, sizeof(buf), "%d%%", m->cpu_now);
    gfx_text(c, lx + 12, 40, buf, ui_big, m->cpu_now > 85 ? th->critical : th->red);
    const struct cpu_info *ci = cpu_get_info();
    ui_text_clipped(c, lx + 96, 40, half - 106, ci->brand, ui_font, th->text2);
    snprintf(buf, sizeof(buf), "%u CPU(s) in MADT  |  TSC %lu MHz", acpi_cpu_count(), ci->tsc_mhz);
    ui_text_clipped(c, lx + 96, 58, half - 106, buf, ui_font, th->steel);
    ui_graph(c, lx + 10, 80, half - 20, 90, m->cpu, GUI_HIST, th->red);

    /* memory */
    struct pmm_stats ps;
    pmm_get_stats(&ps);
    struct heap_stats hs;
    heap_get_stats(&hs);
    ui_panel(c, rx, 10, half, 170, "MEMORY");
    format_size(a, sizeof(a), ps.used_pages * PAGE_SIZE);
    format_size(b, sizeof(b), ps.total_pages * PAGE_SIZE);
    snprintf(buf, sizeof(buf), "%s / %s", a, b);
    gfx_text(c, rx + 12, 34, buf, ui_bold, th->text);
    ui_bar(c, rx + 12, 54, half - 24, 12, ps.used_pages, ps.total_pages, th->steel);
    format_size(a, sizeof(a), hs.bytes_in_use);
    format_size(b, sizeof(b), hs.bytes_mapped);
    snprintf(buf, sizeof(buf), "Kernel heap %s used of %s mapped, %lu objects", a, b, hs.live_objects);
    ui_text_clipped(c, rx + 12, 70, half - 24, buf, ui_font, th->text2);
    ui_graph(c, rx + 10, 90, half - 20, 80, m->mem, GUI_HIST, th->steel);

    /* scheduler */
    struct sched_stats st;
    sched_get_stats(&st);
    ui_panel(c, lx, 190, half, 150, "SCHEDULER");
    uint64_t up = timer_ms() / 1000;
    snprintf(buf, sizeof(buf), "%lud %02lu:%02lu:%02lu", up / 86400, up / 3600 % 24, up / 60 % 60, up % 60);
    ui_kv(c, lx + 12, 220, 150, "Uptime", buf);
    snprintf(buf, sizeof(buf), "%lu (%lu runnable)", process_count(), st.runnable);
    ui_kv(c, lx + 12, 240, 150, "Tasks", buf);
    snprintf(buf, sizeof(buf), "%lu /s", m->ctx_per_sec);
    ui_kv(c, lx + 12, 260, 150, "Context switches", buf);
    snprintf(buf, sizeof(buf), "%lu total", st.preemptions);
    ui_kv(c, lx + 12, 280, 150, "Preemptions", buf);
    snprintf(buf, sizeof(buf), "%lu /s  (%lu total)", m->sys_per_sec, syscall_count());
    ui_kv(c, lx + 12, 300, 150, "System calls", buf);
    snprintf(buf, sizeof(buf), "%lu /s  (exceptions %lu)", m->irq_per_sec, exception_count());
    ui_kv(c, lx + 12, 320, 150, "Interrupts", buf);

    /* devices */
    ui_panel(c, rx, 190, half, 150, "DEVICES");
    int y = 220;
    for (size_t i = 0; i < blockdev_count() && i < 2; i++, y += 20) {
        struct blockdev *d = blockdev_get(i);
        snprintf(buf, sizeof(buf), "%s  %lu MiB  R %lu  W %lu sectors", d->name, d->sectors * d->sector_size >> 20, d->reads, d->writes);
        ui_text_clipped(c, rx + 12, y, half - 24, buf, ui_font, th->text2);
    }
    if (blockdev_count() == 0) {
        gfx_text(c, rx + 12, y, "No storage devices", ui_font, th->steel);
        y += 20;
    }
    struct netif *nif = net_default();
    if (nif)
        snprintf(buf, sizeof(buf), "%s  RX %lu  TX %lu packets", nif->name, nif->rx_packets, nif->tx_packets);
    else
        strlcpy(buf, "No network adapter", sizeof(buf));
    ui_text_clipped(c, rx + 12, y, half - 24, buf, ui_font, th->text2);
    snprintf(buf, sizeof(buf), "Keyboard %lu  Mouse %lu  Timer %lu IRQs", irq_count(1), irq_count(12), irq_count(0));
    ui_text_clipped(c, rx + 12, y + 20, half - 24, buf, ui_font, th->text2);
    ui_graph32(c, rx + 10, y + 42, half - 20, 336 - (y + 42), m->net_rx, GUI_HIST, th->amber);

    gfx_text(c, 12, c->h - 22, "Sampled once per second from the scheduler, PMM, heap and device counters.", ui_font, th->steel);
}

static void mon_tick(struct window *w, uint64_t now)
{
    struct monitor *m = w->state;
    if (now - m->last >= 1000) {
        m->last = now;
        wm_invalidate(w);
    }
}

static void mon_destroy(struct window *w) { kfree(w->state); }

static struct window *mon_open(const char *arg)
{
    UNUSED(arg);
    struct monitor *m = kzalloc(sizeof(*m));
    struct window *w = m ? wm_create(&app_monitor, "IMPERIAL CORE MONITOR", 780, 380) : NULL;
    if (!w) {
        kfree(m);
        return NULL;
    }
    w->state = m;
    w->paint = mon_paint;
    w->tick = mon_tick;
    w->destroy = mon_destroy;
    return w;
}

const struct app_def app_monitor = {
    "Core Monitor", "CPU, memory, scheduler and device telemetry", ICON_MONITOR, true, mon_open, "Core Monitor",
};
