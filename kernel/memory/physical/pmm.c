/*
 * Physical memory manager: one bit per 4 KiB frame (1 = in use).
 *
 * The bitmap covers every frame up to the highest usable address reported by
 * the bootloader. It lives inside the first usable region large enough to
 * hold it, and those frames are marked used. Frame 0 is never handed out so
 * that a physical address of 0 can signal failure.
 */
#include "pmm.h"
#include "vmm.h"
#include "kstring.h"
#include "log.h"
#include "cpu.h"

static struct mem_region regions[MAX_MEM_REGIONS];
static size_t region_count;

static uint64_t *bitmap;
static uint64_t bitmap_frames;      /* number of frames covered */
static uint64_t search_hint;
static struct pmm_stats stats;

static const char *const type_names[] = {
    "Usable", "Reserved", "ACPI reclaimable", "ACPI NVS", "Bad memory",
    "Bootloader reclaimable", "Kernel and modules", "Framebuffer",
};

const char *mem_type_name(enum mem_type t)
{
    return (unsigned)t < ARRAY_SIZE(type_names) ? type_names[t] : "Unknown";
}

const struct mem_region *pmm_regions(size_t *count)
{
    *count = region_count;
    return regions;
}

static inline void bit_set(uint64_t f)   { bitmap[f / 64] |= 1ULL << (f % 64); }
static inline void bit_clear(uint64_t f) { bitmap[f / 64] &= ~(1ULL << (f % 64)); }
static inline bool bit_test(uint64_t f)  { return bitmap[f / 64] & (1ULL << (f % 64)); }

void pmm_init(const struct mem_region *in, size_t count)
{
    region_count = MIN(count, (size_t)MAX_MEM_REGIONS);
    memcpy(regions, in, region_count * sizeof(*in));

    uint64_t highest = 0;
    for (size_t i = 0; i < region_count; i++) {
        const struct mem_region *r = &regions[i];
        if (r->type == MEM_USABLE) {
            highest = MAX(highest, r->base + r->length);
        } else {
            stats.reserved_bytes += r->length;
        }
    }
    stats.highest_address = highest;
    bitmap_frames = highest / PAGE_SIZE;
    uint64_t bitmap_bytes = ALIGN_UP((bitmap_frames + 7) / 8, 8);

    /* place the bitmap */
    for (size_t i = 0; i < region_count; i++) {
        struct mem_region *r = &regions[i];
        if (r->type != MEM_USABLE)
            continue;
        uint64_t base = ALIGN_UP(r->base, PAGE_SIZE);
        if (base == 0)
            base = PAGE_SIZE;
        if (r->base + r->length >= base + bitmap_bytes) {
            bitmap = (uint64_t *)phys_to_virt(base);
            break;
        }
    }
    if (!bitmap)
        return; /* caller checks pmm_get_stats(): total_pages == 0 */

    memset(bitmap, 0xFF, bitmap_bytes);  /* everything used by default */

    for (size_t i = 0; i < region_count; i++) {
        const struct mem_region *r = &regions[i];
        if (r->type != MEM_USABLE)
            continue;
        uint64_t first = ALIGN_UP(r->base, PAGE_SIZE) / PAGE_SIZE;
        uint64_t last = ALIGN_DOWN(r->base + r->length, PAGE_SIZE) / PAGE_SIZE;
        for (uint64_t f = first; f < last; f++) {
            bit_clear(f);
            stats.total_pages++;
            stats.free_pages++;
        }
    }

    /* reserve frame 0 and the bitmap itself */
    uint64_t bm_first = virt_to_phys((uint64_t)bitmap) / PAGE_SIZE;
    uint64_t bm_count = ALIGN_UP(bitmap_bytes, PAGE_SIZE) / PAGE_SIZE;
    for (uint64_t f = bm_first; f < bm_first + bm_count; f++) {
        if (!bit_test(f)) {
            bit_set(f);
            stats.free_pages--;
        }
    }
    if (!bit_test(0)) {
        bit_set(0);
        stats.free_pages--;
    }
    stats.used_pages = stats.total_pages - stats.free_pages;
}

uint64_t pmm_alloc_page(void)
{
    uint64_t flags = irq_save();
    uint64_t words = (bitmap_frames + 63) / 64;
    stats.alloc_calls++;
    for (uint64_t n = 0; n < words; n++) {
        uint64_t w = (search_hint + n) % words;
        if (bitmap[w] == UINT64_MAX)
            continue;
        uint64_t bit = (uint64_t)__builtin_ctzll(~bitmap[w]);
        uint64_t frame = w * 64 + bit;
        if (frame >= bitmap_frames)
            continue;
        bit_set(frame);
        stats.free_pages--;
        stats.used_pages++;
        search_hint = w;
        irq_restore(flags);
        return frame * PAGE_SIZE;
    }
    stats.failed_allocs++;
    irq_restore(flags);
    return 0;
}

uint64_t pmm_alloc_page_zeroed(void)
{
    uint64_t p = pmm_alloc_page();
    if (p)
        memset(phys_to_virt(p), 0, PAGE_SIZE);
    return p;
}

uint64_t pmm_alloc_contiguous(size_t pages, uint64_t max_phys)
{
    if (pages == 0)
        return 0;
    uint64_t flags = irq_save();
    uint64_t limit = MIN(bitmap_frames, max_phys / PAGE_SIZE);
    uint64_t run = 0;
    stats.alloc_calls++;
    for (uint64_t f = 1; f < limit; f++) {
        if (bit_test(f)) {
            run = 0;
            continue;
        }
        if (++run == pages) {
            uint64_t start = f + 1 - pages;
            for (uint64_t k = start; k <= f; k++)
                bit_set(k);
            stats.free_pages -= pages;
            stats.used_pages += pages;
            irq_restore(flags);
            return start * PAGE_SIZE;
        }
    }
    stats.failed_allocs++;
    irq_restore(flags);
    return 0;
}

void pmm_free_page(uint64_t phys)
{
    uint64_t f = phys / PAGE_SIZE;
    if (!IS_ALIGNED(phys, PAGE_SIZE) || f == 0 || f >= bitmap_frames) {
        klog_err("PMM: rejected free of invalid frame %p", (void *)phys);
        return;
    }
    uint64_t flags = irq_save();
    if (!bit_test(f)) {
        irq_restore(flags);
        klog_err("PMM: double free of frame %p detected", (void *)phys);
        return;
    }
    bit_clear(f);
    stats.free_pages++;
    stats.used_pages--;
    stats.free_calls++;
    irq_restore(flags);
}

void pmm_free_contiguous(uint64_t phys, size_t pages)
{
    for (size_t i = 0; i < pages; i++)
        pmm_free_page(phys + i * PAGE_SIZE);
}

void pmm_get_stats(struct pmm_stats *out)
{
    uint64_t flags = irq_save();
    *out = stats;
    irq_restore(flags);
}
