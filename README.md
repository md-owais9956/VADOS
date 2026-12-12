<p align="center"><img src="docs/assets/vados-logo.svg" width="160" alt="VADOS emblem"></p>

# VADOS — Galactic Empire, Dark Side Edition

VADOS is a small x86_64 operating system written from scratch in C and assembly.
It is not a Linux distribution, a skin or a simulation: it boots on its own kernel
through the Limine bootloader and runs on QEMU (and, in principle, on PC hardware
with the same devices).

> **Fan project disclaimer.** VADOS is an unofficial, non-commercial fan project
> inspired by the *aesthetic* of a famous space-opera empire. It is not affiliated
> with or endorsed by Lucasfilm or Disney. It contains **no** copyrighted logos,
> film footage, music, sound recordings or artwork: the emblem, the UI, the sound
> motifs and all text are original. The bundled console font is Terminus (SIL OFL 1.1,
> see `docs/FONT_LICENSE.txt`).

![Imperial Command Center desktop](docs/screenshots/desktop.png)

## What works

All of the following runs on real code paths inside VADOS and is covered by the
automated tests (see [Testing](#testing)):

| Area | What is there |
|---|---|
| Boot | Limine (BIOS and UEFI hybrid ISO), higher-half kernel, boot menu with desktop / text console / Vader Mode / self-test entries |
| CPU | GDT + TSS (IST stacks for #DF, NMI, #MC), IDT with all 32 exceptions, 8259 PIC, PIT at 1 kHz, TSC calibration, NX / SMEP / SMAP / CR0.WP |
| Memory | Bitmap physical allocator, 4-level paging with the kernel's own page tables, W^X kernel sections, guard pages under kernel stacks, slab + large-object kernel heap with double-free detection |
| Processes | Kernel threads and ring-3 user processes, preemptive round-robin scheduler (10 ms slices), sleep, mutexes, semaphores, wait queues, kill (protected core tasks refuse it), zombie reaping |
| User mode | ELF64 loader, per-process address spaces, `int 0x80` system calls (25), validated user pointers (`copy_from_user` with SMAP), faults kill only the offending process |
| Filesystems | VFS with mounts, ramfs root, devfs (`/dev/null`, `zero`, `random`, `tty`, `kmsg`), USTAR initrd, **FAT32 read/write with long file names** on an IDE disk (persistent `/disk`) |
| Drivers | Framebuffer, PS/2 keyboard and mouse, COM1 serial (log + console), PIT, CMOS RTC, ACPI (MADT, S5 power-off, reset), PCI enumeration, ATA PIO (LBA28/48), RTL8139 Ethernet, PC speaker |
| Network | Ethernet, ARP, IPv4, ICMP echo (ping), UDP, DHCP client, DNS resolver, TCP client (handshake, data, FIN/RST, retransmission) |
| Shell | `[IMPERIAL@VADOS] >` with history, line editing, tab completion, quoting, `>` / `>>` redirection, `&` background jobs; 50+ commands |
| Desktop | Native framebuffer GUI: damage-tracked compositor, window manager (focus, move, minimise, maximise, close), taskbar, launcher, desktop icons, toast notifications, keyboard and mouse navigation |
| Apps | Imperial Terminal, Fleet Operations, Imperial Archives, Core Monitor, Droid Control, Galactic Network, Imperial Alerts, System Configuration, Text Editor |
| Theme | Imperial palette, **Vader Mode**, optional original PC-speaker sounds, settings persisted to `/disk/VADOS.CFG` |

What is **not** there (yet) is listed honestly in [DEVELOPMENT_STATUS.md](DEVELOPMENT_STATUS.md):
no SMP, no TCP listening sockets, no socket system calls for user programs,
no USB, no audio beyond the PC speaker, terminal windows do not resize their
character grid.

## Quick start (Windows 11 + WSL2 Ubuntu)

```bash
# inside WSL (Ubuntu 22.04/24.04), in the repository
sudo apt-get install -y build-essential nasm xorriso mtools dosfstools \
     qemu-system-x86 ovmf gdb python3 git
make check-env        # verifies the toolchain
make                  # kernel + user programs + initrd + ISO + data disk
make run              # QEMU window; pick an entry in the boot menu
```

Other ways to run it:

```bash
make run-serial       # window + serial console in this terminal
make run-headless     # no window, serial console only
make run-uefi         # boot through OVMF (UEFI) instead of SeaBIOS
make debug            # QEMU paused + GDB attached at kmain
make selftest         # unattended in-kernel diagnostics, exits with the result
make test             # host unit tests + full QEMU integration suite
```

Full instructions, compiler flags and troubleshooting are in [BUILD.md](BUILD.md).

## Using VADOS

The boot menu offers four entries:

1. **Imperial Command Center** — the desktop (default)
2. **Imperial Terminal** — full-screen text console
3. **Vader Mode** — the desktop in the darker Vader theme
4. **Self-Test** — runs the diagnostics and powers off

Desktop keys: `Super` or `Ctrl+Esc` opens the launcher, `Alt+Tab` cycles windows,
`Alt+F4` closes, `Alt+F10` maximises, `Ctrl+Alt+T` opens a terminal,
`Ctrl+Alt+F1` switches to the text console and `Ctrl+Alt+F7` (or the `gui`
command) returns. With no window focused the arrow keys and `Enter` drive the
desktop icons. Everything also works with the mouse.

The serial port always carries the system console, so the shell can be used from
a host terminal (`make run-serial`) even while the desktop is shown.

In the shell, `help` lists every command. A few to try:

```
about            meminfo -v        ps               ls -l /bin
hello world      faultkern         ifconfig         ping 10.0.2.2
dns example.com  http example.com  selftest         echo hi > /disk/NOTE.TXT
```

## Screenshots

| | |
|---|---|
| ![Launcher](docs/screenshots/launcher.png) | ![Fleet Operations](docs/screenshots/fleet.png) |
| ![Core Monitor](docs/screenshots/monitor.png) | ![Vader Mode](docs/screenshots/vader-mode.png) |
| ![Galactic Network](docs/screenshots/network.png) | ![Text Editor](docs/screenshots/editor.png) |

The screenshots are produced by the integration tests
(`python3 tests/integration/run_tests.py --screens docs/screenshots`).

## Testing

Three layers, all of which run real code:

* **Host unit tests** (`make test-unit`): the kernel's own string and formatting
  library compiled for the host.
* **In-kernel self-test** (`make selftest`, or `selftest` in the shell): 64 checks of
  the physical allocator, heap, paging, scheduler, preemption, locks, timers,
  ramfs, initrd, devfs, FAT32, ring-3 execution, system calls, memory isolation,
  privilege violations, ARP, ICMP and DNS.
* **Integration tests** (`make test-integration`): boots the ISO images in QEMU,
  drives the shell over the serial port and the desktop through QEMU's
  keyboard/mouse injection, checks persistence with the host's `mtools` and
  `fsck.fat`, and exercises shutdown and reboot.

Current results are recorded in [DEVELOPMENT_STATUS.md](DEVELOPMENT_STATUS.md).

## Repository layout

```
boot/            Limine configuration (Limine binaries are fetched by scripts/fetch-limine.sh)
kernel/          the kernel
  arch/x86_64/   boot entry, GDT/TSS, IDT/ISRs, PIC, paging, context switch
  memory/        physical allocator, virtual memory, kernel heap
  scheduler/     scheduler and synchronisation
  process/       processes, ELF loader, user-mode entry, service droids
  syscall/       system call dispatcher
  filesystem/    VFS, ramfs, devfs, initrd (USTAR), FAT32
  drivers/       framebuffer, keyboard, mouse, serial, timer, RTC, ACPI, PCI,
                 storage (ATA), network (RTL8139), audio (PC speaker)
  network/       Ethernet, ARP, IPv4, ICMP, UDP, DHCP, DNS, TCP
  tty/           terminal emulator, ttys, boot console
  shell/         the Imperial shell and its commands
  tests/         in-kernel self-test suite
gui/             Imperial Command Center: compositor, window manager, widgets,
                 themes, logo, applications
userland/        libvados (crt0, syscalls, libc subset) and the /bin programs
initrd/          files packed into the initial RAM disk
tests/           host unit tests and the QEMU integration runner
scripts/, tools/ build, run, debug and test helpers
docs/            design documents, screenshots, logo
```

## Documentation

[ARCHITECTURE.md](ARCHITECTURE.md) ·
[BUILD.md](BUILD.md) ·
[ROADMAP.md](ROADMAP.md) ·
[DEVELOPMENT_STATUS.md](DEVELOPMENT_STATUS.md) ·
[CHANGELOG.md](CHANGELOG.md) ·
[CONTRIBUTING.md](CONTRIBUTING.md) ·
[Boot process](docs/BOOT_PROCESS.md) ·
[Memory management](docs/MEMORY_MANAGEMENT.md) ·
[Interrupts](docs/INTERRUPTS.md) ·
[Scheduling](docs/PROCESS_SCHEDULING.md) ·
[Filesystems](docs/FILESYSTEM.md) ·
[System calls](docs/SYSTEM_CALLS.md) ·
[Networking](docs/NETWORKING.md) ·
[GUI](docs/GUI.md) ·
[Drivers](docs/DRIVERS.md) ·
[Security](docs/SECURITY.md)

## License

VADOS is released under the MIT License ([LICENSE](LICENSE)). Limine is
BSD-2-Clause (fetched at build time, its license is copied to `boot/limine/LICENSE`);
the Terminus font is SIL OFL 1.1.
