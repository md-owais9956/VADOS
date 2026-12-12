/* counter: long-running task used to demonstrate kill and Ctrl+C. */
#include "vados.h"

int main(int argc, char **argv)
{
    int limit = argc > 1 ? atoi(argv[1]) : 1000000;
    for (int i = 1; i <= limit; i++) {
        printf("counter[%d]: tick %d\n", getpid(), i);
        sleep_ms(1000);
    }
    return 0;
}
