# Boot process

## Firmware to kernel

1. **Firmware** — SeaBIOS boots the ISO's El Torito image
   (`limine-bios-cd.bin`); OVMF boots `EFI/BOOT/BOOTX64.EFI` from the ISO's EFI
   partition. The same ISO works for both (`scripts/make-iso.sh`).
2. **Limine** reads `boot/limine/limine.conf` and shows the boot menu
   (branding "VADOS // IMPERIAL BOOT SEQUENCE", Imperial palette, 3 s timeout).
   Each entry loads the same kernel and initrd with a different command line:

   | Entry | `cmdline` |
   |---|---|
   | Imperial Command Center (desktop) | `gui` |
   | Imperial Terminal (text console) | `console` |
   | Vader Mode | `gui vader` |
   | Self-Test (diagnostics) | `console selftest` |

3. Limine loads `vados.elf` (ELF64, linked at `0xffffffff80000000`), maps it
   into the higher half, provides the requested framebuffer (1280x800), and
   jumps to `kernel_entry` in 64-bit long mode with paging enabled. Requests
   (`kernel/main.c`, base revision 3) ask for: framebuffer, memory map, HHDM
   offset, executable address, modules (the initrd), executable command line,
   bootloader info, firmware type and the ACPI RSDP.

## Kernel bring-up (`kmain`)

`kernel_entry` (`kernel/arch/x86_64/boot/entry.asm`) switches to the kernel's
32 KiB boot stack, clears the frame pointer and calls `kmain`. Each step logs to
COM1 and the screen; `[ OK ]` messages are only printed after the step
succeeded.

| Step | Code | Log |
|---|---|---|
| COM1 at 115200 8N1 with a loopback self-test | `serial_init` | `SERIAL LOGGING ONLINE` |
| Verify the Limine base revision, report loader and firmware | `kmain` | `BOOTLOADER INITIALIZED` |
| Report kernel physical/virtual address and size | `kmain` | `KERNEL LOADED` |
| Framebuffer (32 bpp RGB required) | `fb_init` | `FRAMEBUFFER INITIALIZED` |
| Physical memory bitmap from the memory map | `pmm_init` | `PMM: ... MiB usable` |
| GDT with kernel/user segments and TSS (IST stacks) | `gdt_init` | `GDT` |
| IDT, exception and IRQ stubs, PIC remap | `interrupts_init` | `IDT` / `PIC` |
| CPUID features; enable NX, SMEP, SMAP, WP | `cpu_init` | `CPU` |
| Own page tables: kernel sections W^X, HHDM, heap area; switch CR3 | `vmm_init` | `VMM` |
| Kernel heap | `heap_init` | `HEAP` |
| Vader theme when `vader` is on the command line | `theme_set_vader` | |
| Text console (back buffer, header, log replay) | `console_init` | `CONSOLE` |
| Idle task, run queue | `sched_init` | |
| PIT at 1 kHz | `timer_init` | `TIMER` |
| Interrupts on, TSC calibrated against the PIT | `cpu_sti`, `cpu_calibrate_tsc` | |
| PS/2 keyboard and mouse | `keyboard_init`, `mouse_init` | `KEYBOARD`, `MOUSE` |
| ACPI tables (RSDT/XSDT, FADT, MADT) | `acpi_init` | `ACPI` |
| VFS: ramfs `/`, devfs `/dev`, unpack the initrd | `vfs_init` ... `initrd_load` | `INITRD` |
| Services (below) | `services_start` | |
| | | `WELCOME TO THE DARK SIDE.` |
| Become the idle task | `sched_run_idle` | |

`services_start` (`kernel/services.c`):

1. process subsystem and the reaper thread;
2. `/tmp`;
3. PCI enumeration;
4. ATA disks, and the first FAT32 volume mounted at `/disk`;
5. PC-speaker audio thread (sound is off until enabled in settings);
6. network: RTL8139 probe, `net-rx` thread, DHCP in the background;
7. service droids (probe, sentry);
8. console render thread;
9. with `selftest`: the diagnostics thread, which powers QEMU off through
   `isa-debug-exit` with 0x10 (pass) or 0x11 (fail);
   otherwise the protected shell on tty0, and with `gui` the desktop.

If anything fatal happens (an exception in ring 0, a failed assertion) the
panic handler draws the "IMPERIAL ALERT" screen with the exception, registers,
the faulting address for page faults and a symbolic backtrace, writes the same
to COM1, and halts (or exits QEMU with status 7 when `isa-debug-exit` is present).

## Kernel command-line options

| Option | Effect |
|---|---|
| `gui` | start the desktop after boot |
| `console` | stay in the text console (default when `gui` is absent) |
| `vader` | start in Vader Mode |
| `selftest` | run the diagnostics instead of the shell and power off |
