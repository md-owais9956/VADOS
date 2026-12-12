#ifndef VADOS_SYSCALL_H
#define VADOS_SYSCALL_H

#include "types.h"

struct interrupt_frame;

void syscall_dispatch(struct interrupt_frame *f);
uint64_t syscall_invocations(uint32_t num);
uint64_t syscall_total(void);
const char *syscall_name(uint32_t num);

#endif
