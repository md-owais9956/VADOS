#ifndef VADOS_GDT_H
#define VADOS_GDT_H

#include "types.h"

/* Segment selectors. User data precedes user code so the layout is also
 * compatible with SYSRET should the fast system-call path be added later. */
#define GDT_KERNEL_CODE 0x08
#define GDT_KERNEL_DATA 0x10
#define GDT_USER_DATA   (0x18 | 3)
#define GDT_USER_CODE   (0x20 | 3)
#define GDT_TSS         0x28

struct tss {
    uint32_t reserved0;
    uint64_t rsp0;          /* stack loaded on ring 3 -> ring 0 transitions */
    uint64_t rsp1;
    uint64_t rsp2;
    uint64_t reserved1;
    uint64_t ist[7];        /* interrupt stack table (IST1..IST7)          */
    uint64_t reserved2;
    uint16_t reserved3;
    uint16_t iopb_offset;
} PACKED;

void gdt_init(void);
void tss_set_kernel_stack(uint64_t rsp0);

#define IST_DOUBLE_FAULT 1
#define IST_NMI          2
#define IST_MACHINE_CHECK 3

#endif
