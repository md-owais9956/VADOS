/*
 * ELF64 executable loader.
 *
 * Only statically linked ET_EXEC images for x86_64 are accepted. Every
 * PT_LOAD segment must lie entirely in the user half of the address space;
 * segments are mapped with the permissions the file requests (W only when
 * PF_W, executable only when PF_X) and file contents are copied through the
 * kernel's direct map, so SMAP never needs to be relaxed here.
 */
#include "elf.h"
#include "kstring.h"
#include "log.h"
#include "vmm.h"
#include "abi/vados_abi.h"

#define EI_NIDENT 16
#define ET_EXEC 2
#define EM_X86_64 62
#define PT_LOAD 1
#define PF_X 1
#define PF_W 2

struct elf64_ehdr {
    uint8_t  e_ident[EI_NIDENT];
    uint16_t e_type;
    uint16_t e_machine;
    uint32_t e_version;
    uint64_t e_entry;
    uint64_t e_phoff;
    uint64_t e_shoff;
    uint32_t e_flags;
    uint16_t e_ehsize;
    uint16_t e_phentsize;
    uint16_t e_phnum;
    uint16_t e_shentsize;
    uint16_t e_shnum;
    uint16_t e_shstrndx;
} PACKED;

struct elf64_phdr {
    uint32_t p_type;
    uint32_t p_flags;
    uint64_t p_offset;
    uint64_t p_vaddr;
    uint64_t p_paddr;
    uint64_t p_filesz;
    uint64_t p_memsz;
    uint64_t p_align;
} PACKED;

#define USER_LOAD_MIN 0x400000ULL

int elf_load(struct address_space *as, const void *image, size_t size,
             uint64_t *entry, uint64_t *brk)
{
    const struct elf64_ehdr *eh = image;
    if (size < sizeof(*eh) || memcmp(eh->e_ident, "\x7f" "ELF", 4) != 0)
        return -ENOEXEC;
    if (eh->e_ident[4] != 2 /* ELFCLASS64 */ || eh->e_ident[5] != 1 /* little endian */ ||
        eh->e_type != ET_EXEC || eh->e_machine != EM_X86_64 ||
        eh->e_phentsize != sizeof(struct elf64_phdr) || eh->e_phnum == 0 || eh->e_phnum > 32)
        return -ENOEXEC;
    if (eh->e_phoff > size || eh->e_phnum * sizeof(struct elf64_phdr) > size - eh->e_phoff)
        return -ENOEXEC;

    const struct elf64_phdr *ph = (const struct elf64_phdr *)((const uint8_t *)image + eh->e_phoff);
    uint64_t highest = 0;
    bool entry_ok = false;

    for (int i = 0; i < eh->e_phnum; i++) {
        const struct elf64_phdr *p = &ph[i];
        if (p->p_type != PT_LOAD || p->p_memsz == 0)
            continue;
        uint64_t end = p->p_vaddr + p->p_memsz;
        if (p->p_vaddr < USER_LOAD_MIN || end < p->p_vaddr || end > USER_HEAP_BASE ||
            p->p_filesz > p->p_memsz || p->p_offset > size || p->p_filesz > size - p->p_offset)
            return -ENOEXEC;

        uint64_t flags = 0;
        if (p->p_flags & PF_W)
            flags |= PTE_WRITE;
        if (!(p->p_flags & PF_X))
            flags |= PTE_NX;

        for (uint64_t v = ALIGN_DOWN(p->p_vaddr, PAGE_SIZE); v < end; v += PAGE_SIZE) {
            uint64_t phys;
            if (as_map_user_page(as, v, flags, &phys))
                continue;
            /* Page shared with a previous segment: widen its permissions. */
            uint64_t *pte = pt_lookup(as->pml4_phys, v, false, true);
            if (!pte)
                return -ENOMEM;
            if (flags & PTE_WRITE)
                *pte |= PTE_WRITE;
            if (!(flags & PTE_NX))
                *pte &= ~PTE_NX;
        }
        const uint8_t *src = (const uint8_t *)image + p->p_offset;
        for (uint64_t k = 0; k < p->p_filesz;) {
            uint64_t va = p->p_vaddr + k;
            uint64_t chunk = MIN(PAGE_SIZE - (va & (PAGE_SIZE - 1)), p->p_filesz - k);
            memcpy(as_user_to_kernel(as, va), src + k, chunk);
            k += chunk;
        }
        if (eh->e_entry >= p->p_vaddr && eh->e_entry < end && (p->p_flags & PF_X))
            entry_ok = true;
        highest = MAX(highest, end);
    }
    if (!entry_ok)
        return -ENOEXEC;
    *entry = eh->e_entry;
    *brk = ALIGN_UP(highest, PAGE_SIZE);
    return 0;
}
