# Roadmap

Status per milestone of the original plan. "Done" means implemented **and**
covered by automated tests; see [DEVELOPMENT_STATUS.md](DEVELOPMENT_STATUS.md)
for details and test results.

| # | Milestone | Status |
|---|---|---|
| M1 | Boot: Limine, higher-half kernel, serial + framebuffer output | done |
| M2 | GDT/TSS, IDT, exceptions, PIC, PIT | done |
| M3 | PMM, paging, kernel heap, Imperial Core Monitor (`meminfo`, app) | done |
| M4 | Drivers: framebuffer, keyboard, serial, timer, mouse, storage, audio | done (PC-speaker sound not audibly verified) |
| M5 | Kernel threads, preemptive scheduler, synchronisation, Fleet Operations | done |
| M6 | VFS, ramfs, initrd, persistent FAT32, Imperial Archives | done |
| M7 | Shell with the required commands and history | done |
| M8 | Ring 3, system calls, ELF loading, isolation | done |
| M9 | Networking: Ethernet, ARP, IPv4, ICMP, UDP, TCP client, DHCP, DNS | done for kernel/shell/GUI use; no user-space sockets, no TCP server |
| M10 | GUI: compositor, window manager, taskbar, launcher, nine apps | done |
| M11 | Vader Mode, original sounds | done |
| M12 | Advanced features | partial (see Next steps) |

## Next steps (in rough priority order)

1. **Socket system calls** (`socket/connect/send/recv/close` for UDP and TCP)
   so ring-3 programs can use the network; a user-space `wget`.
2. **TCP listening sockets** and a tiny HTTP status server.
3. **Window resizing** by dragging frames; resizable terminal grids.
4. **Pipes** (`cmd | cmd`) and `exec`-style process replacement.
5. **Local APIC + IOAPIC**, then **SMP** (requires replacing
   interrupt-disabling critical sections with spinlocks).
6. **AHCI** and **virtio-blk/virtio-net** drivers for modern virtual machines;
   **e1000**.
7. User accounts and file permissions on top of the VFS.
8. A write-back block cache with periodic flushing.
9. USB (xHCI) keyboard/mouse for real hardware without PS/2 emulation.

## Not planned

Running Linux/Windows binaries, a POSIX compatibility layer, 32-bit support.
