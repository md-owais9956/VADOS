/* CPU identification and feature enablement (NX, write-protect, SMEP, SMAP). */
#include "cpu.h"
#include "kstring.h"
#include "log.h"
#include "timer.h"

static struct cpu_info info;

static void copy_regs(char *dst, uint32_t a, uint32_t b, uint32_t c, uint32_t d)
{
    memcpy(dst + 0, &a, 4);
    memcpy(dst + 4, &b, 4);
    memcpy(dst + 8, &c, 4);
    memcpy(dst + 12, &d, 4);
}

void cpu_init(void)
{
    uint32_t a, b, c, d;

    cpuid(0, 0, &a, &b, &c, &d);
    info.max_leaf = a;
    memcpy(info.vendor + 0, &b, 4);
    memcpy(info.vendor + 4, &d, 4);
    memcpy(info.vendor + 8, &c, 4);
    info.vendor[12] = 0;

    cpuid(1, 0, &a, &b, &c, &d);
    info.stepping = a & 0xF;
    info.model = (a >> 4) & 0xF;
    info.family = (a >> 8) & 0xF;
    if (info.family == 0xF)
        info.family += (a >> 20) & 0xFF;
    if (info.family == 0x6 || info.family >= 0xF)
        info.model |= ((a >> 16) & 0xF) << 4;
    info.logical_cpus = (b >> 16) & 0xFF;
    info.has_sse2 = d & (1u << 26);
    info.has_apic = d & (1u << 9);
    info.has_tsc = d & (1u << 4);
    info.has_x2apic = c & (1u << 21);
    info.has_hypervisor = c & (1u << 31);

    if (info.max_leaf >= 7) {
        cpuid(7, 0, &a, &b, &c, &d);
        info.has_smep = b & (1u << 7);
        info.has_smap = b & (1u << 20);
    }

    cpuid(0x80000000, 0, &a, &b, &c, &d);
    uint32_t max_ext = a;
    if (max_ext >= 0x80000001) {
        cpuid(0x80000001, 0, &a, &b, &c, &d);
        info.has_nx = d & (1u << 20);
    }
    if (max_ext >= 0x80000004) {
        for (uint32_t i = 0; i < 3; i++) {
            cpuid(0x80000002 + i, 0, &a, &b, &c, &d);
            copy_regs(info.brand + i * 16, a, b, c, d);
        }
        info.brand[48] = 0;
    } else {
        strlcpy(info.brand, "Unknown x86_64 processor", sizeof(info.brand));
    }
    /* Trim leading spaces some vendors pad the brand string with. */
    char *p = info.brand;
    while (*p == ' ')
        p++;
    memmove(info.brand, p, strlen(p) + 1);

    /* No-execute pages: required for W^X mappings of kernel data and user stacks. */
    if (info.has_nx)
        wrmsr(MSR_EFER, rdmsr(MSR_EFER) | EFER_NXE);
    /* Make read-only pages read-only for ring 0 as well. */
    write_cr0(read_cr0() | CR0_WP);
    /* SMEP: ring 0 can never execute user pages. */
    if (info.has_smep) {
        write_cr4(read_cr4() | CR4_SMEP);
        info.smep_enabled = true;
    }
    /* SMAP: ring 0 faults on user-page access unless explicitly allowed
     * (user_access_begin/end bracket every copy to or from user memory). */
    if (info.has_smap) {
        write_cr4(read_cr4() | CR4_SMAP);
        info.smap_enabled = true;
    }

    klog_ok("CPU: %s (%s) family %u model %u", info.brand, info.vendor, info.family, info.model);
    klog_info("CPU: NX=%s SMEP=%s SMAP=%s APIC=%s hypervisor=%s",
              info.has_nx ? "on" : "absent",
              info.smep_enabled ? "on" : "absent",
              info.smap_enabled ? "on" : "absent",
              info.has_apic ? "yes" : "no",
              info.has_hypervisor ? "yes" : "no");
}

void user_access_begin(void)
{
    if (info.smap_enabled)
        __asm__ volatile("stac" ::: "memory");
}

void user_access_end(void)
{
    if (info.smap_enabled)
        __asm__ volatile("clac" ::: "memory");
}

void cpu_calibrate_tsc(void)
{
    if (!info.has_tsc)
        return;
    /* Count TSC cycles across 50 timer ticks (50 ms at 1 kHz). */
    uint64_t start_tick = timer_ticks();
    while (timer_ticks() == start_tick)
        cpu_hlt();
    uint64_t t0 = rdtsc();
    uint64_t target = timer_ticks() + 50;
    while (timer_ticks() < target)
        cpu_hlt();
    uint64_t t1 = rdtsc();
    info.tsc_mhz = (t1 - t0) / 50 / 1000;
    klog_info("CPU: TSC runs at ~%lu MHz", info.tsc_mhz);
}

const struct cpu_info *cpu_get_info(void)
{
    return &info;
}

void cpu_halt_forever(void)
{
    for (;;) {
        cpu_cli();
        cpu_hlt();
    }
}
