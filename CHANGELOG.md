# Changelog

All notable changes. Versions follow `MAJOR.MINOR.PATCH`; codenames are
Imperial ranks and ships.

## 0.9.0 "Executor" — 2026-12-12

First complete release: every milestone of the original plan is implemented
and covered by automated tests (see DEVELOPMENT_STATUS.md for exceptions).

### Added
* **Boot**: Limine v9 hybrid BIOS/UEFI ISO, boot menu with desktop, text
  console, Vader Mode and self-test entries; unattended test images.
* **Kernel core**: GDT/TSS with IST stacks, IDT, PIC, PIT, TSC calibration,
  NX/SMEP/SMAP/WP, own page tables with W^X, guard-paged kernel stacks, slab heap
  with double-free detection, panic screen with symbolic backtraces.
* **Processes**: kernel threads, ring-3 processes from ELF64, preemptive
  round-robin scheduling, mutexes, semaphores, wait queues, protected core
  tasks, reaper, service droids.
* **System calls**: 25 calls via `int 0x80` with validated user pointers;
  `libvados` with a small libc; 13 programs in `/bin`.
* **Filesystems**: VFS, ramfs, devfs, USTAR initrd, FAT32 read/write with long
  file names on an ATA disk mounted at `/disk`.
* **Drivers**: framebuffer, PS/2 keyboard and mouse, COM1, RTC, ACPI power-off
  and reset, PCI, ATA PIO, RTL8139, PC speaker.
* **Network**: Ethernet, ARP, IPv4, ICMP, UDP, DHCP, DNS, TCP client; shell
  commands `ifconfig`, `ping`, `arp`, `dns`, `dhcp`, `http`, `netstat`.
* **Shell**: 52 commands, history, editing, completion, redirection,
  background jobs, serial console.
* **Imperial Command Center**: compositor with damage tracking, window
  manager, taskbar, launcher, toasts, desktop icons; Terminal, Fleet
  Operations, Imperial Archives, Core Monitor, Droid Control, Galactic Network,
  Imperial Alerts, System Configuration, Text Editor; Vader Mode; settings in
  `/disk/VADOS.CFG`; `gui windows` diagnostics.
* **Tests**: host unit tests of the kernel library, a 64-check in-kernel
  self-test (run under BIOS and UEFI), and a QEMU integration suite driving the serial shell and the
  desktop (keyboard and mouse injection), verifying FAT32 persistence with
  `mtools`/`fsck.fat`, shutdown and reboot.
* **Documentation**: README, architecture, build guide (compiler flags),
  roadmap, status, design documents for every subsystem, original SVG emblem,
  screenshots.

### Fixed during stabilisation
* PS/2 mouse detection raced with the keyboard IRQ handler at boot.
* `ps`-style output parsing in tests broke on ANSI sequences split across reads.
* Window-open animation could leave its outline on screen under slow emulation.
* Taskbar dropped window buttons when more than three windows were open.
* `beep march` was unreachable.
* The `kill` system call could target kernel threads; it now only accepts user
  processes.
* ACPI power-off raced with the emulator fallbacks: QEMU queues the S5 request,
  so the isa-debug-exit fallback could end the VM first with status 1. The
  kernel now waits ~500 ms after the S5 write before trying fallbacks.
