#ifndef VADOS_PANIC_H
#define VADOS_PANIC_H

#include "types.h"

struct interrupt_frame;

NORETURN void panic(const char *fmt, ...) PRINTF_FMT(1, 2);
NORETURN void panic_exception(struct interrupt_frame *frame);

#define KASSERT(cond)                                                        \
    do {                                                                     \
        if (unlikely(!(cond)))                                               \
            panic("Assertion failed: %s (%s:%d)", #cond, __FILE__, __LINE__); \
    } while (0)

/* Kernel symbol lookup for diagnostics (generated at link time). */
const char *ksym_lookup(uint64_t addr, uint64_t *offset);

#endif
