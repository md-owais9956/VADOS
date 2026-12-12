/*
 * Virtual memory manager.
 *
 * VADOS builds its own kernel page tables instead of keeping the bootloader's:
 *   - the HHDM (higher-half direct map) of physical memory, NX, at the
 *     offset Limine reported, using 2 MiB pages where possible;
 *   - the kernel image with per-section permissions (text RX, rodata R,
 *     data/bss RW+NX);
 *   - a kernel heap area at KERNEL_HEAP_BASE populated on demand.
 * All 256 upper-half PML4 slots are pre-allocated so that every user address
 * space shares the same kernel mappings simply by copying those slots.
 */
#include "vmm.h"
#include "cpu.h"
#include "kstring.h"
#include "log.h"
#include "panic.h"
#include "heap.h"

uint64_t g_hhdm_offset;
static uint64_t kernel_pml4;

extern char __kernel_start[], __text_start[], __text_end[];
extern char __rodata_start[], __rodata_end[], __data_start[], __data_end[];

static uint64_t heap_next = KERNEL_HEAP_BASE;
static uint64_t heap_mapped_pages;

#define FREE_RANGES 256
static struct { uint64_t virt; uint64_t pages; } free_ranges[FREE_RANGES];

uint64_t vmm_kernel_pml4(void) { return kernel_pml4; }
uint64_t vmm_kernel_heap_mapped(void) { return heap_mapped_pages * PAGE_SIZE; }

static void map_hhdm_range(uint64_t base, uint64_t len, uint64_t extra)
{
    uint64_t start = ALIGN_DOWN(base, PAGE_SIZE);
    uint64_t end = ALIGN_UP(base + len, PAGE_SIZE);
    uint64_t flags = PTE_WRITE | PTE_NX | PTE_GLOBAL | extra;
    for (uint64_t p = start; p < end;) {
        if (IS_ALIGNED(p, 0x200000) && end - p >= 0x200000 && !extra) {
            if (pt_map_2m(kernel_pml4, p + g_hhdm_offset, p, flags)) {
                p += 0x200000;
                continue;
            }
        }
        if (!pt_translate(kernel_pml4, p + g_hhdm_offset, NULL, NULL))
            if (!pt_map(kernel_pml4, p + g_hhdm_offset, p, flags))
                panic("VMM: out of memory while building the direct map");
        p += PAGE_SIZE;
    }
}

static void map_kernel_section(const struct vmm_boot_info *bi, char *start, char *end, uint64_t flags)
{
    for (uint64_t v = ALIGN_DOWN((uint64_t)start, PAGE_SIZE); v < (uint64_t)end; v += PAGE_SIZE) {
        uint64_t phys = bi->kernel_phys + (v - bi->kernel_virt);
        if (!pt_map(kernel_pml4, v, phys, flags | PTE_GLOBAL))
            panic("VMM: failed to map kernel image");
    }
}

void vmm_init(const struct vmm_boot_info *bi)
{
    g_hhdm_offset = bi->hhdm;
    kernel_pml4 = pmm_alloc_page_zeroed();
    if (!kernel_pml4)
        panic("VMM: cannot allocate the kernel PML4");

    /* Pre-create every upper-half PDPT so the kernel half can be shared. */
    uint64_t *pml4 = phys_to_virt(kernel_pml4);
    for (int i = 256; i < 512; i++) {
        uint64_t pdpt = pmm_alloc_page_zeroed();
        if (!pdpt)
            panic("VMM: cannot allocate kernel PDPTs");
        pml4[i] = pdpt | PTE_PRESENT | PTE_WRITE;
    }

    size_t count;
    const struct mem_region *r = pmm_regions(&count);
    for (size_t i = 0; i < count; i++) {
        switch (r[i].type) {
        case MEM_USABLE:
        case MEM_BOOTLOADER_RECLAIMABLE:
        case MEM_KERNEL_AND_MODULES:
        case MEM_ACPI_RECLAIMABLE:
        case MEM_ACPI_NVS:
            map_hhdm_range(r[i].base, r[i].length, 0);
            break;
        case MEM_FRAMEBUFFER:
            map_hhdm_range(r[i].base, r[i].length, 0);
            break;
        default:
            break;
        }
    }
    /* Low 1 MiB (BIOS data, EBDA, ACPI RSDP search area). */
    map_hhdm_range(0, 0x100000, 0);

    map_kernel_section(bi, __text_start, __text_end, 0);                         /* R X  */
    map_kernel_section(bi, __rodata_start, __rodata_end, PTE_NX);                /* R    */
    map_kernel_section(bi, __data_start, __data_end, PTE_WRITE | PTE_NX);        /* R W  */

    write_cr4(read_cr4() | (1ULL << 7)); /* CR4.PGE: honour global pages */
    write_cr3(kernel_pml4);
    klog_ok("VMM: kernel page tables active (PML4 at %p, W^X kernel image, NX direct map)",
            (void *)kernel_pml4);
}

void vmm_ensure_hhdm(uint64_t phys, uint64_t len, bool uncached)
{
    uint64_t start = ALIGN_DOWN(phys, PAGE_SIZE);
    uint64_t end = ALIGN_UP(phys + len, PAGE_SIZE);
    for (uint64_t p = start; p < end; p += PAGE_SIZE)
        if (!pt_translate(kernel_pml4, p + g_hhdm_offset, NULL, NULL))
            pt_map(kernel_pml4, p + g_hhdm_offset, p,
                   PTE_WRITE | PTE_NX | PTE_GLOBAL | (uncached ? PTE_PCD | PTE_PWT : 0));
}

static uint64_t reserve_heap_range(size_t pages)
{
    for (int i = 0; i < FREE_RANGES; i++) {
        if (free_ranges[i].pages >= pages) {
            uint64_t v = free_ranges[i].virt;
            free_ranges[i].virt += pages * PAGE_SIZE;
            free_ranges[i].pages -= pages;
            return v;
        }
    }
    if (heap_next + pages * PAGE_SIZE > KERNEL_HEAP_BASE + KERNEL_HEAP_SIZE)
        return 0;
    uint64_t v = heap_next;
    heap_next += pages * PAGE_SIZE;
    return v;
}

static void release_heap_range(uint64_t virt, size_t pages)
{
    for (int i = 0; i < FREE_RANGES; i++) {
        if (free_ranges[i].pages == 0) {
            free_ranges[i].virt = virt;
            free_ranges[i].pages = pages;
            return;
        }
    }
    /* Table full: the address range is leaked, the frames were still freed. */
}

void *vmm_alloc_kernel_pages(size_t pages)
{
    uint64_t flags = irq_save();
    uint64_t base = reserve_heap_range(pages);
    if (!base) {
        irq_restore(flags);
        return NULL;
    }
    for (size_t i = 0; i < pages; i++) {
        uint64_t phys = pmm_alloc_page();
        if (!phys || !pt_map(kernel_pml4, base + i * PAGE_SIZE, phys, PTE_WRITE | PTE_NX | PTE_GLOBAL)) {
            if (phys)
                pmm_free_page(phys);
            for (size_t k = 0; k < i; k++)
                pmm_free_page(pt_unmap(kernel_pml4, base + k * PAGE_SIZE));
            heap_mapped_pages -= i;
            release_heap_range(base, pages);
            irq_restore(flags);
            return NULL;
        }
        heap_mapped_pages++;
    }
    irq_restore(flags);
    return (void *)base;
}

void vmm_free_kernel_pages(void *virt, size_t pages)
{
    uint64_t flags = irq_save();
    for (size_t i = 0; i < pages; i++) {
        uint64_t phys = pt_unmap(kernel_pml4, (uint64_t)virt + i * PAGE_SIZE);
        if (phys) {
            pmm_free_page(phys);
            heap_mapped_pages--;
        }
    }
    release_heap_range((uint64_t)virt, pages);
    irq_restore(flags);
}

/* ---- user address spaces --------------------------------------------- */

struct address_space *as_create(void)
{
    struct address_space *as = kzalloc(sizeof(*as));
    if (!as)
        return NULL;
    as->pml4_phys = pmm_alloc_page_zeroed();
    if (!as->pml4_phys) {
        kfree(as);
        return NULL;
    }
    uint64_t *dst = phys_to_virt(as->pml4_phys);
    uint64_t *src = phys_to_virt(kernel_pml4);
    for (int i = 256; i < 512; i++)
        dst[i] = src[i];
    as->brk_start = as->brk = USER_HEAP_BASE;
    return as;
}

static void free_table(uint64_t phys, int level)
{
    uint64_t *t = phys_to_virt(phys);
    for (int i = 0; i < 512; i++) {
        if (!(t[i] & PTE_PRESENT))
            continue;
        if (level > 1 && !(t[i] & PTE_HUGE))
            free_table(t[i] & PTE_ADDR_MASK, level - 1);
        else if (level == 1)
            pmm_free_page(t[i] & PTE_ADDR_MASK);
    }
    pmm_free_page(phys);
}

void as_destroy(struct address_space *as)
{
    if (!as)
        return;
    if ((read_cr3() & PTE_ADDR_MASK) == as->pml4_phys)
        write_cr3(kernel_pml4);
    uint64_t *pml4 = phys_to_virt(as->pml4_phys);
    for (int i = 0; i < 256; i++)
        if (pml4[i] & PTE_PRESENT)
            free_table(pml4[i] & PTE_ADDR_MASK, 3);
    pmm_free_page(as->pml4_phys);
    kfree(as);
}

void as_activate(struct address_space *as)
{
    uint64_t target = as ? as->pml4_phys : kernel_pml4;
    if ((read_cr3() & PTE_ADDR_MASK) != target)
        write_cr3(target);
}

bool as_map_user_page(struct address_space *as, uint64_t virt, uint64_t flags, uint64_t *phys_out)
{
    if (virt >= USER_SPACE_END || !IS_ALIGNED(virt, PAGE_SIZE))
        return false;
    if (pt_translate(as->pml4_phys, virt, NULL, NULL))
        return false; /* already mapped */
    uint64_t phys = pmm_alloc_page_zeroed();
    if (!phys)
        return false;
    if (!pt_map(as->pml4_phys, virt, phys, flags | PTE_USER)) {
        pmm_free_page(phys);
        return false;
    }
    as->user_pages++;
    if (phys_out)
        *phys_out = phys;
    return true;
}

void *as_user_to_kernel(struct address_space *as, uint64_t virt)
{
    uint64_t phys;
    if (!pt_translate(as->pml4_phys, virt, &phys, NULL))
        return NULL;
    return phys_to_virt(phys);
}

/* ---- validated user memory access ------------------------------------- */

bool user_range_ok(uint64_t addr, uint64_t len, bool write)
{
    if (len == 0)
        return true;
    if (addr + len < addr || addr + len > USER_SPACE_END)
        return false;
    uint64_t pml4 = read_cr3() & PTE_ADDR_MASK;
    if (pml4 == kernel_pml4)
        return false;
    for (uint64_t p = ALIGN_DOWN(addr, PAGE_SIZE); p < addr + len; p += PAGE_SIZE) {
        uint64_t flags;
        if (!pt_translate(pml4, p, NULL, &flags))
            return false;
        if (!(flags & PTE_USER) || (write && !(flags & PTE_WRITE)))
            return false;
    }
    return true;
}

int copy_from_user(void *dst, uint64_t user_src, size_t len)
{
    if (!user_range_ok(user_src, len, false))
        return -14; /* -EFAULT */
    user_access_begin();
    memcpy(dst, (const void *)user_src, len);
    user_access_end();
    return 0;
}

int copy_to_user(uint64_t user_dst, const void *src, size_t len)
{
    if (!user_range_ok(user_dst, len, true))
        return -14;
    user_access_begin();
    memcpy((void *)user_dst, src, len);
    user_access_end();
    return 0;
}

long strncpy_from_user(char *dst, uint64_t user_src, size_t max)
{
    for (size_t i = 0; i < max; i++) {
        if ((i == 0 || IS_ALIGNED(user_src + i, PAGE_SIZE)) && !user_range_ok(user_src + i, 1, false))
            return -14;
        user_access_begin();
        char c = ((const char *)user_src)[i];
        user_access_end();
        dst[i] = c;
        if (!c)
            return (long)i;
    }
    return -36; /* -ENAMETOOLONG */
}
