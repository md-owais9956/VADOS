/*
 * Global Descriptor Table and Task State Segment.
 *
 * In long mode segmentation is mostly disabled, but the GDT still defines the
 * privilege level of code segments (ring 0 vs ring 3) and holds the TSS, which
 * provides the kernel stack used when an interrupt arrives from user mode and
 * dedicated IST stacks for faults that must never run on a broken stack.
 */
#include "gdt.h"
#include "kstring.h"
#include "log.h"

struct gdt_ptr {
    uint16_t limit;
    uint64_t base;
} PACKED;

static uint64_t gdt[7];
static struct tss tss;

#define IST_STACK_SIZE 16384
static uint8_t ist_stacks[3][IST_STACK_SIZE] ALIGNED(16);

extern void gdt_load(const struct gdt_ptr *ptr, uint16_t code_sel, uint16_t data_sel, uint16_t tss_sel);

/* access byte: P | DPL | S | type ; flags nibble: G | L(64-bit) */
static uint64_t make_segment(uint8_t access, uint8_t flags)
{
    return ((uint64_t)access << 40) | ((uint64_t)flags << 52) | 0x000F00000000FFFFULL;
}

void gdt_init(void)
{
    gdt[0] = 0;
    gdt[1] = make_segment(0x9A, 0xA); /* kernel code: present, ring 0, exec/read, L=1 */
    gdt[2] = make_segment(0x92, 0xC); /* kernel data: present, ring 0, read/write    */
    gdt[3] = make_segment(0xF2, 0xC); /* user data:   present, ring 3, read/write    */
    gdt[4] = make_segment(0xFA, 0xA); /* user code:   present, ring 3, exec/read, L=1 */

    memset(&tss, 0, sizeof(tss));
    for (int i = 0; i < 3; i++)
        tss.ist[i] = (uint64_t)&ist_stacks[i][IST_STACK_SIZE];
    tss.iopb_offset = sizeof(tss); /* no I/O permission bitmap: ring 3 port I/O faults */

    /* 16-byte system descriptor for the 64-bit TSS (type 0x9 = available). */
    uint64_t base = (uint64_t)&tss;
    uint64_t limit = sizeof(tss) - 1;
    gdt[5] = (limit & 0xFFFF) | ((base & 0xFFFFFF) << 16) | (0x89ULL << 40) |
             (((limit >> 16) & 0xF) << 48) | (((base >> 24) & 0xFF) << 56);
    gdt[6] = base >> 32;

    struct gdt_ptr ptr = { sizeof(gdt) - 1, (uint64_t)gdt };
    gdt_load(&ptr, GDT_KERNEL_CODE, GDT_KERNEL_DATA, GDT_TSS);
    klog_ok("GDT loaded: kernel/user segments and TSS (3 IST stacks) active");
}

void tss_set_kernel_stack(uint64_t rsp0)
{
    tss.rsp0 = rsp0;
}
