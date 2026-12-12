/* privop: attempts privileged instructions from ring 3. Each must raise a
 * general protection fault. Usage: privop [cli|hlt|io|cr3] */
#include "vados.h"

int main(int argc, char **argv)
{
    const char *op = argc > 1 ? argv[1] : "cli";
    printf("privop: executing privileged operation '%s' in ring 3 ...\n", op);
    if (strcmp(op, "hlt") == 0)
        __asm__ volatile("hlt");
    else if (strcmp(op, "io") == 0)
        __asm__ volatile("outb %%al, $0x80" : : "a"(0));
    else if (strcmp(op, "cr3") == 0) {
        uint64_t v;
        __asm__ volatile("mov %%cr3, %0" : "=r"(v));
    } else
        __asm__ volatile("cli");
    printf("privop: SECURITY FAILURE - privileged operation succeeded\n");
    return 1;
}
