# Development status

Last updated: 2026-12-12 · version 0.9.0 "Executor"

This file records what works, how it was verified, what is known to be broken
or missing, and exactly how to resume work. A feature listed as *tested* was
exercised by a test that was actually run on the date above; anything else is
marked as such.

## Current state

All milestones M1–M11 are implemented and covered by automated tests. M12
(advanced features) is partial: see *Remaining tasks*. The last full test run
had **no failures**.

## Build status

| Item | Result |
|---|---|
| `make -j16 all test-isos` (GCC, WSL2 Ubuntu 24.04) | builds with no errors and no warnings (`-Wall -Wextra`) |
| Outputs | `build/vados.elf`, `build/vados.iso` (hybrid BIOS/UEFI), `build/disk.img` (64 MiB FAT32), `build/vados-{selftest,console,gui}.iso` |
| Clean build | verified two ways: a source copy with no `build/` builds all images with no warnings and its self-test image passes; a copy with `boot/limine` also removed builds `make all`, fetching Limine automatically |
| Source size | about 19 000 lines of C and assembly (kernel, GUI, user programs) |

## Test results (run 2026-12-12)

| Suite | Command | Result |
|---|---|---|
| Host unit tests (kernel string/format library) | `make test-unit` | **34 passed, 0 failed** |
| In-kernel self-test, SeaBIOS | `make selftest` | **64 passed, 0 failed** (QEMU exit 33) |
| In-kernel self-test, UEFI (OVMF) | `make selftest-uefi` | **64 passed, 0 failed** (QEMU exit 33) |
| QEMU integration suite (selftest + console + GUI) | `make test-integration` | **49 passed, 0 failed, 0 skipped** (266 s, TCG) |

Integration checks, all passing in the last run: self-test summary; boot to
the shell prompt; boot log free of errors/panics; `help`, `about`, `version`,
`meminfo`, `cpuinfo`, `uptime`, `echo`; `mkdir`/`cd`/`pwd`; redirection and
`cat`; `ls`; `rm`; error for a missing file; `history`; `ps`; `kill` refusing a
protected task; killing a background user process; ring-3 program with
arguments; ring-3 access to kernel memory kills only the offender; the shell
survives a crashing program; `sysinfo` via system calls; `ifconfig` (DHCP);
`ping` of the gateway; DNS over UDP; HTTP GET over the TCP client; writing to
the FAT32 disk; ACPI S5 shutdown (QEMU exit 0); host `mtools` reads the file;
`fsck.fat -n` is clean; the file survives a power cycle; `reboot`; desktop
boot with Terminal and Core Monitor; keyboard input to the GUI terminal;
Ctrl+Esc launcher; keyboard navigation in the launcher; Alt+F4; PS/2 pointer
movement; double-click on a desktop icon; dragging a window by its title bar;
System Configuration; Vader Mode toggle; settings saved to `/disk/VADOS.CFG`;
every application opens from the launcher; no kernel errors logged during
desktop use.

The DNS and HTTP checks need Internet access from the host. Without it they are
reported as **skipped**, not passed. In the run above the host was online and
both passed.

### Verified manually (not part of `make test`)

* The desktop image boots under UEFI (OVMF) and shows the Command Center
  (screendump checked, no `[ERR]` in the serial log).
* Screenshots in `docs/screenshots/` were produced by the integration run.

### Not verified

* **PC-speaker sound** is programmed through the PIT and port 0x61, but QEMU
  ran with `-audiodev none`, so nothing has been heard. The code path runs
  without errors; the sound itself has not been confirmed.
* **Real hardware**: only QEMU (TCG) has been used. KVM was not available in
  the WSL environment used for development.
* **q35 machine type**: boots, but its disk sits behind AHCI, for which there
  is no driver, so `/disk` is not mounted there. The supported machine is
  `-machine pc` (i440fx).

## Completed components

| Area | Components |
|---|---|
| Boot | Limine v9 hybrid ISO, boot menu (desktop, text console, Vader Mode, self-test), higher-half kernel, HHDM |
| CPU | GDT/TSS, IDT with all exceptions, 8259 PIC, PIT at 1 kHz, NX/SMEP/SMAP/WP enabled when the CPU supports them, CPUID/TSC calibration |
| Memory | bitmap physical allocator, 4-level paging with W^X, per-process address spaces, kernel heap, Imperial Core Monitor |
| Drivers | framebuffer console, PS/2 keyboard and mouse, COM1 serial, PIT, CMOS RTC, ACPI (MADT, FADT, S5), PCI enumeration, ATA PIO disks, RTL8139 network card, PC speaker |
| Processes | kernel threads and user processes, preemptive round-robin (10 ms), sleep/wake, wait queues, mutexes, semaphores, protected core tasks, service droids, Fleet Operations |
| Filesystems | VFS with mount points, ramfs, USTAR initrd, devfs, FAT32 read/write with long names, Imperial Archives |
| Shell | all required commands and more, history, `>`/`>>` redirection, `&` background jobs |
| User space | ring 3, `int 0x80` (25 calls), ELF64 loader, copy-from/to-user checks, fault isolation, `/bin` programs |
| Networking | Ethernet, ARP, IPv4, ICMP, UDP, DHCP, DNS, TCP client; `ifconfig`, `ping`, `arp`, `dns`, `dhcp`, `http`, `netstat`; Galactic Network app |
| GUI | compositor with damage tracking, window manager, desktop icons, taskbar, launcher, notifications, nine applications, Vader Mode, saved settings |
| Tests | host unit tests, in-kernel self-test, QEMU integration suite with keyboard/mouse injection |

## Failed tests

None in the last run (2026-12-12).

Fixed during the final stabilisation pass: the ACPI shutdown test failed
(QEMU exit status 1) because the isa-debug-exit fallback ran before QEMU
processed the queued S5 request. The kernel now waits about 500 ms after the
S5 write; the test passes with exit status 0.

## Known bugs and limitations

* No socket system calls: networking can be used from the kernel, the shell
  and the GUI, but not from ring-3 programs.
* TCP is client-only: no listening sockets, no congestion control, no
  out-of-order reassembly, no TIME_WAIT. One interface, no loopback, no IPv6.
* The DHCP lease is acquired at boot but never renewed. This does not matter
  under QEMU's 24-hour leases.
* `ping` to Internet hosts depends on the host allowing unprivileged ICMP;
  the gateway (10.0.2.2) always answers.
* Single CPU only (no APIC/SMP). Critical sections disable interrupts.
* No user accounts or file permissions. Shell commands run as kernel threads
  with full privilege; only `/bin` programs are sandboxed.
* No per-process resource limits (beyond a 1 GiB heap address range).
* `/dev/random` and TCP sequence numbers are not cryptographic.
* Windows cannot be resized by dragging, only maximised and restored. A
  maximised terminal keeps the 96×28 character grid it was created with.
* With many windows open, taskbar buttons shrink to a 40-pixel minimum and
  their titles are truncated.
* No clipboard or text selection. Resolution is fixed by `limine.conf`
  (1280×800).
* FAT32 only (no FAT12/16), no in-place rename (`mv` copies then deletes), no
  files over 4 GiB. Writes go straight to disk with no cache.
* Storage needs legacy IDE: no AHCI, NVMe or virtio drivers. Network needs an
  RTL8139.

## Remaining tasks

In priority order (also in [ROADMAP.md](ROADMAP.md)):

1. Socket system calls for UDP/TCP and a user-space `wget`.
2. TCP listen/accept and a small HTTP status server.
3. Window resizing and resizable terminal grids.
4. Pipes and `exec`.
5. Local APIC/IOAPIC, then SMP with spinlocks.
6. AHCI, virtio-blk, virtio-net, e1000.
7. Users and permissions.
8. Block cache, DHCP renewal.
9. Confirm PC-speaker output by ear, using `make run` with an audio backend.

## If work is interrupted: exact next commands

From Windows, open the WSL shell and run:

```bash
cd /mnt/z/Code/mainProjects/VADOS
make check-env                 # confirm qemu, xorriso, mtools, ovmf, ... are installed
make -j"$(nproc)" all test-isos
make test-unit                 # expect: 34 passed, 0 failed
make selftest                  # expect: SELFTEST: PASSED (64 checks)
make selftest-uefi             # expect: SELFTEST: PASSED (64 checks)
make test-integration          # expect: 49 passed, 0 failed (about 5 minutes)
make run                       # interactive desktop in a QEMU window
```

If a test fails, look at the serial logs in `build/` (`selftest.serial.log`,
`itest-*.serial.log`) and at `build/integration-results.txt`. To debug the
kernel, run `make debug` (QEMU waits for GDB on port 1234 and loads symbols
from `build/vados.elf`).
