#ifndef VADOS_PMM_H
#define VADOS_PMM_H

#include "types.h"

enum mem_type {
    MEM_USABLE = 0,
    MEM_RESERVED,
    MEM_ACPI_RECLAIMABLE,
    MEM_ACPI_NVS,
    MEM_BAD,
    MEM_BOOTLOADER_RECLAIMABLE,
    MEM_KERNEL_AND_MODULES,
    MEM_FRAMEBUFFER,
};

struct mem_region {
    uint64_t base;
    uint64_t length;
    enum mem_type type;
};

#define MAX_MEM_REGIONS 128

void pmm_init(const struct mem_region *regions, size_t count);
/* Returns a physical address, or 0 when memory is exhausted. */
uint64_t pmm_alloc_page(void);
uint64_t pmm_alloc_page_zeroed(void);
/* Physically contiguous run of `pages` frames below `max_phys` (for DMA). */
uint64_t pmm_alloc_contiguous(size_t pages, uint64_t max_phys);
void pmm_free_page(uint64_t phys);
void pmm_free_contiguous(uint64_t phys, size_t pages);

struct pmm_stats {
    uint64_t total_pages;       /* usable RAM managed by the allocator */
    uint64_t free_pages;
    uint64_t used_pages;
    uint64_t reserved_bytes;    /* firmware, ACPI, MMIO, framebuffer ... */
    uint64_t highest_address;
    uint64_t alloc_calls;
    uint64_t free_calls;
    uint64_t failed_allocs;
};
void pmm_get_stats(struct pmm_stats *out);

const struct mem_region *pmm_regions(size_t *count);
const char *mem_type_name(enum mem_type t);

#endif
