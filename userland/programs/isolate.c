/* isolate: proves address-space isolation. Every instance writes its own
 * signature into the same virtual address, sleeps while other instances do
 * the same, then verifies its value was untouched. */
#include "vados.h"

static volatile uint64_t shared_looking[512];

int main(int argc, char **argv)
{
    int rounds = argc > 1 ? atoi(argv[1]) : 5;
    uint64_t sig = 0x5100000000ULL + (uint64_t)getpid();
    for (int i = 0; i < 512; i++)
        shared_looking[i] = sig ^ (uint64_t)i;
    printf("isolate[%d]: wrote signature %lx at %p\n", getpid(), sig, (void *)shared_looking);
    for (int r = 0; r < rounds; r++) {
        sleep_ms(50);
        for (int i = 0; i < 512; i++) {
            if (shared_looking[i] != (sig ^ (uint64_t)i)) {
                printf("isolate[%d]: ISOLATION BREACH at index %d\n", getpid(), i);
                return 1;
            }
        }
    }
    printf("isolate[%d]: memory intact after %d rounds - PASSED\n", getpid(), rounds);
    return 0;
}
