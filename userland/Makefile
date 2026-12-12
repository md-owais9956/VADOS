# VADOS userland: libvados + programs, linked as static ELF64 executables at
# 0x400000 (see user.ld). Built with the host GCC in freestanding mode.
.RECIPEPREFIX := >

CC    ?= gcc
LD    ?= ld
NASM  ?= nasm
BUILD ?= ../build/userland

UCFLAGS := -std=gnu11 -O2 -g -Wall -Wextra -Wno-unused-parameter \
           -ffreestanding -fno-stack-protector -fno-PIC -fno-PIE -fno-builtin \
           -m64 -march=x86-64 -mgeneral-regs-only -mno-red-zone \
           -Ilibraries/libvados -I../kernel/include/abi -I../kernel/include
ULDFLAGS := -nostdlib -static -z max-page-size=0x1000 -z noexecstack -T user.ld

LIB_OBJ := $(BUILD)/lib/crt0.o $(BUILD)/lib/syscalls.o $(BUILD)/lib/libc.o $(BUILD)/lib/kprintf.o
PROGS   := $(patsubst programs/%.c,$(BUILD)/bin/%,$(wildcard programs/*.c))

all: $(PROGS)

$(BUILD)/lib/crt0.o: libraries/libvados/crt0.asm
> @mkdir -p $(dir $@)
> @$(NASM) -f elf64 $< -o $@

$(BUILD)/lib/%.o: libraries/libvados/%.c libraries/libvados/vados.h ../kernel/include/abi/vados_abi.h
> @mkdir -p $(dir $@)
> @$(CC) $(UCFLAGS) -c $< -o $@

$(BUILD)/lib/kprintf.o: ../kernel/lib/kprintf.c
> @mkdir -p $(dir $@)
> @$(CC) $(UCFLAGS) -c $< -o $@

$(BUILD)/obj/%.o: programs/%.c libraries/libvados/vados.h
> @mkdir -p $(dir $@)
> @$(CC) $(UCFLAGS) -c $< -o $@

$(BUILD)/bin/%: $(BUILD)/obj/%.o $(LIB_OBJ) user.ld
> @mkdir -p $(dir $@)
> @echo "  USER    $(notdir $@)"
> @$(LD) $(ULDFLAGS) $(LIB_OBJ) $< -o $@

.PHONY: all
.SECONDARY:
