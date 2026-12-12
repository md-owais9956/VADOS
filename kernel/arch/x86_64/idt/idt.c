/* Interrupt Descriptor Table: 256 64-bit interrupt gates pointing at isr.asm. */
#include "interrupts.h"
#include "gdt.h"
#include "log.h"

struct idt_entry {
    uint16_t offset_low;
    uint16_t selector;
    uint8_t  ist;           /* bits 0-2: IST index, 0 = use current/rsp0 stack */
    uint8_t  type_attr;     /* P | DPL | 0 | type (0xE = interrupt gate)        */
    uint16_t offset_mid;
    uint32_t offset_high;
    uint32_t reserved;
} PACKED;

struct idt_ptr {
    uint16_t limit;
    uint64_t base;
} PACKED;

static struct idt_entry idt[256] ALIGNED(16);
extern const uint64_t isr_stub_table[256];

static void idt_set_gate(uint8_t vector, uint64_t handler, uint8_t dpl, uint8_t ist)
{
    struct idt_entry *e = &idt[vector];
    e->offset_low = handler & 0xFFFF;
    e->offset_mid = (handler >> 16) & 0xFFFF;
    e->offset_high = handler >> 32;
    e->selector = GDT_KERNEL_CODE;
    e->ist = ist & 0x7;
    /* Interrupt gates (type 0xE) clear IF on entry, so handlers start with
     * interrupts disabled and re-enable them only where it is safe. */
    e->type_attr = 0x80 | (uint8_t)(dpl << 5) | 0x0E;
    e->reserved = 0;
}

void idt_init(void)
{
    for (int v = 0; v < 256; v++)
        idt_set_gate((uint8_t)v, isr_stub_table[v], 0, 0);

    /* Faults that indicate a possibly corrupt stack get dedicated stacks. */
    idt_set_gate(8, isr_stub_table[8], 0, IST_DOUBLE_FAULT);
    idt_set_gate(2, isr_stub_table[2], 0, IST_NMI);
    idt_set_gate(18, isr_stub_table[18], 0, IST_MACHINE_CHECK);

    /* The system call gate is the only vector ring 3 may invoke with INT. */
    idt_set_gate(SYSCALL_VECTOR, isr_stub_table[SYSCALL_VECTOR], 3, 0);

    struct idt_ptr ptr = { sizeof(idt) - 1, (uint64_t)idt };
    __asm__ volatile("lidt %0" : : "m"(ptr));
    klog_ok("IDT loaded: 256 vectors, syscall gate 0x80 (DPL3), IST for #DF/NMI/#MC");
}
