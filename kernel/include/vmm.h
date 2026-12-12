#ifndef VADOS_VMM_H
#define VADOS_VMM_H

#include "types.h"
#include "pmm.h"

/* Page-table entry bits (x86_64 4-level paging). */
#define PTE_PRESENT  (1ULL << 0)
#define PTE_WRITE    (1ULL << 1)
#define PTE_USER     (1ULL << 2)
#define PTE_PWT      (1ULL << 3)
#define PTE_PCD      (1ULL << 4)
#define PTE_ACCESSED (1ULL << 5)
#define PTE_DIRTY    (1ULL << 6)
#define PTE_HUGE     (1ULL << 7)
#define PTE_GLOBAL   (1ULL << 8)
#define PTE_NX       (1ULL << 63)
#define PTE_ADDR_MASK 0x000FFFFFFFFFF000ULL

/* Virtual memory layout */
#define USER_SPACE_END     0x0000800000000000ULL
#define USER_STACK_TOP     0x00007FFFFFFFE000ULL
#define USER_STACK_PAGES   16                     /* 64 KiB */
#define USER_HEAP_BASE     0x0000000040000000ULL  /* sbrk() region */
#define USER_HEAP_LIMIT    0x0000000080000000ULL
#define KERNEL_HEAP_BASE   0xFFFFC00000000000ULL
#define KERNEL_HEAP_SIZE   0x0000001000000000ULL  /* 64 GiB of address space */

extern uint64_t g_hhdm_offset;
static inline uint64_t hhdm_offset(void) { return g_hhdm_offset; }
static inline void *phys_to_virt(uint64_t phys) { return (void *)(phys + g_hhdm_offset); }
static inline uint64_t virt_to_phys(uint64_t virt) { return virt - g_hhdm_offset; }

/* ---- low-level page-table operations (arch/x86_64/paging) ------------ */
/* Returns a pointer to the level-1 PTE for `virt`, creating intermediate
 * tables if `create`; NULL if missing or covered by a huge page. */
uint64_t *pt_lookup(uint64_t pml4_phys, uint64_t virt, bool create, bool user);
bool pt_map(uint64_t pml4_phys, uint64_t virt, uint64_t phys, uint64_t flags);
bool pt_map_2m(uint64_t pml4_phys, uint64_t virt, uint64_t phys, uint64_t flags);
/* Unmaps and returns the physical frame (0 if nothing was mapped). */
uint64_t pt_unmap(uint64_t pml4_phys, uint64_t virt);
/* Translates `virt`; returns false if not mapped. */
bool pt_translate(uint64_t pml4_phys, uint64_t virt, uint64_t *phys, uint64_t *flags);

/* ---- kernel address space -------------------------------------------- */
struct vmm_boot_info {
    uint64_t hhdm;
    uint64_t kernel_phys;
    uint64_t kernel_virt;
};
void vmm_init(const struct vmm_boot_info *bi);
uint64_t vmm_kernel_pml4(void);
/* Make sure [phys, phys+len) is reachable through the HHDM (ACPI tables...). */
void vmm_ensure_hhdm(uint64_t phys, uint64_t len, bool uncached);
/* Allocate `pages` fresh frames mapped contiguously in kernel heap space. */
void *vmm_alloc_kernel_pages(size_t pages);
void vmm_free_kernel_pages(void *virt, size_t pages);
uint64_t vmm_kernel_heap_mapped(void);

/* ---- user address spaces --------------------------------------------- */
struct address_space {
    uint64_t pml4_phys;
    uint64_t user_pages;        /* frames mapped in the lower half */
    uint64_t brk_start, brk;    /* sbrk() heap */
};

struct address_space *as_create(void);
void as_destroy(struct address_space *as);
void as_activate(struct address_space *as);       /* NULL = kernel space */
/* Map a fresh zeroed user page at `virt` (page aligned). */
bool as_map_user_page(struct address_space *as, uint64_t virt, uint64_t flags, uint64_t *phys_out);
/* Translate a user address in `as` to a kernel-accessible pointer. */
void *as_user_to_kernel(struct address_space *as, uint64_t virt);

/* ---- validated user memory access (current address space) ------------- */
bool user_range_ok(uint64_t addr, uint64_t len, bool write);
int copy_from_user(void *dst, uint64_t user_src, size_t len);
int copy_to_user(uint64_t user_dst, const void *src, size_t len);
/* Copies a NUL-terminated string; returns length or -errno. */
long strncpy_from_user(char *dst, uint64_t user_src, size_t max);

#endif
