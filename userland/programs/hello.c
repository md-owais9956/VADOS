/* hello: the first ring-3 program. Prints its identity via system calls. */
#include "vados.h"

int main(int argc, char **argv)
{
    printf("\x1b[31m>>\x1b[0m Greetings from user space. This is %s, pid %d (parent %d).\n",
           argc > 0 ? argv[0] : "hello", getpid(), getppid());
    printf("   Running in ring 3 since t=%lu ms. Arguments:", uptime_ms());
    for (int i = 1; i < argc; i++)
        printf(" [%s]", argv[i]);
    printf("%s\n", argc > 1 ? "" : " (none)");
    return 0;
}
