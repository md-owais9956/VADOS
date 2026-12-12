/*
 * VADOS kernel linker script (x86_64, higher half).
 *
 * The kernel is linked at the top 2 GiB of the address space
 * (0xffffffff80000000), which is what -mcmodel=kernel requires. Each
 * permission class gets its own page-aligned PT_LOAD segment so that the
 * kernel can map text RX, rodata R and data/bss RW+NX.
 */
OUTPUT_FORMAT(elf64-x86-64)
OUTPUT_ARCH(i386:x86-64)
ENTRY(kernel_entry)

PHDRS
{
    text    PT_LOAD FLAGS((1 << 0) | (1 << 2)); /* R X */
    rodata  PT_LOAD FLAGS((1 << 2));            /* R   */
    data    PT_LOAD FLAGS((1 << 1) | (1 << 2)); /* R W */
}

SECTIONS
{
    . = 0xffffffff80000000;
    __kernel_start = .;

    __text_start = .;
    .text : {
        *(.text.entry)
        *(.text .text.*)
    } :text
    __text_end = .;

    . = ALIGN(CONSTANT(MAXPAGESIZE));
    __rodata_start = .;
    .rodata : {
        *(.rodata .rodata.*)
    } :rodata
    __rodata_end = .;

    . = ALIGN(CONSTANT(MAXPAGESIZE));
    __data_start = .;
    /* Limine scans for its request structures here; they must stay writable
     * because the bootloader fills in the response pointers. */
    .limine_requests : {
        KEEP(*(.limine_requests_start))
        KEEP(*(.limine_requests))
        KEEP(*(.limine_requests_end))
    } :data
    .data : {
        *(.data .data.*)
    } :data
    .bss : {
        __bss_start = .;
        *(.bss .bss.*)
        *(COMMON)
        __bss_end = .;
    } :data
    . = ALIGN(4096);
    __data_end = .;
    __kernel_end = .;

    /DISCARD/ : {
        *(.eh_frame*)
        *(.note .note.*)
        *(.comment)
    }
}
