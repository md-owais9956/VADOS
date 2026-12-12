/*
 * Minimal ACPI support: RSDP/RSDT/XSDT discovery, MADT processor
 * enumeration, and the FADT + DSDT \_S5 data needed for soft power-off.
 * No AML interpreter: the \_S5 package is located by pattern matching,
 * which works for the simple encodings firmware (and QEMU) emit.
 */
#include "power.h"
#include "cpu.h"
#include "kstring.h"
#include "log.h"
#include "vmm.h"
#include "timer.h"

struct rsdp {
    char sig[8];
    uint8_t checksum;
    char oem[6];
    uint8_t revision;
    uint32_t rsdt;
    uint32_t length;
    uint64_t xsdt;
    uint8_t ext_checksum;
    uint8_t reserved[3];
} PACKED;

struct sdt_header {
    char sig[4];
    uint32_t length;
    uint8_t revision;
    uint8_t checksum;
    char oem[6];
    char oem_table[8];
    uint32_t oem_rev;
    uint32_t creator;
    uint32_t creator_rev;
} PACKED;

static struct sdt_header *root;
static bool use_xsdt;
static bool available;
static uint32_t cpu_count;
static char oem[7];

static uint32_t pm1a_cnt, pm1b_cnt;
static uint16_t slp_typa, slp_typb;
static bool s5_ok;

static void *map_table(uint64_t phys)
{
    vmm_ensure_hhdm(phys, sizeof(struct sdt_header), false);
    struct sdt_header *h = phys_to_virt(phys);
    vmm_ensure_hhdm(phys, h->length, false);
    return h;
}

static bool checksum_ok(const void *p, size_t len)
{
    uint8_t sum = 0;
    for (size_t i = 0; i < len; i++)
        sum += ((const uint8_t *)p)[i];
    return sum == 0;
}

bool acpi_available(void) { return available; }
uint32_t acpi_cpu_count(void) { return cpu_count; }
const char *acpi_oem(void) { return oem; }

void *acpi_find_table(const char *sig)
{
    if (!root)
        return NULL;
    size_t entry = use_xsdt ? 8 : 4;
    size_t n = (root->length - sizeof(*root)) / entry;
    uint8_t *ptrs = (uint8_t *)(root + 1);
    for (size_t i = 0; i < n; i++) {
        uint64_t phys = 0;
        memcpy(&phys, ptrs + i * entry, entry);
        struct sdt_header *h = map_table(phys);
        if (memcmp(h->sig, sig, 4) == 0 && checksum_ok(h, h->length))
            return h;
    }
    return NULL;
}

static void parse_madt(void)
{
    uint8_t *madt = acpi_find_table("APIC");
    if (!madt)
        return;
    uint32_t len = ((struct sdt_header *)madt)->length;
    for (uint32_t off = sizeof(struct sdt_header) + 8; off + 2 <= len;) {
        uint8_t type = madt[off], elen = madt[off + 1];
        if (elen < 2)
            break;
        if (type == 0 && (madt[off + 4] & 1))       /* processor local APIC, enabled */
            cpu_count++;
        else if (type == 9 && (madt[off + 8] & 1))  /* x2APIC */
            cpu_count++;
        off += elen;
    }
}

static void parse_s5(void)
{
    uint8_t *fadt = acpi_find_table("FACP");
    if (!fadt)
        return;
    uint32_t flen = ((struct sdt_header *)fadt)->length;
    uint32_t dsdt32;
    memcpy(&dsdt32, fadt + 40, 4);
    memcpy(&pm1a_cnt, fadt + 64, 4);
    memcpy(&pm1b_cnt, fadt + 68, 4);
    uint64_t dsdt_phys = dsdt32;
    if (flen >= 148) {
        uint64_t x;
        memcpy(&x, fadt + 140, 8);
        if (x)
            dsdt_phys = x;
    }
    /* switch to ACPI mode if the firmware left us in legacy mode */
    uint32_t smi_cmd;
    memcpy(&smi_cmd, fadt + 48, 4);
    uint8_t enable = fadt[52];
    if (pm1a_cnt && smi_cmd && enable && !(inw((uint16_t)pm1a_cnt) & 1)) {
        outb((uint16_t)smi_cmd, enable);
        for (int i = 0; i < 300 && !(inw((uint16_t)pm1a_cnt) & 1); i++)
            timer_busy_wait_ms(1);
    }

    if (!dsdt_phys)
        return;
    uint8_t *dsdt = map_table(dsdt_phys);
    uint32_t len = ((struct sdt_header *)dsdt)->length;
    for (uint32_t i = sizeof(struct sdt_header); i + 8 < len; i++) {
        if (memcmp(dsdt + i, "_S5_", 4) != 0)
            continue;
        /* NameOp (0x08) [\\] _S5_ PackageOp (0x12) */
        if (!((dsdt[i - 1] == 0x08) || (dsdt[i - 2] == 0x08 && dsdt[i - 1] == '\\')) || dsdt[i + 4] != 0x12)
            continue;
        uint8_t *p = dsdt + i + 5;
        p += ((*p & 0xC0) >> 6) + 2;        /* skip PkgLength and NumElements */
        if (*p == 0x0A) p++;                /* BytePrefix */
        slp_typa = (uint16_t)(*p << 10);
        p++;
        if (*p == 0x0A) p++;
        slp_typb = (uint16_t)(*p << 10);
        s5_ok = true;
        break;
    }
}

void acpi_init(uint64_t rsdp_phys)
{
    if (!rsdp_phys) {
        klog_warn("ACPI: no RSDP from the bootloader; power-off will use fallbacks");
        return;
    }
    vmm_ensure_hhdm(rsdp_phys, sizeof(struct rsdp), false);
    struct rsdp *r = phys_to_virt(rsdp_phys);
    if (memcmp(r->sig, "RSD PTR ", 8) != 0 || !checksum_ok(r, 20)) {
        klog_warn("ACPI: RSDP signature/checksum invalid");
        return;
    }
    memcpy(oem, r->oem, 6);
    oem[6] = 0;
    if (r->revision >= 2 && r->xsdt) {
        root = map_table(r->xsdt);
        use_xsdt = true;
    } else {
        root = map_table(r->rsdt);
    }
    if (!checksum_ok(root, root->length)) {
        klog_warn("ACPI: root table checksum invalid");
        root = NULL;
        return;
    }
    available = true;
    parse_madt();
    parse_s5();
    klog_ok("ACPI: revision %u tables (OEM '%s'), %u CPU(s) in MADT, S5 %s",
            r->revision, oem, cpu_count, s5_ok ? "available" : "not found");
}

void power_debug_exit(uint8_t code)
{
    outb(0xF4, code);
}

void power_shutdown(void)
{
    klog_info("POWER: shutdown requested");
    cpu_cli();
    if (s5_ok && pm1a_cnt) {
        outw((uint16_t)pm1a_cnt, slp_typa | (1 << 13));
        if (pm1b_cnt)
            outw((uint16_t)pm1b_cnt, slp_typb | (1 << 13));
        /* Power-off is not instantaneous (QEMU queues the request for its
         * main loop): give it ~500 ms before trying the fallbacks, so the
         * debug-exit port below does not win the race. Interrupts are off,
         * so time this with the TSC rather than the timer tick. */
        uint64_t mhz = cpu_get_info()->tsc_mhz;
        if (mhz) {
            uint64_t end = rdtsc() + mhz * 500000ull;
            while (rdtsc() < end)
                cpu_pause();
        } else {
            for (volatile uint64_t i = 0; i < 200000000ull; i++)
                ;
        }
    }
    /* emulator fallbacks: QEMU (newer / older), VirtualBox */
    outw(0x604, 0x2000);
    outw(0xB004, 0x2000);
    outw(0x4004, 0x3400);
    power_debug_exit(0);
    cpu_halt_forever();
}

void power_reboot(void)
{
    klog_info("POWER: reboot requested");
    cpu_cli();
    /* pulse the CPU reset line through the keyboard controller */
    for (int i = 0; i < 100000 && (inb(0x64) & 0x02); i++)
        cpu_pause();
    outb(0x64, 0xFE);
    for (volatile int i = 0; i < 1000000; i++)
        ;
    /* fall back to a triple fault: empty IDT + exception */
    struct PACKED { uint16_t limit; uint64_t base; } null_idt = { 0, 0 };
    __asm__ volatile("lidt %0; int3" : : "m"(null_idt));
    cpu_halt_forever();
}
