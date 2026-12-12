# VADOS build system (GNU Make).
#
#   make            kernel + userland + initrd + bootable ISO + FAT32 data disk
#   make run        boot in QEMU (window)            make run-serial  serial on stdio
#   make run-uefi   boot via OVMF (UEFI)             make debug       wait for GDB on :1234
#   make test       host unit tests + QEMU integration tests
#   make clean      remove build output (keeps the data disk)  make distclean
#
# Recipes use '>' instead of TAB (see .RECIPEPREFIX) so they survive editors
# that convert tabs.
.RECIPEPREFIX := >
SHELL := /bin/bash

CC      ?= gcc
LD      ?= ld
NASM    ?= nasm
PYTHON  ?= python3
QEMU    ?= qemu-system-x86_64

BUILD   := build
ISO     := $(BUILD)/vados.iso
KERNEL  := $(BUILD)/vados.elf
INITRD  := $(BUILD)/initrd.tar
DISK    := $(BUILD)/disk.img
LIMINE  := boot/limine

# ---------------------------------------------------------------------------
# Kernel compilation flags (explained in BUILD.md)
# ---------------------------------------------------------------------------
KCFLAGS := -std=gnu11 -O2 -g -pipe \
           -Wall -Wextra -Wno-unused-parameter -Wshadow -Wpointer-arith -Wvla \
           -ffreestanding -fno-stack-protector -fno-stack-check -fno-lto \
           -fno-PIC -fno-PIE -fno-omit-frame-pointer -fno-strict-aliasing \
           -m64 -march=x86-64 -mno-80387 -mno-mmx -mno-sse -mno-sse2 \
           -mno-red-zone -mcmodel=kernel -mgeneral-regs-only \
           -Ikernel/include -I$(LIMINE) -MMD -MP -Werror=implicit-function-declaration
KLDFLAGS := -nostdlib -static -z max-page-size=0x1000 -z noexecstack \
            --no-dynamic-linker -T linker.ld
NASMFLAGS := -f elf64 -g -F dwarf

KSRC_C   := $(shell find kernel gui -name '*.c' | sort)
KSRC_ASM := $(shell find kernel -name '*.asm' | sort)
KOBJ     := $(patsubst %.c,$(BUILD)/obj/%.o,$(KSRC_C)) \
            $(patsubst %.asm,$(BUILD)/obj/%.asm.o,$(KSRC_ASM))

.PHONY: selftest-uefi all kernel userland initrd iso disk run run-serial run-uefi run-headless \
        debug test test-unit test-integration test-isos selftest clean distclean check-env limine

all: iso disk

check-env:
> @bash scripts/check-env.sh

limine: $(LIMINE)/limine-bios.sys

$(LIMINE)/limine-bios.sys:
> @bash scripts/fetch-limine.sh

kernel: $(KERNEL)

$(BUILD)/obj/%.o: %.c | limine
> @mkdir -p $(dir $@)
> @echo "  CC      $<"
> @$(CC) $(KCFLAGS) -c $< -o $@

$(BUILD)/obj/%.asm.o: %.asm
> @mkdir -p $(dir $@)
> @echo "  NASM    $<"
> @$(NASM) $(NASMFLAGS) $< -o $@

# Two-pass link: pass 1 has an empty symbol table; its `nm` output becomes the
# real table. Text addresses do not move because the table lives in .rodata.
$(BUILD)/ksyms_empty.c:
> @mkdir -p $(BUILD)
> @printf '#include <stdint.h>\nstruct ksym { uint64_t addr; const char *name; };\nconst struct ksym ksym_table[1] = {{0, ""}};\nconst uint64_t ksym_count = 0;\n' > $@

$(BUILD)/ksyms_empty.o: $(BUILD)/ksyms_empty.c
> @$(CC) $(KCFLAGS) -c $< -o $@

$(BUILD)/kernel.pass1.elf: $(KOBJ) $(BUILD)/ksyms_empty.o linker.ld
> @echo "  LD      $@"
> @$(LD) $(KLDFLAGS) $(KOBJ) $(BUILD)/ksyms_empty.o -o $@

$(BUILD)/ksyms.c: $(BUILD)/kernel.pass1.elf tools/gensyms.py
> @nm -n $< > $(BUILD)/kernel.nm
> @$(PYTHON) tools/gensyms.py $(BUILD)/kernel.nm $@

$(BUILD)/ksyms.o: $(BUILD)/ksyms.c
> @$(CC) $(KCFLAGS) -c $< -o $@

$(KERNEL): $(KOBJ) $(BUILD)/ksyms.o linker.ld
> @echo "  LD      $@"
> @$(LD) $(KLDFLAGS) $(KOBJ) $(BUILD)/ksyms.o -o $@
> @$(PYTHON) tools/check_kernel.py $(BUILD)/kernel.pass1.elf $@

# ---------------------------------------------------------------------------
# Userland programs and the initial RAM disk
# ---------------------------------------------------------------------------
userland:
> @$(MAKE) --no-print-directory -C userland BUILD=$(abspath $(BUILD))/userland

$(INITRD): userland $(shell find initrd -type f 2>/dev/null)
> @rm -rf $(BUILD)/initrd_root
> @mkdir -p $(BUILD)/initrd_root/bin
> @cp -r initrd/. $(BUILD)/initrd_root/
> @cp $(BUILD)/userland/bin/* $(BUILD)/initrd_root/bin/
> @tar --format=ustar --owner=0 --group=0 -cf $@ -C $(BUILD)/initrd_root .
> @echo "  TAR     $@ ($$(ls $(BUILD)/initrd_root/bin | wc -l) programs)"

initrd: $(INITRD)

# ---------------------------------------------------------------------------
# Bootable hybrid BIOS/UEFI ISO
# ---------------------------------------------------------------------------
$(ISO): $(KERNEL) $(INITRD) boot/limine.conf scripts/make-iso.sh | limine
> @bash scripts/make-iso.sh $(KERNEL) $(INITRD) boot/limine.conf $@

iso: $(ISO)

# Unattended images for automated tests (no boot menu):
#   vados-selftest.iso  entry 4 "console selftest" - runs diagnostics, exits QEMU
#   vados-console.iso   entry 2 "console"          - text console, serial-driven tests
#   vados-gui.iso       entry 1 "gui"              - desktop, screenshot tests
TEST_ISOS := $(BUILD)/vados-selftest.iso $(BUILD)/vados-console.iso $(BUILD)/vados-gui.iso
$(BUILD)/vados-selftest.iso: $(KERNEL) $(INITRD) boot/limine.conf scripts/make-iso.sh | limine
> @bash scripts/make-iso.sh $(KERNEL) $(INITRD) boot/limine.conf $@ 4
$(BUILD)/vados-console.iso: $(KERNEL) $(INITRD) boot/limine.conf scripts/make-iso.sh | limine
> @bash scripts/make-iso.sh $(KERNEL) $(INITRD) boot/limine.conf $@ 2
$(BUILD)/vados-gui.iso: $(KERNEL) $(INITRD) boot/limine.conf scripts/make-iso.sh | limine
> @bash scripts/make-iso.sh $(KERNEL) $(INITRD) boot/limine.conf $@ 1

test-isos: $(TEST_ISOS)

# ---------------------------------------------------------------------------
# FAT32 data disk (persistent storage, mounted at /disk). Not rebuilt by
# `make` once it exists, so files written from VADOS survive rebuilds.
# ---------------------------------------------------------------------------
disk: $(DISK)

$(DISK):
> @bash scripts/make-disk.sh $@

# ---------------------------------------------------------------------------
# Running and testing
# ---------------------------------------------------------------------------
run: all
> @bash scripts/run.sh

run-serial: all
> @bash scripts/run.sh --serial

run-headless: all
> @bash scripts/run.sh --headless

run-uefi: all
> @bash scripts/run.sh --uefi

debug: all
> @bash scripts/debug.sh

test: test-unit test-integration

# Boot the self-test image headless; QEMU exits with 33 (pass) or 35 (fail).
selftest: $(BUILD)/vados-selftest.iso disk
> @bash scripts/run-selftest.sh $(BUILD)/vados-selftest.iso

selftest-uefi: $(BUILD)/vados-selftest.iso disk
> @SELFTEST_FIRMWARE=uefi bash scripts/run-selftest.sh $(BUILD)/vados-selftest.iso

test-unit:
> @$(MAKE) --no-print-directory -C tests/host

test-integration: all test-isos
> @$(PYTHON) tests/integration/run_tests.py

clean:
> @rm -rf $(BUILD)/obj $(BUILD)/userland $(BUILD)/iso_root $(BUILD)/initrd_root \
     $(BUILD)/*.elf $(BUILD)/*.o $(BUILD)/*.c $(BUILD)/*.nm $(ISO) $(INITRD) $(TEST_ISOS)
> @$(MAKE) --no-print-directory -C tests/host clean
> @echo "  CLEAN   (data disk $(DISK) kept; use 'make distclean' to remove it)"

distclean: clean
> @rm -rf $(BUILD)

-include $(KOBJ:.o=.d)
