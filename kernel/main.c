/*
 * VADOS kernel initialisation.
 *
 * Bring-up order matters:
 *   serial -> boot info -> PMM -> GDT/IDT -> CPU features -> own page tables
 *   -> heap -> console -> scheduler + timer -> devices -> filesystems
 *   -> services -> shell / GUI -> idle loop.
 * Every [ OK ] line is logged only after the step actually succeeded.
 */
#define LIMINE_API_REVISION 3
#include <limine.h>

#include "boot.h"
#include "cpu.h"
#include "fb.h"
#include "gdt.h"
#include "heap.h"
#include "input.h"
#include "interrupts.h"
#include "kstring.h"
#include "kprintf.h"
#include "log.h"
#include "panic.h"
#include "pmm.h"
#include "power.h"
#include "process.h"
#include "sched.h"
#include "serial.h"
#include "timer.h"
#include "tty.h"
#include "version.h"
#include "vfs.h"
#include "vmm.h"
#include "services.h"
#include "theme.h"

/* ---- Limine requests ---------------------------------------------------- */
__attribute__((used, section(".limine_requests_start")))
static volatile LIMINE_REQUESTS_START_MARKER;

__attribute__((used, section(".limine_requests")))
static volatile LIMINE_BASE_REVISION(3);

__attribute__((used, section(".limine_requests")))
static volatile struct limine_framebuffer_request fb_request = { .id = LIMINE_FRAMEBUFFER_REQUEST, .revision = 0 };
__attribute__((used, section(".limine_requests")))
static volatile struct limine_memmap_request memmap_request = { .id = LIMINE_MEMMAP_REQUEST, .revision = 0 };
__attribute__((used, section(".limine_requests")))
static volatile struct limine_hhdm_request hhdm_request = { .id = LIMINE_HHDM_REQUEST, .revision = 0 };
__attribute__((used, section(".limine_requests")))
static volatile struct limine_executable_address_request kaddr_request = { .id = LIMINE_EXECUTABLE_ADDRESS_REQUEST, .revision = 0 };
__attribute__((used, section(".limine_requests")))
static volatile struct limine_module_request module_request = { .id = LIMINE_MODULE_REQUEST, .revision = 0 };
__attribute__((used, section(".limine_requests")))
static volatile struct limine_executable_cmdline_request cmdline_request = { .id = LIMINE_EXECUTABLE_CMDLINE_REQUEST, .revision = 0 };
__attribute__((used, section(".limine_requests")))
static volatile struct limine_bootloader_info_request bootinfo_request = { .id = LIMINE_BOOTLOADER_INFO_REQUEST, .revision = 0 };
__attribute__((used, section(".limine_requests")))
static volatile struct limine_firmware_type_request firmware_request = { .id = LIMINE_FIRMWARE_TYPE_REQUEST, .revision = 0 };
__attribute__((used, section(".limine_requests")))
static volatile struct limine_rsdp_request rsdp_request = { .id = LIMINE_RSDP_REQUEST, .revision = 0 };

__attribute__((used, section(".limine_requests_end")))
static volatile LIMINE_REQUESTS_END_MARKER;

/* ---- boot information kept after bootloader memory is no longer trusted -- */
static char cmdline[256];
static char loader_name[64];
static const char *firmware = "unknown";

const char *boot_cmdline(void) { return cmdline; }
const char *boot_loader_name(void) { return loader_name; }
const char *boot_firmware_name(void) { return firmware; }

bool cmdline_has(const char *option)
{
    size_t n = strlen(option);
    for (const char *p = cmdline; *p;) {
        while (*p == ' ')
            p++;
        const char *start = p;
        while (*p && *p != ' ')
            p++;
        if ((size_t)(p - start) == n && strncmp(start, option, n) == 0)
            return true;
    }
    return false;
}

static void collect_boot_info(void)
{
    if (cmdline_request.response && cmdline_request.response->cmdline)
        strlcpy(cmdline, cmdline_request.response->cmdline, sizeof(cmdline));
    if (bootinfo_request.response) {
        snprintf(loader_name, sizeof(loader_name), "%s %s",
                 bootinfo_request.response->name, bootinfo_request.response->version);
    } else {
        strlcpy(loader_name, "unknown", sizeof(loader_name));
    }
    if (firmware_request.response) {
        switch (firmware_request.response->firmware_type) {
        case LIMINE_FIRMWARE_TYPE_X86BIOS: firmware = "BIOS"; break;
        case LIMINE_FIRMWARE_TYPE_UEFI64: firmware = "UEFI (x86_64)"; break;
        case LIMINE_FIRMWARE_TYPE_UEFI32: firmware = "UEFI (ia32)"; break;
        default: break;
        }
    }
}

static size_t convert_memmap(struct mem_region *out)
{
    struct limine_memmap_response *mm = memmap_request.response;
    size_t n = MIN((size_t)mm->entry_count, (size_t)MAX_MEM_REGIONS);
    for (size_t i = 0; i < n; i++) {
        struct limine_memmap_entry *e = mm->entries[i];
        out[i].base = e->base;
        out[i].length = e->length;
        out[i].type = (enum mem_type)e->type;
    }
    return n;
}

/* Copy the initrd module out of bootloader memory before anything reuses it. */
static void load_initrd(void)
{
    struct limine_module_response *mr = module_request.response;
    if (!mr || mr->module_count == 0) {
        klog_warn("INITRD: no boot module found; root filesystem is empty");
        return;
    }
    for (uint64_t i = 0; i < mr->module_count; i++) {
        struct limine_file *f = mr->modules[i];
        const char *path = f->path;
        if (strstr(path, "initrd")) {
            klog_info("INITRD: module %s (%lu bytes)", path, f->size);
            initrd_load(f->address, f->size, "");
            return;
        }
    }
    klog_warn("INITRD: no module named *initrd* among %lu modules", mr->module_count);
}

void kmain(void)
{
    bool serial_ok = serial_init();
    serial_printf("\n\nVADOS IMPERIAL SYSTEM\nGALACTIC EMPIRE COMPUTER DIVISION\n\n");

    if (!LIMINE_BASE_REVISION_SUPPORTED) {
        serial_printf("FATAL: bootloader does not support Limine base revision 3\n");
        cpu_halt_forever();
    }
    if (!memmap_request.response || !hhdm_request.response || !kaddr_request.response) {
        serial_printf("FATAL: bootloader did not provide memory map / HHDM / kernel address\n");
        cpu_halt_forever();
    }
    collect_boot_info();
    g_hhdm_offset = hhdm_request.response->offset;
    klog_ok("BOOTLOADER INITIALIZED: %s, firmware %s, base revision 3 accepted", loader_name, firmware);

    uint64_t kphys = kaddr_request.response->physical_base;
    uint64_t kvirt = kaddr_request.response->virtual_base;
    extern char __kernel_start[], __kernel_end[];
    klog_ok("KERNEL LOADED: %s %s \"%s\" at virt %p phys %p (%lu KiB)", VADOS_NAME, VADOS_VERSION,
            VADOS_CODENAME, (void *)kvirt, (void *)kphys,
            (uint64_t)(__kernel_end - __kernel_start) / 1024);
    if (cmdline[0])
        klog_info("Kernel command line: %s", cmdline);

    if (fb_request.response && fb_request.response->framebuffer_count > 0) {
        struct limine_framebuffer *f = fb_request.response->framebuffers[0];
        if (fb_init(f->address, (uint32_t)f->width, (uint32_t)f->height, (uint32_t)f->pitch, f->bpp,
                    f->red_mask_shift, f->green_mask_shift, f->blue_mask_shift))
            klog_ok("FRAMEBUFFER INITIALIZED: %lux%lu, %u bpp, pitch %lu", f->width, f->height, f->bpp, f->pitch);
        else
            klog_err("FRAMEBUFFER: unsupported format (%u bpp)", f->bpp);
    } else {
        klog_err("FRAMEBUFFER: none provided by the bootloader; console limited to serial");
    }
    if (serial_ok)
        klog_ok("SERIAL LOGGING ONLINE: COM1 115200 8N1 (loopback self-test passed)");

    static struct mem_region regions[MAX_MEM_REGIONS];
    size_t nregions = convert_memmap(regions);
    pmm_init(regions, nregions);
    struct pmm_stats ps;
    pmm_get_stats(&ps);
    if (ps.total_pages == 0)
        panic("PMM: no usable memory found in the bootloader memory map");
    klog_ok("PMM: %lu MiB usable in %zu regions, bitmap allocator online",
            ps.total_pages * PAGE_SIZE / (1024 * 1024), nregions);

    gdt_init();
    interrupts_init();
    cpu_init();

    struct vmm_boot_info vbi = { g_hhdm_offset, kphys, kvirt };
    vmm_init(&vbi);
    heap_init();

    if (cmdline_has("vader"))
        theme_set_vader(true);
    console_init();

    sched_init();
    timer_init();
    cpu_sti();
    cpu_calibrate_tsc();

    keyboard_init();
    if (!mouse_init())
        klog_warn("MOUSE: no PS/2 mouse detected");

    acpi_init(rsdp_request.response ? rsdp_request.response->address : 0);

    vfs_init();
    struct vnode *root = ramfs_create_root();
    if (!root || vfs_mount("/", "ramfs", root, NULL, NULL, NULL) < 0)
        panic("ARCHIVES: cannot mount the root filesystem");
    vfs_mkdir("/dev", "/");
    vfs_mount("/dev", "devfs", devfs_create_root(), NULL, NULL, NULL);
    load_initrd();

    services_start();

    klog_ok("WELCOME TO THE DARK SIDE.");
    sched_run_idle();
}
