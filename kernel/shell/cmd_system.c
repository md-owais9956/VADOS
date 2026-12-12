/* SYSTEM commands: identity, CPU, memory (Imperial Core Monitor), time, logs. */
#include "shell.h"
#include "blockdev.h"
#include "boot.h"
#include "cpu.h"
#include "fb.h"
#include "heap.h"
#include "interrupts.h"
#include "kprintf.h"
#include "kstring.h"
#include "log.h"
#include "pci.h"
#include "pmm.h"
#include "power.h"
#include "process.h"
#include "sched.h"
#include "selftest.h"
#include "sound.h"
#include "syscall.h"
#include "theme.h"
#include "timer.h"
#include "tty.h"
#include "version.h"
#include "vmm.h"

static void bar(struct shell *sh, uint64_t used, uint64_t total, int width)
{
    int filled = total ? (int)(used * (uint64_t)width / total) : 0;
    sh_printf(sh, "\x1b[90m[\x1b[0m\x1b[31m");
    for (int i = 0; i < width; i++)
        sh_write(sh, i < filled ? "#" : "\x1b[90m-", i < filled ? 1 : 6);
    sh_printf(sh, "\x1b[90m]\x1b[0m");
}

static int cmd_about(struct shell *sh, int argc, char **argv)
{
    sh_printf(sh, "\n\x1b[31m   /\\\x1b[0m   \x1b[97mVADOS %s \"%s\"\x1b[0m\n", VADOS_VERSION, VADOS_CODENAME);
    sh_printf(sh, "\x1b[31m  /  \\\x1b[0m  %s\n", VADOS_EDITION);
    sh_printf(sh, "\x1b[31m /_||_\\\x1b[0m An independent operating system written from scratch for x86_64.\n\n");
    sh_printf(sh, "  Kernel      monolithic, preemptive, higher-half, C + x86_64 assembly\n");
    sh_printf(sh, "  Boot        %s via %s\n", boot_loader_name(), boot_firmware_name());
    sh_printf(sh, "  Subsystems  PMM/VMM/heap, round-robin scheduler, ring-3 processes, INT 0x80 syscalls,\n");
    sh_printf(sh, "              VFS (ramfs, devfs, FAT32), PS/2, ATA, RTL8139 + TCP/IP, Imperial GUI\n");
    sh_printf(sh, "  Disclaimer  Star Wars-inspired fan project; not affiliated with Lucasfilm or Disney.\n\n");
    return 0;
}

static int cmd_version(struct shell *sh, int argc, char **argv)
{
    sh_printf(sh, "%s %s \"%s\" (%s) x86_64, built %s %s\n", VADOS_NAME, VADOS_VERSION, VADOS_CODENAME,
              VADOS_EDITION, __DATE__, __TIME__);
    return 0;
}

static int cmd_uname(struct shell *sh, int argc, char **argv)
{
    if (argc > 1 && strcmp(argv[1], "-a") == 0)
        sh_printf(sh, "%s imperial-command %s %s x86_64\n", VADOS_NAME, VADOS_VERSION, VADOS_CODENAME);
    else
        sh_printf(sh, "%s\n", VADOS_NAME);
    return 0;
}

static int cmd_cpuinfo(struct shell *sh, int argc, char **argv)
{
    const struct cpu_info *ci = cpu_get_info();
    sh_heading(sh, "IMPERIAL PROCESSOR REPORT");
    sh_printf(sh, "  Model        %s\n", ci->brand);
    sh_printf(sh, "  Vendor       %s   family %u  model %u  stepping %u\n", ci->vendor, ci->family, ci->model, ci->stepping);
    if (ci->tsc_mhz)
        sh_printf(sh, "  Clock        ~%lu MHz (TSC calibrated against the PIT)\n", ci->tsc_mhz);
    sh_printf(sh, "  Processors   %u reported by ACPI MADT; VADOS schedules on the bootstrap CPU\n",
              acpi_cpu_count() ? acpi_cpu_count() : 1);
    sh_printf(sh, "  Features     %s%s%s%s%s%s\n", ci->has_nx ? "NX " : "", ci->has_sse2 ? "SSE2 " : "",
              ci->has_apic ? "APIC " : "", ci->has_x2apic ? "x2APIC " : "", ci->has_smep ? "SMEP " : "",
              ci->has_smap ? "SMAP " : "");
    sh_printf(sh, "  Protection   NX %s, SMEP %s, SMAP %s, CR0.WP on\n", ci->has_nx ? "on" : "unavailable",
              ci->smep_enabled ? "on" : "unavailable", ci->smap_enabled ? "on" : "unavailable");
    sh_printf(sh, "  Virtualised  %s\n", ci->has_hypervisor ? "yes (hypervisor bit set)" : "no");
    return 0;
}

static int cmd_meminfo(struct shell *sh, int argc, char **argv)
{
    struct pmm_stats ps;
    struct heap_stats hs;
    pmm_get_stats(&ps);
    heap_get_stats(&hs);
    char a[32], b[32], c[32];

    sh_heading(sh, "IMPERIAL CORE MONITOR - MEMORY");
    format_size(a, sizeof(a), ps.used_pages * PAGE_SIZE);
    format_size(b, sizeof(b), ps.total_pages * PAGE_SIZE);
    format_size(c, sizeof(c), ps.free_pages * PAGE_SIZE);
    sh_printf(sh, "  Physical  ");
    bar(sh, ps.used_pages, ps.total_pages, 32);
    sh_printf(sh, " %lu%%\n", ps.total_pages ? ps.used_pages * 100 / ps.total_pages : 0);
    sh_printf(sh, "            used %s of %s, free %s (%lu frames of 4 KiB)\n", a, b, c, ps.free_pages);
    sh_printf(sh, "            allocations %lu, frees %lu, failed %lu\n", ps.alloc_calls, ps.free_calls, ps.failed_allocs);
    format_size(a, sizeof(a), hs.bytes_in_use);
    format_size(b, sizeof(b), hs.bytes_mapped);
    sh_printf(sh, "  Kernel heap  %s in use, %s mapped, %lu live objects, %lu slab pages\n", a, b,
              hs.live_objects, hs.slab_pages);
    sh_printf(sh, "               %lu allocations, %lu frees, %lu failed, integrity check: %s\n",
              hs.allocations, hs.frees, hs.failed, heap_check() == 0 ? "\x1b[32mPASS\x1b[0m" : "\x1b[91mFAIL\x1b[0m");
    format_size(a, sizeof(a), ps.reserved_bytes);
    sh_printf(sh, "  Reserved     %s (firmware, ACPI, MMIO, framebuffer, bootloader)\n", a);

    if (argc > 1 && strcmp(argv[1], "-v") == 0) {
        size_t n;
        const struct mem_region *r = pmm_regions(&n);
        sh_printf(sh, "\n  Bootloader memory map:\n");
        for (size_t i = 0; i < n; i++) {
            format_size(a, sizeof(a), r[i].length);
            sh_printf(sh, "    %016lx - %016lx  %10s  %s\n", r[i].base, r[i].base + r[i].length, a,
                      mem_type_name(r[i].type));
        }
    } else {
        sh_printf(sh, "  (meminfo -v shows the physical memory map)\n");
    }
    return 0;
}

static int cmd_uptime(struct shell *sh, int argc, char **argv)
{
    uint64_t ms = timer_ms();
    uint64_t s = ms / 1000;
    struct sched_stats st;
    sched_get_stats(&st);
    uint64_t idle_pct = st.total_ticks ? st.idle_ticks * 100 / st.total_ticks : 0;
    sh_printf(sh, "up %lu day(s) %02lu:%02lu:%02lu.%03lu, %lu tasks, CPU idle %lu%%, %lu context switches\n",
              s / 86400, (s / 3600) % 24, (s / 60) % 60, s % 60, ms % 1000, process_count(), idle_pct,
              st.context_switches);
    return 0;
}

static int cmd_date(struct shell *sh, int argc, char **argv)
{
    struct rtc_time t;
    rtc_read(&t);
    sh_printf(sh, "%04u-%02u-%02u %02u:%02u:%02u (RTC)\n", t.year, t.month, t.day, t.hour, t.minute, t.second);
    return 0;
}

static int cmd_dmesg(struct shell *sh, int argc, char **argv)
{
    static const char *const colors[] = { "\x1b[90m", "\x1b[36m", "\x1b[31m", "\x1b[33m", "\x1b[91m" };
    uint64_t count = 0, limit = UINT64_MAX;
    uint64_t v;
    if (argc > 1 && parse_u64(argv[1], &v))
        limit = v;
    uint64_t start = log_first_seq();
    uint64_t total = log_next_seq() - start;
    if (limit < total)
        start = log_next_seq() - limit;
    struct log_record r;
    for (uint64_t s = start; log_read(s, &r); s = r.seq + 1, count++)
        sh_printf(sh, "\x1b[90m[%5lu.%03lu]\x1b[0m %s%s\x1b[0m %s\n", r.ms / 1000, r.ms % 1000,
                  colors[r.level <= LOG_ERROR ? r.level : 0], log_level_tag((enum log_level)r.level), r.msg);
    return 0;
}

static int cmd_alerts(struct shell *sh, int argc, char **argv)
{
    sh_heading(sh, "IMPERIAL ALERTS");
    struct notification n;
    int count = 0;
    for (uint64_t id = 0; notify_read(id, &n); id = n.id + 1, count++)
        sh_printf(sh, "  [%5lu.%03lu] %s%-5s\x1b[0m %s: %s\n", n.ms / 1000, n.ms % 1000,
                  n.level >= LOG_ERROR ? "\x1b[91m" : n.level == LOG_WARN ? "\x1b[33m" : "\x1b[36m",
                  log_level_tag((enum log_level)n.level), n.title, n.text);
    if (!count)
        sh_printf(sh, "  No alerts. All systems nominal.\n");
    sh_printf(sh, "  Kernel log totals: %lu warnings, %lu errors\n", log_count_level(LOG_WARN),
              log_count_level(LOG_ERROR));
    return 0;
}

static int cmd_lspci(struct shell *sh, int argc, char **argv)
{
    sh_heading(sh, "PCI DEVICE INVENTORY");
    for (size_t i = 0; i < pci_count(); i++) {
        const struct pci_device *d = pci_get(i);
        sh_printf(sh, "  %02x:%02x.%x  %04x:%04x  %-28s %s\n", d->bus, d->slot, d->func, d->vendor_id,
                  d->device_id, pci_class_name(d->class_code, d->subclass), pci_vendor_name(d->vendor_id));
    }
    return 0;
}

static int cmd_lsblk(struct shell *sh, int argc, char **argv)
{
    sh_heading(sh, "STORAGE DEVICES");
    if (blockdev_count() == 0)
        sh_printf(sh, "  none detected\n");
    for (size_t i = 0; i < blockdev_count(); i++) {
        struct blockdev *b = blockdev_get(i);
        char sz[32];
        format_size(sz, sizeof(sz), b->sectors * b->sector_size);
        sh_printf(sh, "  %-6s %10s  %-28s reads %lu, writes %lu\n", b->name, sz, b->model, b->reads, b->writes);
    }
    return 0;
}

static int cmd_irqstat(struct shell *sh, int argc, char **argv)
{
    static const char *const irq_names[16] = {
        "PIT timer", "PS/2 keyboard", "cascade", "COM2", "COM1 serial", "LPT2", "floppy", "LPT1/spurious",
        "RTC", "ACPI/PCI", "PCI", "PCI", "PS/2 mouse", "FPU", "ATA primary", "ATA secondary",
    };
    sh_heading(sh, "INTERRUPT STATISTICS");
    for (uint8_t i = 0; i < 16; i++)
        if (irq_count(i))
            sh_printf(sh, "  IRQ %-2u (vector %2u)  %-14s %10lu\n", i, i + 32, irq_names[i], irq_count(i));
    sh_printf(sh, "  CPU exceptions handled: %lu   system calls: %lu\n", exception_count(), syscall_count());
    if (argc > 1 && strcmp(argv[1], "-s") == 0)
        for (uint32_t n = 0; n < SYS_COUNT; n++)
            if (syscall_invocations(n))
                sh_printf(sh, "    syscall %-9s %lu\n", syscall_name(n), syscall_invocations(n));
    return 0;
}

static int cmd_theme(struct shell *sh, int argc, char **argv)
{
    if (argc < 2) {
        sh_printf(sh, "Current theme: %s. Usage: theme imperial|vader\n", theme_get()->name);
        return 0;
    }
    if (strcmp(argv[1], "vader") == 0)
        theme_set_vader(true);
    else if (strcmp(argv[1], "imperial") == 0)
        theme_set_vader(false);
    else
        return sh_error(sh, "theme", argv[1], -EINVAL);
    if (sh->tty == console_tty())
        console_redraw();
    sh_printf(sh, "Theme set to %s.\n", theme_get()->name);
    return 0;
}

static int cmd_beep(struct shell *sh, int argc, char **argv)
{
    uint64_t freq = 880, ms = 150;
    if (argc > 1 && strcmp(argv[1], "march") == 0) {
        if (!sound_enabled())
            sh_printf(sh, "Sound effects are disabled (System Configuration); playing a tone instead.\n");
        sound_play(SOUND_STARTUP);
        if (!sound_enabled())
            pcspk_tone(440, 200);
        return 0;
    }
    if (argc > 1 && !parse_u64(argv[1], &freq))
        return sh_error(sh, "beep", argv[1], -EINVAL);
    if (argc > 2 && !parse_u64(argv[2], &ms))
        return sh_error(sh, "beep", argv[2], -EINVAL);
    pcspk_tone((uint32_t)freq, (uint32_t)MIN(ms, 5000ULL));
    sh_printf(sh, "PC speaker: %lu Hz for %lu ms\n", freq, ms);
    return 0;
}

static int cmd_selftest(struct shell *sh, int argc, char **argv)
{
    int failures = selftest_run(sh->tty, argc > 1 && strcmp(argv[1], "-v") == 0);
    return failures ? 1 : 0;
}

static int cmd_fbinfo(struct shell *sh, int argc, char **argv)
{
    const struct fb_info *fi = fb_get_info();
    sh_printf(sh, "Framebuffer: %ux%u, %u bpp, pitch %u bytes, phys %p, layout %s\n", fi->width, fi->height,
              fi->bpp, fi->pitch, (void *)fi->phys, fi->native_rgb ? "XRGB8888" : "converted");
    return 0;
}

const struct shell_cmd shell_cmds_system[] = {
    { "about",    "SYSTEM", "about",            "VADOS identity and architecture summary", cmd_about },
    { "version",  "SYSTEM", "version",          "kernel version and build", cmd_version },
    { "uname",    "SYSTEM", "uname [-a]",       "system name", cmd_uname },
    { "cpuinfo",  "SYSTEM", "cpuinfo",          "processor identification and protection features", cmd_cpuinfo },
    { "meminfo",  "SYSTEM", "meminfo [-v]",     "Imperial Core Monitor: memory statistics", cmd_meminfo },
    { "uptime",   "SYSTEM", "uptime",           "time since boot and scheduler load", cmd_uptime },
    { "date",     "SYSTEM", "date",             "real-time clock", cmd_date },
    { "dmesg",    "SYSTEM", "dmesg [n]",        "kernel log (last n records)", cmd_dmesg },
    { "alerts",   "SYSTEM", "alerts",           "Imperial Alerts notifications", cmd_alerts },
    { "lspci",    "SYSTEM", "lspci",            "PCI devices", cmd_lspci },
    { "lsblk",    "SYSTEM", "lsblk",            "storage devices", cmd_lsblk },
    { "irqstat",  "SYSTEM", "irqstat [-s]",     "interrupt and system call counters", cmd_irqstat },
    { "fbinfo",   "SYSTEM", "fbinfo",           "framebuffer mode", cmd_fbinfo },
    { "theme",    "SYSTEM", "theme imperial|vader", "switch the colour theme (Vader Mode)", cmd_theme },
    { "beep",     "SYSTEM", "beep [hz] [ms] | beep march", "PC speaker tone / startup signature", cmd_beep },
    { "selftest", "SYSTEM", "selftest [-v]",    "run the in-kernel diagnostic test suite", cmd_selftest },
    { NULL, NULL, NULL, NULL, NULL },
};
