/* 16550 UART driver for COM1 (I/O port 0x3F8, IRQ 4) at 115200 8N1. */
#include "serial.h"
#include "cpu.h"
#include "interrupts.h"

#define COM1 0x3F8
#define REG_DATA  0
#define REG_IER   1
#define REG_FCR   2
#define REG_LCR   3
#define REG_MCR   4
#define REG_LSR   5

#define LSR_DATA_READY 0x01
#define LSR_THR_EMPTY  0x20

static bool present;
static void (*rx_callback)(uint8_t);

bool serial_init(void)
{
    outb(COM1 + REG_IER, 0x00);     /* no interrupts during setup           */
    outb(COM1 + REG_LCR, 0x80);     /* DLAB on: program the baud divisor    */
    outb(COM1 + 0, 0x01);           /* divisor 1 -> 115200 baud             */
    outb(COM1 + 1, 0x00);
    outb(COM1 + REG_LCR, 0x03);     /* 8 data bits, no parity, 1 stop bit   */
    outb(COM1 + REG_FCR, 0xC7);     /* FIFOs on, cleared, 14-byte threshold */

    /* Loopback self-test: anything written must come straight back. */
    outb(COM1 + REG_MCR, 0x1E);
    outb(COM1 + REG_DATA, 0xAE);
    if (inb(COM1 + REG_DATA) != 0xAE) {
        present = false;
        return false;
    }
    outb(COM1 + REG_MCR, 0x0F);     /* normal mode: DTR, RTS, OUT1, OUT2 */
    present = true;
    return true;
}

bool serial_present(void) { return present; }

void serial_putc(char c)
{
    if (!present)
        return;
    for (int spin = 0; spin < 100000 && !(inb(COM1 + REG_LSR) & LSR_THR_EMPTY); spin++)
        cpu_pause();
    outb(COM1 + REG_DATA, (uint8_t)c);
}

void serial_write(const char *s, size_t len)
{
    for (size_t i = 0; i < len; i++) {
        if (s[i] == '\n')
            serial_putc('\r');
        serial_putc(s[i]);
    }
}

static void serial_irq(struct interrupt_frame *f)
{
    UNUSED(f);
    while (inb(COM1 + REG_LSR) & LSR_DATA_READY) {
        uint8_t b = inb(COM1 + REG_DATA);
        if (rx_callback)
            rx_callback(b);
    }
}

void serial_enable_rx(void (*on_byte)(uint8_t byte))
{
    if (!present)
        return;
    rx_callback = on_byte;
    irq_register(IRQ_COM1, serial_irq);
    outb(COM1 + REG_IER, 0x01);     /* interrupt on received data */
}
