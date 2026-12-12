/*
 * 8253/8254 Programmable Interval Timer, channel 0, programmed as a rate
 * generator at 1 kHz on IRQ 0. This is the system heartbeat: uptime, sleep
 * deadlines and preemptive scheduling are all driven from here.
 */
#include "timer.h"
#include "cpu.h"
#include "interrupts.h"
#include "log.h"
#include "sched.h"

#define PIT_FREQ 1193182
#define PIT_CH0  0x40
#define PIT_CMD  0x43

static volatile uint64_t ticks;

static void timer_irq(struct interrupt_frame *f)
{
    UNUSED(f);
    ticks++;
    sched_timer_tick();
}

void timer_init(void)
{
    uint16_t divisor = (uint16_t)(PIT_FREQ / TIMER_HZ);
    outb(PIT_CMD, 0x34);            /* channel 0, lo/hi byte, mode 2 (rate generator) */
    outb(PIT_CH0, divisor & 0xFF);
    outb(PIT_CH0, divisor >> 8);
    irq_register(IRQ_TIMER, timer_irq);
    klog_ok("TIMER: PIT channel 0 at %d Hz (divisor %u) on IRQ 0", TIMER_HZ, divisor);
}

uint64_t timer_ticks(void) { return ticks; }
uint64_t timer_ms(void) { return ticks * 1000 / TIMER_HZ; }

void timer_busy_wait_ms(uint64_t ms)
{
    uint64_t target = ticks + ms * TIMER_HZ / 1000;
    while (ticks < target)
        cpu_hlt();
}
