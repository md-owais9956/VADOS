/* faultkern: tries to read kernel memory from ring 3. The page is mapped
 * supervisor-only, so the CPU raises a page fault and VADOS terminates this
 * process (and only this process). */
#include "vados.h"

int main(void)
{
    volatile uint64_t *kernel = (volatile uint64_t *)0xFFFFFFFF80000000ULL;
    printf("faultkern: attempting to read kernel memory at %p ...\n", (void *)kernel);
    uint64_t v = *kernel;
    printf("faultkern: SECURITY FAILURE - read %lx from kernel space\n", v);
    return 1;
}
