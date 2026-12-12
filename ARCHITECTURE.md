# VADOS architecture

VADOS is a monolithic, single-CPU, preemptive kernel for x86_64. Device
drivers, filesystems, the network stack, the shell and the desktop all run in
ring 0 as kernel threads; ordinary programs run in ring 3 in their own address
spaces and reach the kernel through `int 0x80`.

```
 ring 3   /bin/hello  /bin/ls  /bin/memtest ...      (ELF64, libvados)
 ─────────────────────────── int 0x80 ───────────────────────────────
 ring 0   syscall dispatcher ── VFS ── ramfs / devfs / initrd / FAT32
             │                   │
          processes ── scheduler ── sync (mutex, semaphore, wait queues)
             │
          kernel threads: shell(s), command-center (GUI), console-render,
                          net-rx, droid-reaper, audio-relay, service droids
             │
          network: netif ─ Ethernet ─ ARP / IPv4 ─ ICMP / UDP / TCP ─ DHCP / DNS
             │
          drivers: fb, PS/2 kbd+mouse, serial, PIT, RTC, ACPI, PCI, ATA, RTL8139, speaker
             │
          arch: GDT/TSS, IDT/ISRs, PIC, paging, context switch, user entry
             │
          memory: PMM (bitmap) ─ VMM (page tables, HHDM, kernel heap VA) ─ kmalloc
 ─────────────────────────── Limine boot protocol ───────────────────
```

## Boot

Limine loads `vados.elf` at its higher-half link address and the initrd as a
module, sets up a framebuffer and enters `kernel_entry` (`kernel/arch/x86_64/boot/entry.asm`)
in long mode. `kmain` (`kernel/main.c`) then brings the system up in a fixed
order, logging each step and reporting success only when the step succeeded.
See [docs/BOOT_PROCESS.md](docs/BOOT_PROCESS.md).

## Memory

* **Physical**: a bitmap over all usable RAM from the Limine memory map
  (`kernel/memory/physical/pmm.c`), with contiguous allocation below a limit
  for DMA (RTL8139).
* **Virtual**: VADOS builds its own PML4 (`kernel/memory/virtual/vmm.c`): the
  kernel image with per-section permissions (W^X), the higher-half direct map
  (HHDM) of physical memory using 2 MiB NX pages, and a kernel heap region at
  `0xFFFFC00000000000`. All 256 upper PML4 entries are pre-allocated so every
  user address space shares the kernel half by copying those entries.
* **Heap**: `kmalloc` (`kernel/memory/heap/heap.c`) has slab classes from 16 to
  2048 bytes and page-granular large allocations; frees are poisoned and
  double frees detected.
* **User**: each process has its own PML4; the ELF image, a 16-page stack below
  `0x7FFFFFFFE000` and an `sbrk` heap from `0x40000000`.

Details: [docs/MEMORY_MANAGEMENT.md](docs/MEMORY_MANAGEMENT.md).

## Interrupts and time

The 8259 PIC is remapped to vectors 32–47, the PIT runs at 1000 Hz. CPU
exceptions from ring 3 terminate the process with status `128 + vector` and an
"IMPERIAL SECURITY" message; exceptions in ring 0 produce the panic screen.
IRQ handlers acknowledge the PIC and, on return, may preempt the interrupted
thread. See [docs/INTERRUPTS.md](docs/INTERRUPTS.md).

## Processes and scheduling

A `struct process` is either a kernel thread or a user process (kernel thread
plus an address space). The scheduler (`kernel/scheduler/sched.c`) is
round-robin with 10 ms slices; preemption happens on the timer IRQ and on
return from other IRQs. The boot context becomes the idle task (pid 0).
Kernel stacks are 16 KiB with an unmapped guard page below them. Exited
processes become zombies until their parent waits for them or, when detached,
until the reaper thread frees them. See [docs/PROCESS_SCHEDULING.md](docs/PROCESS_SCHEDULING.md).

Concurrency model: one CPU. Short critical sections disable interrupts
(`irq_save`/`irq_restore`); longer ones use sleeping mutexes. Data shared with
IRQ handlers is only touched with interrupts disabled.

## Filesystems

The VFS (`kernel/filesystem/vfs.c`) resolves normalised absolute paths against
a mount table (longest prefix wins) and dispatches to vnode operations:

| Mount | Filesystem |
|---|---|
| `/` | ramfs (the initrd is unpacked into it) |
| `/dev` | devfs |
| `/disk` | FAT32 on the first ATA disk, when present |

See [docs/FILESYSTEM.md](docs/FILESYSTEM.md).

## System calls

25 calls (`kernel/include/abi/vados_abi.h`), arguments in `rdi, rsi, rdx, r10,
r8, r9`, number in `rax`, result in `rax` (negative errno on failure). Every
user pointer is validated against the current page tables before use. See
[docs/SYSTEM_CALLS.md](docs/SYSTEM_CALLS.md).

## Terminals, console and shell

`struct term` is a character grid with a small ANSI subset; `struct tty` adds
an input queue, line discipline and the foreground process (Ctrl+C). The boot
console (tty0) renders a term onto the framebuffer with the Imperial header and
footer and mirrors output to COM1; bytes received on COM1 are fed to tty0, so
the system can be driven over the serial line. The shell (`kernel/shell/`) is a
kernel thread per tty; programs from `/bin` run as user processes attached to
the same tty.

## Desktop

The Imperial Command Center (`gui/`) is a kernel thread that owns the
framebuffer while it is visible. Each window has a backing surface; apps repaint
their surface when marked dirty, and the compositor redraws only damaged screen
rectangles (wallpaper, window frames and surfaces, taskbar, launcher, toasts,
cursor) into a back buffer before copying them to the framebuffer. Keyboard and
mouse events arrive from the IRQ handlers through an event ring. See
[docs/GUI.md](docs/GUI.md).

## Networking

A single interface (RTL8139). Received frames are copied out of the NIC's ring
in the IRQ handler and processed by the `net-rx` thread; senders build packets
in their own context. See [docs/NETWORKING.md](docs/NETWORKING.md).

## Source map

| Directory | Contents |
|---|---|
| `kernel/arch/x86_64` | entry, GDT/TSS, IDT, ISR stubs, PIC, paging primitives, context switch |
| `kernel/memory` | PMM, VMM, heap |
| `kernel/scheduler`, `kernel/process`, `kernel/syscall` | tasks, ELF, syscalls, droids |
| `kernel/filesystem` | VFS, ramfs, devfs, initrd, FAT32 |
| `kernel/drivers` | all device drivers |
| `kernel/network` | protocol stack |
| `kernel/tty`, `kernel/shell` | terminals, console, shell |
| `kernel/logging`, `kernel/lib` | log ring, notifications, panic, string/format library |
| `kernel/tests` | in-kernel self-test |
| `gui/` | compositor, window manager, widgets, themes, applications |
| `userland/` | libvados and user programs |
