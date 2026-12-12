/*
 * Kernel heap.
 *
 * Small requests (<= 2048 bytes) come from slab pages: each 4 KiB page holds
 * objects of one size class, with a header at the start of the page and an
 * intrusive free list. Large requests get their own run of pages from the
 * VMM with a header in front of the returned pointer. Because both kinds of
 * header sit at a page boundary, kfree() finds the header by rounding the
 * pointer down -- except for large blocks, where the header is located just
 * before the pointer (the pointer is always header_size past a page start).
 *
 * Every header carries a magic value so that invalid or double frees are
 * detected and reported instead of silently corrupting memory.
 */
#include "heap.h"
#include "vmm.h"
#include "kstring.h"
#include "log.h"
#include "panic.h"
#include "cpu.h"

#define SLAB_MAGIC  0x51AB51AB
#define LARGE_MAGIC 0x1A7E1A7E
#define FREE_POISON 0xDEADBEEFCAFEF00DULL

static const uint32_t class_sizes[] = { 16, 32, 64, 128, 256, 512, 1024, 2048 };
#define NUM_CLASSES ARRAY_SIZE(class_sizes)

struct slab {
    uint32_t magic;
    uint16_t class_idx;
    uint16_t free_count;
    uint16_t capacity;
    uint16_t pad;
    void *free_list;
    struct slab *next;          /* in the class list */
    struct slab *prev;
};

struct large_hdr {
    uint32_t magic;
    uint32_t pages;
    uint64_t size;
    uint64_t pad[2];            /* keep the payload 16-byte aligned */
};

STATIC_ASSERT(sizeof(struct large_hdr) == 32, "large header must stay 32 bytes");

/* slab data starts at the first multiple of 16 past the header */
#define SLAB_DATA_OFFSET ALIGN_UP(sizeof(struct slab), 16)

static struct slab *classes[NUM_CLASSES];
static struct heap_stats stats;

void heap_init(void)
{
    memset(classes, 0, sizeof(classes));
    klog_ok("HEAP: slab allocator ready (%zu size classes, 16-2048 bytes) + page allocator",
            NUM_CLASSES);
}

static int class_for(size_t size)
{
    for (unsigned i = 0; i < NUM_CLASSES; i++)
        if (size <= class_sizes[i])
            return (int)i;
    return -1;
}

static struct slab *slab_new(int ci)
{
    struct slab *s = vmm_alloc_kernel_pages(1);
    if (!s)
        return NULL;
    uint32_t obj = class_sizes[ci];
    s->magic = SLAB_MAGIC;
    s->class_idx = (uint16_t)ci;
    s->capacity = (uint16_t)((PAGE_SIZE - SLAB_DATA_OFFSET) / obj);
    s->free_count = s->capacity;
    s->free_list = NULL;
    char *base = (char *)s + SLAB_DATA_OFFSET;
    for (int i = s->capacity - 1; i >= 0; i--) {
        void **o = (void **)(base + (size_t)i * obj);
        *o = s->free_list;
        s->free_list = o;
    }
    s->prev = NULL;
    s->next = classes[ci];
    if (classes[ci])
        classes[ci]->prev = s;
    classes[ci] = s;
    stats.slab_pages++;
    return s;
}

static void slab_unlink(struct slab *s)
{
    if (s->prev)
        s->prev->next = s->next;
    else
        classes[s->class_idx] = s->next;
    if (s->next)
        s->next->prev = s->prev;
}

void *kmalloc(size_t size)
{
    if (size == 0)
        size = 1;

    int ci = class_for(size);
    uint64_t flags = irq_save();

    if (ci >= 0) {
        struct slab *s = classes[ci];
        while (s && s->free_count == 0)
            s = s->next;
        if (!s)
            s = slab_new(ci);
        if (!s) {
            stats.failed++;
            irq_restore(flags);
            klog_warn("HEAP: allocation of %zu bytes failed (out of memory)", size);
            return NULL;
        }
        void **o = s->free_list;
        s->free_list = *o;
        s->free_count--;
        stats.allocations++;
        stats.live_objects++;
        stats.bytes_in_use += class_sizes[ci];
        irq_restore(flags);
        return o;
    }

    if (size > (1ULL << 32)) {
        stats.failed++;
        irq_restore(flags);
        return NULL;
    }
    size_t pages = ALIGN_UP(size + sizeof(struct large_hdr), PAGE_SIZE) / PAGE_SIZE;
    irq_restore(flags);
    struct large_hdr *h = vmm_alloc_kernel_pages(pages);
    flags = irq_save();
    if (!h) {
        stats.failed++;
        irq_restore(flags);
        klog_warn("HEAP: allocation of %zu bytes (%zu pages) failed", size, pages);
        return NULL;
    }
    h->magic = LARGE_MAGIC;
    h->pages = (uint32_t)pages;
    h->size = size;
    stats.allocations++;
    stats.live_objects++;
    stats.large_allocs++;
    stats.bytes_in_use += pages * PAGE_SIZE;
    irq_restore(flags);
    return h + 1;
}

void *kzalloc(size_t size)
{
    void *p = kmalloc(size);
    if (p)
        memset(p, 0, size);
    return p;
}

void *kcalloc(size_t n, size_t size)
{
    if (size && n > SIZE_MAX / size)
        return NULL;
    return kzalloc(n * size);
}

static bool is_large(void *ptr)
{
    if (((uint64_t)ptr & (PAGE_SIZE - 1)) != sizeof(struct large_hdr))
        return false;
    struct large_hdr *h = (struct large_hdr *)ptr - 1;
    return h->magic == LARGE_MAGIC;
}

size_t kmalloc_usable_size(void *ptr)
{
    if (!ptr)
        return 0;
    if (is_large(ptr)) {
        struct large_hdr *h = (struct large_hdr *)ptr - 1;
        return h->pages * PAGE_SIZE - sizeof(*h);
    }
    struct slab *s = (struct slab *)ALIGN_DOWN((uint64_t)ptr, PAGE_SIZE);
    if (s->magic != SLAB_MAGIC)
        return 0;
    return class_sizes[s->class_idx];
}

void kfree(void *ptr)
{
    if (!ptr)
        return;
    uint64_t addr = (uint64_t)ptr;
    if (addr < KERNEL_HEAP_BASE || addr >= KERNEL_HEAP_BASE + KERNEL_HEAP_SIZE)
        panic("HEAP: kfree of pointer %p outside the kernel heap", ptr);

    uint64_t flags = irq_save();
    if (is_large(ptr)) {
        struct large_hdr *h = (struct large_hdr *)ptr - 1;
        size_t pages = h->pages;
        h->magic = 0;
        stats.frees++;
        stats.live_objects--;
        stats.large_allocs--;
        stats.bytes_in_use -= pages * PAGE_SIZE;
        irq_restore(flags);
        vmm_free_kernel_pages(h, pages);
        return;
    }

    struct slab *s = (struct slab *)ALIGN_DOWN(addr, PAGE_SIZE);
    if (s->magic != SLAB_MAGIC)
        panic("HEAP: kfree(%p): corrupted or foreign block (bad slab magic)", ptr);
    uint32_t obj = class_sizes[s->class_idx];
    uint64_t off = addr - ((uint64_t)s + SLAB_DATA_OFFSET);
    if (off % obj != 0 || off / obj >= s->capacity)
        panic("HEAP: kfree(%p): pointer is not the start of an object", ptr);
    /* Double-free check: a freed object's second word holds the poison. */
    if (obj >= 16 && ((uint64_t *)ptr)[1] == FREE_POISON) {
        for (void **o = s->free_list; o; o = *o)
            if (o == ptr)
                panic("HEAP: double free of %p detected", ptr);
    }
    ((uint64_t *)ptr)[1] = FREE_POISON;
    *(void **)ptr = s->free_list;
    s->free_list = ptr;
    s->free_count++;
    stats.frees++;
    stats.live_objects--;
    stats.bytes_in_use -= obj;

    /* Return completely free slabs to the system, keeping one per class. */
    if (s->free_count == s->capacity && (s->next || s->prev)) {
        slab_unlink(s);
        s->magic = 0;
        stats.slab_pages--;
        irq_restore(flags);
        vmm_free_kernel_pages(s, 1);
        return;
    }
    irq_restore(flags);
}

void *krealloc(void *ptr, size_t size)
{
    if (!ptr)
        return kmalloc(size);
    if (size == 0) {
        kfree(ptr);
        return NULL;
    }
    size_t old = kmalloc_usable_size(ptr);
    if (size <= old)
        return ptr;
    void *n = kmalloc(size);
    if (!n)
        return NULL;
    memcpy(n, ptr, old);
    kfree(ptr);
    return n;
}

void heap_get_stats(struct heap_stats *out)
{
    uint64_t flags = irq_save();
    *out = stats;
    out->bytes_mapped = vmm_kernel_heap_mapped();
    irq_restore(flags);
}

int heap_check(void)
{
    int problems = 0;
    uint64_t flags = irq_save();
    for (unsigned ci = 0; ci < NUM_CLASSES; ci++) {
        for (struct slab *s = classes[ci]; s; s = s->next) {
            if (s->magic != SLAB_MAGIC || s->class_idx != ci || s->free_count > s->capacity) {
                problems++;
                continue;
            }
            unsigned n = 0;
            for (void **o = s->free_list; o && n <= s->capacity; o = *o)
                n++;
            if (n != s->free_count)
                problems++;
        }
    }
    irq_restore(flags);
    return problems;
}
