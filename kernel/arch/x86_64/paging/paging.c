/*
 * x86_64 4-level page-table manipulation.
 *
 * Tables are accessed through the higher-half direct map (HHDM), so any
 * physical page-table frame is reachable at phys + hhdm_offset.
 */
#include "vmm.h"
#include "cpu.h"

#define IDX_PML4(v) (((v) >> 39) & 0x1FF)
#define IDX_PDPT(v) (((v) >> 30) & 0x1FF)
#define IDX_PD(v)   (((v) >> 21) & 0x1FF)
#define IDX_PT(v)   (((v) >> 12) & 0x1FF)

static uint64_t *table(uint64_t phys)
{
    return (uint64_t *)phys_to_virt(phys & PTE_ADDR_MASK);
}

/* Return the next-level table referenced by entry `e`, creating it if asked. */
static uint64_t *next_level(uint64_t *e, bool create, bool user)
{
    if (*e & PTE_PRESENT) {
        if (*e & PTE_HUGE)
            return NULL;
        if (user && !(*e & PTE_USER))
            *e |= PTE_USER;  /* intermediate entries must permit user access */
        return table(*e);
    }
    if (!create)
        return NULL;
    uint64_t phys = pmm_alloc_page_zeroed();
    if (!phys)
        return NULL;
    *e = phys | PTE_PRESENT | PTE_WRITE | (user ? PTE_USER : 0);
    return table(phys);
}

uint64_t *pt_lookup(uint64_t pml4_phys, uint64_t virt, bool create, bool user)
{
    uint64_t *pml4 = table(pml4_phys);
    uint64_t *pdpt = next_level(&pml4[IDX_PML4(virt)], create, user);
    if (!pdpt)
        return NULL;
    uint64_t *pd = next_level(&pdpt[IDX_PDPT(virt)], create, user);
    if (!pd)
        return NULL;
    uint64_t *pt = next_level(&pd[IDX_PD(virt)], create, user);
    if (!pt)
        return NULL;
    return &pt[IDX_PT(virt)];
}

bool pt_map(uint64_t pml4_phys, uint64_t virt, uint64_t phys, uint64_t flags)
{
    uint64_t *pte = pt_lookup(pml4_phys, virt, true, flags & PTE_USER);
    if (!pte)
        return false;
    *pte = (phys & PTE_ADDR_MASK) | flags | PTE_PRESENT;
    invlpg(virt);
    return true;
}

bool pt_map_2m(uint64_t pml4_phys, uint64_t virt, uint64_t phys, uint64_t flags)
{
    uint64_t *pml4 = table(pml4_phys);
    uint64_t *pdpt = next_level(&pml4[IDX_PML4(virt)], true, false);
    if (!pdpt)
        return false;
    uint64_t *pd = next_level(&pdpt[IDX_PDPT(virt)], true, false);
    if (!pd)
        return false;
    uint64_t *e = &pd[IDX_PD(virt)];
    if ((*e & PTE_PRESENT) && !(*e & PTE_HUGE))
        return false; /* already split into 4 KiB pages */
    *e = (phys & ~0x1FFFFFULL & PTE_ADDR_MASK) | flags | PTE_PRESENT | PTE_HUGE;
    invlpg(virt);
    return true;
}

uint64_t pt_unmap(uint64_t pml4_phys, uint64_t virt)
{
    uint64_t *pte = pt_lookup(pml4_phys, virt, false, false);
    if (!pte || !(*pte & PTE_PRESENT))
        return 0;
    uint64_t phys = *pte & PTE_ADDR_MASK;
    *pte = 0;
    invlpg(virt);
    return phys;
}

bool pt_translate(uint64_t pml4_phys, uint64_t virt, uint64_t *phys, uint64_t *flags)
{
    uint64_t *pml4 = table(pml4_phys);
    uint64_t e = pml4[IDX_PML4(virt)];
    if (!(e & PTE_PRESENT))
        return false;
    uint64_t combined = e;
    e = table(e)[IDX_PDPT(virt)];
    if (!(e & PTE_PRESENT))
        return false;
    combined &= e;
    if (e & PTE_HUGE) {
        if (phys) *phys = (e & 0x000FFFFFC0000000ULL) + (virt & 0x3FFFFFFFULL);
        if (flags) *flags = (combined & (PTE_USER | PTE_WRITE)) | (e & PTE_NX) | PTE_PRESENT;
        return true;
    }
    e = table(e)[IDX_PD(virt)];
    if (!(e & PTE_PRESENT))
        return false;
    combined &= e;
    if (e & PTE_HUGE) {
        if (phys) *phys = (e & 0x000FFFFFFFE00000ULL) + (virt & 0x1FFFFFULL);
        if (flags) *flags = (combined & (PTE_USER | PTE_WRITE)) | (e & PTE_NX) | PTE_PRESENT;
        return true;
    }
    e = table(e)[IDX_PT(virt)];
    if (!(e & PTE_PRESENT))
        return false;
    combined &= e;
    if (phys) *phys = (e & PTE_ADDR_MASK) + (virt & 0xFFF);
    /* USER/WRITE are only effective if set at every level */
    if (flags) *flags = (combined & (PTE_USER | PTE_WRITE)) | (e & PTE_NX) | PTE_PRESENT;
    return true;
}
