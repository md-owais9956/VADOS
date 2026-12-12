/*
 * Legacy 8259A Programmable Interrupt Controller pair.
 *
 * The BIOS maps IRQ 0-7 to vectors 8-15, colliding with CPU exceptions, so the
 * PICs are re-initialised to deliver IRQ 0-15 on vectors 32-47.
 */
#include "cpu.h"
#include "interrupts.h"

#define PIC1_CMD  0x20
#define PIC1_DATA 0x21
#define PIC2_CMD  0xA0
#define PIC2_DATA 0xA1

#define ICW1_INIT 0x10
#define ICW1_ICW4 0x01
#define ICW4_8086 0x01
#define PIC_EOI   0x20
#define PIC_READ_ISR 0x0B

static uint16_t irq_mask = 0xFFFF;

static void pic_write_mask(void)
{
    outb(PIC1_DATA, irq_mask & 0xFF);
    outb(PIC2_DATA, irq_mask >> 8);
}

void pic_init(void)
{
    outb(PIC1_CMD, ICW1_INIT | ICW1_ICW4); io_wait();
    outb(PIC2_CMD, ICW1_INIT | ICW1_ICW4); io_wait();
    outb(PIC1_DATA, IRQ_BASE);             io_wait(); /* ICW2: master vector offset */
    outb(PIC2_DATA, IRQ_BASE + 8);         io_wait(); /* ICW2: slave vector offset  */
    outb(PIC1_DATA, 1 << IRQ_CASCADE);     io_wait(); /* ICW3: slave on IRQ2        */
    outb(PIC2_DATA, 2);                    io_wait(); /* ICW3: slave cascade id     */
    outb(PIC1_DATA, ICW4_8086);            io_wait();
    outb(PIC2_DATA, ICW4_8086);            io_wait();

    irq_mask = 0xFFFF & ~(1 << IRQ_CASCADE);
    pic_write_mask();
}

void pic_mask(uint8_t irq)
{
    uint64_t f = irq_save();
    irq_mask |= (uint16_t)(1 << irq);
    pic_write_mask();
    irq_restore(f);
}

void pic_unmask(uint8_t irq)
{
    uint64_t f = irq_save();
    irq_mask &= (uint16_t)~(1 << irq);
    pic_write_mask();
    irq_restore(f);
}

void pic_eoi(uint8_t irq)
{
    if (irq >= 8)
        outb(PIC2_CMD, PIC_EOI);
    outb(PIC1_CMD, PIC_EOI);
}

/* IRQ 7 / 15 can fire spuriously; check the in-service register. A spurious
 * IRQ 15 still requires an EOI to the master for the cascade line. */
bool pic_is_spurious(uint8_t irq)
{
    if (irq == 7) {
        outb(PIC1_CMD, PIC_READ_ISR);
        return !(inb(PIC1_CMD) & 0x80);
    }
    if (irq == 15) {
        outb(PIC2_CMD, PIC_READ_ISR);
        if (!(inb(PIC2_CMD) & 0x80)) {
            outb(PIC1_CMD, PIC_EOI);
            return true;
        }
    }
    return false;
}
