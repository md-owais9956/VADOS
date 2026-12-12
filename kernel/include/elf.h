#ifndef VADOS_ELF_H
#define VADOS_ELF_H

#include "types.h"

struct address_space;

/* Validate and load a static ELF64 x86_64 executable into `as`.
 * On success stores the entry point and the first address past the highest
 * loaded segment (initial program break). Returns 0 or -errno. */
int elf_load(struct address_space *as, const void *image, size_t size,
             uint64_t *entry, uint64_t *brk);

#endif
