#ifndef VADOS_HEAP_H
#define VADOS_HEAP_H

#include "types.h"

void  heap_init(void);
void *kmalloc(size_t size);
void *kzalloc(size_t size);
void *kcalloc(size_t n, size_t size);
void *krealloc(void *ptr, size_t size);
void  kfree(void *ptr);
size_t kmalloc_usable_size(void *ptr);

struct heap_stats {
    uint64_t bytes_in_use;      /* sum of requested sizes currently allocated */
    uint64_t bytes_mapped;      /* pages backing the heap */
    uint64_t allocations;       /* total successful kmalloc calls */
    uint64_t frees;
    uint64_t live_objects;
    uint64_t failed;
    uint64_t slab_pages;
    uint64_t large_allocs;
};
void heap_get_stats(struct heap_stats *out);
/* Walk all slab pages and validate headers; returns number of problems. */
int heap_check(void);

#endif
