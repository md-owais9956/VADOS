# Host-side unit tests for the kernel's freestanding library code.
# The kernel sources are compiled for the host and every symbol is prefixed
# with k_ (objcopy) so they cannot clash with the host C library.
.RECIPEPREFIX := >
BUILD  ?= ../../build/host-tests
CC     ?= gcc
CFLAGS := -O1 -g -Wall -Wextra -ffreestanding -fno-builtin -fno-stack-protector -I../../kernel/include
LIBSRC := ../../kernel/lib/kstring.c ../../kernel/lib/kprintf.c

all: $(BUILD)/test_lib
> @$(BUILD)/test_lib

$(BUILD)/klib.o: $(LIBSRC)
> @mkdir -p $(BUILD)
> @$(CC) $(CFLAGS) -c ../../kernel/lib/kstring.c -o $(BUILD)/kstring.o
> @$(CC) $(CFLAGS) -c ../../kernel/lib/kprintf.c -o $(BUILD)/kprintf.o
> @ld -r $(BUILD)/kstring.o $(BUILD)/kprintf.o -o $(BUILD)/klib_raw.o
> @objcopy --prefix-symbols=k_ $(BUILD)/klib_raw.o $@

$(BUILD)/test_lib: test_lib.c $(BUILD)/klib.o
> @$(CC) -O1 -g -Wall -Wextra $< $(BUILD)/klib.o -o $@

clean:
> @rm -rf $(BUILD)
