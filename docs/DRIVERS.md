# Drivers

All drivers are in `kernel/drivers/`. Each one logs what it found; a device that
is absent or fails its checks is reported as such and the rest of the system
continues without it. No driver fabricates data: everything shown by `lspci`,
`lsblk`, `ifconfig`, `fbinfo`, `cpuinfo` and the Core Monitor is read from the
hardware (or QEMU's emulation of it).

| Driver | File | Interface | Notes |
|---|---|---|---|
| Framebuffer | `framebuffer/fb.c`, `gfx.c` | Limine framebuffer | 32 bpp; channel order from Limine's masks, converted when not `0x00RRGGBB`; drawing primitives with clipping, alpha blending, polygons, bitmap fonts |
| Fonts | `framebuffer/font_data.c` | — | Terminus 8x16 regular/bold and 16x32 bold, converted from PSF by `tools/psf2c.py` (SIL OFL 1.1) |
| Keyboard | `keyboard/ps2kbd.c` | i8042, IRQ 1 | scan code set 1 (controller translation) with `0xE0` extended keys; US layout; Shift, Ctrl, Alt, Caps Lock, Super, F1–F12, arrows, Home/End/PgUp/PgDn/Ins/Del |
| Mouse | `mouse/ps2mouse.c` | i8042 aux, IRQ 12 | standard 3-byte packets, resynchronised on the always-set flag bit; adjustable speed; initialised with interrupts off so the keyboard handler cannot steal controller replies |
| Input routing | `keyboard/input.c` | — | delivers events to the console tty or, while it is visible, the desktop |
| Serial | `serial/serial.c` | 16550 COM1 `0x3F8`, IRQ 4 | 115200 8N1, FIFO, loopback self-test at init; carries the kernel log and the tty0 console (input and output) |
| Timer | `timer/pit.c` | PIT channel 0 | 1000 Hz tick, sleeps and timeouts; TSC calibration |
| Real-time clock | `rtc/rtc.c` | CMOS `0x70/0x71` | waits out update-in-progress before reading, BCD and 12-hour decoding |
| ACPI | `power/acpi.c` | RSDP from Limine | RSDT/XSDT, MADT (CPU count), FADT; `\_S5` sleep type found by pattern matching in the DSDT (no AML interpreter); power-off through PM1a/PM1b control |
| Reset | `power/acpi.c` | i8042 | CPU reset via the keyboard controller (`0xFE`), triple fault as fallback |
| PCI | `pci/pci.c` | config mechanism #1 | scans all buses/slots/functions (up to 64 devices), class and vendor names, BARs, IRQ line; enables I/O, memory and bus mastering for drivers |
| ATA | `storage/ata.c` | legacy IDE ports | IDENTIFY on the four positions, ATAPI skipped, LBA28/LBA48 PIO, polled with interrupts masked, model string and size reported |
| Block layer | `storage/blockdev.c` | — | device registry, per-device mutex, 128-sector write-through cache, read/write statistics |
| RTL8139 | `network/rtl8139.c` | PCI `10EC:8139`, I/O BAR, legacy IRQ | see [NETWORKING.md](NETWORKING.md) |
| PC speaker | `audio/pcspk.c` | PIT channel 2 + port `0x61` | square-wave tones; original motifs for startup, alert, click and shutdown played by an `audio-relay` thread; disabled unless enabled in settings (`beep` always plays) |
| `isa-debug-exit` | `power/acpi.c` (`power_debug_exit`) | port `0xF4` | QEMU-only: lets the self-test and panic handler report a result as QEMU's exit status |

## Hardware coverage

Tested on QEMU's `pc` machine (i440FX + PIIX3/4) with SeaBIOS. The UEFI path
(OVMF) is built into the same ISO. Real PCs need: a firmware framebuffer
(VBE/GOP), a PS/2 keyboard and mouse (or USB legacy emulation), an IDE/legacy
ATA disk for persistence and an RTL8139 for networking. There are no drivers
for USB, AHCI/SATA, NVMe, HD Audio, e1000/virtio, or the local APIC/IOAPIC
(the 8259 PIC is used).
