# Memory management

## Physical memory (`kernel/memory/physical/pmm.c`)

* One bit per 4 KiB frame over the range covered by the Limine memory map; the
  bitmap itself is placed in the first usable region large enough for it.
* Only `USABLE` regions are free initially. Bootloader-reclaimable memory,
  the kernel, modules, ACPI and framebuffer memory stay reserved.
* `pmm_alloc_page` uses a next-fit hint; `pmm_alloc_contiguous(n, max_phys)`
  finds `n` consecutive frames below a limit (DMA buffers for the RTL8139 must be
  below 4 GiB).
* Statistics (total, free, used, calls, failures) feed `meminfo` and the Core
  Monitor.

## Virtual memory (`kernel/memory/virtual/vmm.c`, `kernel/arch/x86_64/paging/paging.c`)

The kernel replaces Limine's page tables with its own:

| Range | Mapping | Permissions |
|---|---|---|
| `0x0000000000000000 – 0x00007FFFFFFFFFFF` | per-process user space | user |
| `HHDM offset + phys` | all physical memory (2 MiB pages) | RW, NX, supervisor |
| `0xFFFFC00000000000` (64 GiB window) | kernel heap and kernel stacks | RW, NX, supervisor |
| `0xFFFFFFFF80000000 +` | kernel image: `.text` R-X, `.rodata` R--, `.data/.bss` RW- | supervisor |

* All 256 PML4 entries of the upper half are allocated at boot. A new address
  space copies them, so kernel mappings added later are visible everywhere
  without synchronising page tables.
* Kernel pages are allocated from a virtual range with a free-range table;
  `vmm_alloc_kernel_pages` maps fresh frames, `vmm_free_kernel_pages` unmaps them
  and invalidates the TLB entries.
* Kernel stacks are 4 pages plus one **unmapped guard page** below; a stack
  overflow therefore faults instead of corrupting memory.
* MMIO and ACPI tables outside RAM are added to the HHDM on demand
  (`vmm_ensure_hhdm`, uncached for MMIO).

CPU protections enabled at boot: **NX** (EFER.NXE), **SMEP**, **SMAP**
(CR4), **WP** (CR0). With SMAP the kernel cannot touch user memory except
inside `copy_from_user`/`copy_to_user`/`strncpy_from_user`, which validate the
range by walking the page tables (present, user, writable as required) and use
`stac`/`clac` around the copy.

## User address spaces

* `as_create` allocates a PML4 and copies the kernel half.
* The ELF loader maps each `PT_LOAD` segment page by page with the segment's
  permissions (writable only when `PF_W`, executable only when `PF_X`).
* Stack: 16 pages ending at `0x7FFFFFFFE000`, `argc/argv` copied on top.
* Heap: `sbrk` grows from `0x40000000` up to `0x80000000`; pages are zeroed.
* `as_destroy` frees every user frame and every page-table page of the lower
  half (the self-test checks that the free-frame count is restored).

## Kernel heap (`kernel/memory/heap/heap.c`)

* Slab classes of 16, 32, 64, 128, 256, 512, 1024 and 2048 bytes; each slab
  page carries a header with a magic value, the class and a free list.
* Larger requests get whole pages with a 32-byte header recording the size.
* Freed objects are poisoned; freeing an object twice, a pointer outside the
  heap, or a pointer into the middle of an object triggers a kernel panic that
  names the pointer (the panic screen's backtrace shows the caller).
* `heap_check` walks all slab pages and validates headers and free lists (used
  by the self-test). `meminfo -v` shows per-class usage.
