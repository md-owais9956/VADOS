/*
 * Central interrupt dispatcher.
 *
 *  vectors  0-31  CPU exceptions  -> user fault (kill task) or kernel panic
 *  vectors 32-47  PIC IRQ 0-15     -> registered driver handlers + EOI
 *  vector   0x80  system call      -> syscall_dispatch()
 *
 * After hardware IRQs the scheduler may preempt the interrupted task.
 */
#include "interrupts.h"
#include "cpu.h"
#include "log.h"
#include "panic.h"
#include "process.h"
#include "sched.h"
#include "syscall.h"

static irq_handler_t irq_handlers[16];
static uint64_t irq_counters[16];
static uint64_t exceptions_seen;
static uint64_t syscalls_seen;
static volatile int irq_depth;

static const char *const exception_names[32] = {
    "Divide Error", "Debug", "Non-Maskable Interrupt", "Breakpoint",
    "Overflow", "Bound Range Exceeded", "Invalid Opcode", "Device Not Available",
    "Double Fault", "Coprocessor Segment Overrun", "Invalid TSS", "Segment Not Present",
    "Stack-Segment Fault", "General Protection Fault", "Page Fault", "Reserved",
    "x87 Floating-Point Exception", "Alignment Check", "Machine Check", "SIMD Floating-Point Exception",
    "Virtualization Exception", "Control Protection Exception", "Reserved", "Reserved",
    "Reserved", "Reserved", "Reserved", "Reserved",
    "Hypervisor Injection Exception", "VMM Communication Exception", "Security Exception", "Reserved",
};

const char *exception_name(uint64_t vector)
{
    return vector < 32 ? exception_names[vector] : "Unknown";
}

void irq_register(uint8_t irq, irq_handler_t handler)
{
    if (irq >= 16)
        return;
    irq_handlers[irq] = handler;
    pic_unmask(irq);
}

void irq_unregister(uint8_t irq)
{
    if (irq >= 16)
        return;
    pic_mask(irq);
    irq_handlers[irq] = NULL;
}

uint64_t irq_count(uint8_t irq) { return irq < 16 ? irq_counters[irq] : 0; }
uint64_t exception_count(void) { return exceptions_seen; }
uint64_t syscall_count(void) { return syscalls_seen; }
bool in_interrupt(void) { return irq_depth > 0; }

static void handle_exception(struct interrupt_frame *f)
{
    exceptions_seen++;
    bool from_user = (f->cs & 3) == 3;

    if (from_user) {
        /* A user program faulted: report it and terminate only that program.
         * Kernel state is untouched, which is the point of privilege separation. */
        process_fault(f);
        /* not reached */
    }
    panic_exception(f);
}

void interrupt_dispatch(struct interrupt_frame *f)
{
    uint64_t vector = f->vector;

    if (vector < 32) {
        handle_exception(f);
    } else if (vector < 48) {
        uint8_t irq = (uint8_t)(vector - IRQ_BASE);
        if ((irq == 7 || irq == 15) && pic_is_spurious(irq))
            return;
        irq_depth++;
        irq_counters[irq]++;
        if (irq_handlers[irq])
            irq_handlers[irq](f);
        pic_eoi(irq);
        irq_depth--;
        /* Preempt the interrupted task if its time slice ran out or a
         * higher-urgency wake-up happened. Safe here: EOI is done and we are
         * on the interrupted task's own kernel stack. */
        sched_preempt_point();
    } else if (vector == SYSCALL_VECTOR) {
        syscalls_seen++;
        syscall_dispatch(f);
    } else {
        klog_warn("Unexpected interrupt vector %lu", vector);
    }

    /* About to return to ring 3: deliver pending terminations (kill). */
    if ((f->cs & 3) == 3)
        process_return_to_user_check();
}

void interrupts_init(void)
{
    pic_init();
    idt_init();
    klog_ok("PIC remapped to vectors 32-47; interrupt dispatcher online");
}
