# Building and running VADOS

## Supported host

Development and all testing happened on **Windows 11 + WSL2 (Ubuntu 24.04)**
with the repository on a Windows drive (`/mnt/z/...`). Any x86_64 Linux with the
same packages works the same way. Everything runs inside WSL; nothing is needed
on the Windows side except an editor (VS Code with the WSL extension works well).

### Packages

```bash
sudo apt-get update
sudo apt-get install -y build-essential nasm xorriso mtools dosfstools \
     qemu-system-x86 ovmf gdb python3 git
```

| Tool | Used for |
|---|---|
| `gcc` (13.x tested), `ld`, `objcopy`, `nm` | kernel, user programs, symbol table |
| `nasm` | assembly sources (`*.asm`) |
| `git` | fetching Limine (once) |
| `xorriso` | hybrid BIOS/UEFI ISO images |
| `mtools`, `dosfstools` | creating and checking the FAT32 data disk |
| `qemu-system-x86_64` | running and testing |
| `ovmf` | UEFI firmware for `make run-uefi` |
| `gdb` | `make debug` |
| `python3` | build helpers (font conversion, symbol table, checks) and tests |

`make check-env` reports which of these are missing.

The kernel is built with the host GCC in freestanding mode; a cross-compiler is
not required because the target (x86_64 ELF, System V ABI) matches the host and
every host-specific default is switched off by the flags below.

## Build

```bash
make            # = make all: kernel, user programs, initrd, build/vados.iso, build/disk.img
make kernel     # just build/vados.elf
make test-isos  # unattended images used by the tests (no boot menu)
make clean      # remove build products but keep the data disk
make distclean  # remove build/ completely (including the data disk)
```

The first build runs `scripts/fetch-limine.sh`, which clones the Limine
`v9.x-binary` branch into `~/.cache/vados/` (cloning directly onto a Windows
drive from WSL can stall) and copies the boot files and `limine.h` into
`boot/limine/`.

Outputs in `build/`:

| File | Contents |
|---|---|
| `vados.elf` | the kernel (higher half, with an embedded symbol table) |
| `initrd.tar` | USTAR archive: `/bin` programs, `/etc`, `/docs` |
| `vados.iso` | hybrid ISO: BIOS (El Torito + MBR) and UEFI, Limine boot menu |
| `disk.img` | 64 MiB FAT32 data disk, mounted at `/disk`; created once and never overwritten by `make` so your files survive rebuilds |
| `vados-{selftest,console,gui}.iso` | test images that boot one entry immediately |

### How the kernel is linked

1. All C and assembly objects are linked once with an empty symbol table
   (`kernel.pass1.elf`).
2. `nm` output of pass 1 is turned into `ksyms.c` by `tools/gensyms.py`.
3. The final link adds the real symbol table. Because the table lives in
   `.rodata`, which is placed after `.text`, code addresses do not move;
   `tools/check_kernel.py` verifies that `.text` is byte-identical between the
   two passes, that the entry point is in `.text`, and that everything is in
   the higher half.

The symbol table lets the panic screen print a symbolic backtrace.

### Compiler flags (kernel)

| Flag | Why |
|---|---|
| `-ffreestanding` | No hosted C library: `main` is not special and `printf`, `memcpy`, etc. are not assumed to exist (VADOS provides its own in `kernel/lib`). |
| `-fno-stack-protector`, `-fno-stack-check` | Stack canaries need `__stack_chk_guard` / TLS from a C runtime that does not exist in the kernel. |
| `-mno-red-zone` | The System V ABI lets leaf functions use 128 bytes below `rsp`. Interrupts arrive on the same kernel stack and the CPU pushes the interrupt frame right there, which would corrupt that data. |
| `-mcmodel=kernel` | The kernel runs at `0xffffffff80000000`, in the top 2 GiB; this model generates sign-extended 32-bit absolute addresses that are valid there. |
| `-mno-80387 -mno-mmx -mno-sse -mno-sse2 -mgeneral-regs-only` | The kernel does not save FPU/SSE state on interrupts or context switches, so the compiler must never use those registers. |
| `-fno-PIC -fno-PIE` | The kernel is linked at a fixed address; position-independent code would need a GOT and relocation processing. |
| `-fno-omit-frame-pointer` | Keeps `rbp` chains so the panic handler can walk the stack. |
| `-nostdlib` (link) | No host start files or libraries. |
| `-fno-strict-aliasing` | Kernel code reinterprets memory (packet headers, page tables, on-disk structures); this keeps such casts well-defined. |
| `-fno-lto` | Link-time optimisation would interfere with the two-pass link and the fixed section layout. |
| `-Wall -Wextra -Wshadow -Wpointer-arith -Wvla` | Warnings that catch real kernel bugs; the build is warning-free. (`-Wno-unused-parameter` because callback signatures often ignore arguments.) |
| `-Werror=implicit-function-declaration` | A missing prototype is always a bug in freestanding code. |
| `-O2 -g` | Optimised, with debug info for GDB. |
| `-MMD -MP` | Header dependency tracking. |

The linker script (`linker.ld`) places `.text` (R-X), `.rodata` (R--) and
`.data`/`.bss` (RW-) in separate, page-aligned program headers; the kernel maps
them with exactly those permissions (W^X).

User programs (`userland/`) are compiled with the same freestanding flags but
the default code model, linked at `0x400000` against `libvados` (crt0, system
call stubs, a small libc).

## Run

```bash
make run              # QEMU window (graphical console), serial log in build/serial.log
make run-serial       # QEMU window + serial console on the terminal
make run-headless     # serial console only
make run-uefi         # OVMF firmware instead of SeaBIOS
bash scripts/run.sh --no-net      # without the network card
bash scripts/run.sh -- -m 1G      # extra QEMU arguments after --
```

The QEMU machine: `pc` (i440FX), 512 MiB RAM, `-cpu max`, the ISO as CD-ROM,
`build/disk.img` as the first IDE disk, an RTL8139 on QEMU user networking
(DHCP, gateway `10.0.2.2`, DNS `10.0.2.3`), the PC speaker, and an
`isa-debug-exit` device used by the self-test.

### KVM under WSL

The scripts use KVM automatically when `/dev/kvm` is readable and writable.
On a default WSL2 install `/dev/kvm` exists but belongs to the `kvm` group, so
QEMU falls back to TCG (software emulation, slower but fully functional; every
result in this repository was obtained with TCG). To enable KVM:

```bash
sudo usermod -aG kvm $USER     # then restart WSL: wsl --shutdown (from Windows)
```

## Debug

```bash
make debug
```

starts QEMU paused with a GDB server (`-s -S`) and launches GDB with
`build/vados.elf` loaded and a breakpoint on `kmain`. Useful commands:
`info registers`, `x/16gx $rsp`, `bt`, `layout src`.

The serial log (`build/serial.log` for `make run`) contains every kernel log
record with a timestamp. On a kernel panic the screen shows the
"IMPERIAL ALERT" page with registers, the faulting address and a symbolic
backtrace; the same text goes to the serial port.

## Test

```bash
make test-unit          # host unit tests of the kernel library
make selftest           # in-kernel diagnostics in QEMU; exit status 0 = pass
make selftest-uefi      # the same, booted through OVMF (UEFI) instead of SeaBIOS
make test-integration   # all QEMU integration tests (about 5 minutes on TCG)
make test               # unit + integration
python3 tests/integration/run_tests.py console   # one suite: selftest | console | gui
python3 tests/integration/run_tests.py --screens docs/screenshots   # also save screenshots
```

Integration tests use copies of the data disk (`build/itest-*-disk.img`), never
your `build/disk.img`. Serial logs of each run are kept in `build/itest-*.serial.log`
and a summary in `build/integration-results.txt`.

## Troubleshooting

* **`make` hangs fetching Limine** — check network access from WSL; the clone
  goes to `~/.cache/vados/limine-v9.x-binary`. Delete that directory to retry.
* **QEMU window does not appear** — WSLg is required for `make run`; use
  `make run-headless` otherwise.
* **No network inside VADOS** — `ifconfig` shows the state. DHCP needs QEMU
  user networking (`-netdev user`); `ping` to Internet hosts additionally needs
  the host to allow unprivileged ICMP, but the gateway `10.0.2.2` always answers.
* **`/disk` missing** — the disk image is attached as the first IDE disk; if you
  deleted `build/disk.img`, `make disk` recreates it (empty).
