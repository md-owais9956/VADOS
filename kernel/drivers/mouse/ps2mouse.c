/*
 * PS/2 mouse driver (i8042 auxiliary port, IRQ 12).
 *
 * Standard 3-byte packets: [flags][dx][dy] with 9-bit two's complement
 * movement (sign bits live in the flags byte). Packets are resynchronised on
 * bit 3 of the flags byte, which is always set.
 */
#include "input.h"
#include "cpu.h"
#include "interrupts.h"
#include "log.h"

#define PS2_DATA   0x60
#define PS2_STATUS 0x64
#define PS2_CMD    0x64

static uint8_t packet[3];
static int packet_idx;
static bool present;
static int speed_percent = 100;

void mouse_set_speed(int percent) { speed_percent = CLAMP(percent, 25, 400); }
int mouse_get_speed(void) { return speed_percent; }
bool mouse_present(void) { return present; }

static bool wait_write(void)
{
    for (int i = 0; i < 100000; i++) {
        if (!(inb(PS2_STATUS) & 0x02))
            return true;
        cpu_pause();
    }
    return false;
}

static bool wait_read(void)
{
    for (int i = 0; i < 100000; i++) {
        if (inb(PS2_STATUS) & 0x01)
            return true;
        cpu_pause();
    }
    return false;
}

static int mouse_cmd(uint8_t cmd)
{
    wait_write();
    outb(PS2_CMD, 0xD4);    /* next data byte goes to the auxiliary device */
    wait_write();
    outb(PS2_DATA, cmd);
    if (!wait_read())
        return -1;
    return inb(PS2_DATA);   /* 0xFA = ACK */
}

static void mouse_irq(struct interrupt_frame *f)
{
    UNUSED(f);
    uint8_t status = inb(PS2_STATUS);
    if (!(status & 0x20))   /* byte is not from the aux device */
        return;
    uint8_t b = inb(PS2_DATA);
    if (packet_idx == 0 && !(b & 0x08))
        return;             /* out of sync */
    packet[packet_idx++] = b;
    if (packet_idx < 3)
        return;
    packet_idx = 0;

    if (packet[0] & 0xC0)   /* overflow: discard */
        return;
    int dx = packet[1] - ((packet[0] & 0x10) ? 256 : 0);
    int dy = packet[2] - ((packet[0] & 0x20) ? 256 : 0);
    struct mouse_event ev = {
        .dx = dx * speed_percent / 100,
        .dy = -dy * speed_percent / 100,   /* PS/2 +y is up; screen +y is down */
        .wheel = 0,
        .buttons = packet[0] & 0x07,
    };
    input_mouse(&ev);
}

static bool mouse_init_locked(void)
{
    wait_write();
    outb(PS2_CMD, 0xA8);    /* enable auxiliary port */
    wait_write();
    outb(PS2_CMD, 0x20);    /* read controller config */
    if (!wait_read())
        return false;
    uint8_t cfg = inb(PS2_DATA);
    cfg |= 0x02;            /* IRQ12 enable */
    cfg &= (uint8_t)~0x20;  /* aux clock enable */
    wait_write();
    outb(PS2_CMD, 0x60);
    wait_write();
    outb(PS2_DATA, cfg);

    if (mouse_cmd(0xF6) != 0xFA)     /* set defaults */
        return false;
    if (mouse_cmd(0xF4) != 0xFA)     /* enable data reporting */
        return false;
    return true;
}

bool mouse_init(void)
{
    /* The controller handshake must not race the keyboard IRQ handler,
     * which would otherwise consume the response bytes. */
    uint64_t flags = irq_save();
    bool ok = mouse_init_locked();
    irq_restore(flags);
    if (!ok)
        return false;
    present = true;
    irq_register(IRQ_MOUSE, mouse_irq);
    klog_ok("MOUSE: PS/2 mouse online (IRQ 12)");
    return true;
}
