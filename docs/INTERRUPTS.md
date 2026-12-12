# Interrupts and exceptions

## Descriptor tables

* **GDT** (`kernel/arch/x86_64/gdt/gdt.c`): null, kernel code `0x08`, kernel
  data `0x10`, user data `0x1B`, user code `0x23`, TSS `0x28` (16-byte system
  descriptor). The user data/code order matches what `sysret` would expect,
  although VADOS currently uses `int 0x80`.
* **TSS**: `RSP0` is updated on every context switch to the next thread's kernel
  stack top. Three IST stacks: IST1 double fault, IST2 NMI, IST3 machine check,
  so these are handled even when the current stack is broken.
* **IDT** (`kernel/arch/x86_64/idt/idt.c`): 256 interrupt gates. Vectors 0–31
  are CPU exceptions, 32–47 the remapped PIC IRQs, `0x80` the system call gate
  (DPL 3, so ring 3 may invoke it). Everything else points to a spurious handler.

## Entry path

`isr.asm` generates one stub per vector. Each pushes a dummy error code when the
CPU does not supply one, then the vector number, then all general-purpose
registers, and calls `interrupt_dispatch(struct interrupt_frame *)` in C. On
the way out it restores the registers and executes `iretq`. Because entry can
happen from ring 3, `swapgs` is not needed (VADOS does not use GS for per-CPU
data).

`interrupt_dispatch` (`kernel/arch/x86_64/interrupts/interrupts.c`):

* **Exceptions from ring 3** → `process_fault`: the process is terminated with
  exit status `128 + vector`, an "[IMPERIAL SECURITY]" line is written to its
  terminal and a notification is posted. Other processes and the kernel
  continue.
* **Exceptions in ring 0** → `panic_exception`: the Imperial Alert screen with
  the exception name, error code, all registers, CR2 and a diagnosis for page
  faults (not present / protection, read / write / execute, user / kernel), and
  a symbolic backtrace.
* **IRQs** → the registered handler, then EOI, then a preemption point:
  if the current thread used up its time slice (or a task woke up while the
  idle task was running) the scheduler switches before `iretq`.
* **`int 0x80`** → `syscall_dispatch`.
* Before returning to ring 3 the kernel checks for a pending kill
  (`process_return_to_user_check`), which is how user processes are terminated.

Counters for every IRQ, exceptions and system calls are shown by `irqstat` and
the Core Monitor.

## PIC and timer

* The two 8259As are remapped to 32–39 and 40–47; all lines start masked and
  are unmasked by `irq_register`. Spurious IRQ 7/15 are detected through the ISR
  register and not acknowledged.
* The PIT channel 0 runs at 1000 Hz (`kernel/drivers/timer/pit.c`); each tick
  advances the system time and drives the scheduler.
* The TSC is calibrated against the PIT at boot and used for fine-grained
  measurement (ping round-trip times).

| IRQ | Device |
|---|---|
| 0 | PIT |
| 1 | PS/2 keyboard |
| 4 | COM1 (receive) |
| 11 (typically) | RTL8139 (from PCI config space) |
| 12 | PS/2 mouse |
| 14/15 | ATA (masked: the driver polls with nIEN set) |
