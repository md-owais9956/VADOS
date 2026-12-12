#ifndef VADOS_INTERRUPTS_H
#define VADOS_INTERRUPTS_H

#include "types.h"

/* Register snapshot built by the assembly entry stubs (isr.asm). The order of
 * the general-purpose registers mirrors the push sequence in reverse. */
struct interrupt_frame {
    uint64_t r15, r14, r13, r12, r11, r10, r9, r8;
    uint64_t rbp, rdi, rsi, rdx, rcx, rbx, rax;
    uint64_t vector, error_code;
    /* pushed by the CPU */
    uint64_t rip, cs, rflags, rsp, ss;
};

#define IRQ_BASE      32
#define IRQ_TIMER     0
#define IRQ_KEYBOARD  1
#define IRQ_CASCADE   2
#define IRQ_COM1      4
#define IRQ_MOUSE     12
#define SYSCALL_VECTOR 0x80

typedef void (*irq_handler_t)(struct interrupt_frame *frame);

void idt_init(void);
void interrupts_init(void);
void irq_register(uint8_t irq, irq_handler_t handler);
void irq_unregister(uint8_t irq);

/* Statistics for diagnostics (Core Monitor / `irqstat`). */
uint64_t irq_count(uint8_t irq);
uint64_t exception_count(void);
uint64_t syscall_count(void);
bool in_interrupt(void);

const char *exception_name(uint64_t vector);

/* PIC (8259A) */
void pic_init(void);
void pic_mask(uint8_t irq);
void pic_unmask(uint8_t irq);
void pic_eoi(uint8_t irq);
bool pic_is_spurious(uint8_t irq);

#endif
