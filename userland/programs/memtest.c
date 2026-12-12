/* memtest: grows the user heap with sbrk/malloc, verifies, frees. */
#include "vados.h"

int main(int argc, char **argv)
{
    int kib = argc > 1 ? atoi(argv[1]) : 1024;
    printf("memtest: allocating %d KiB in 16 KiB blocks\n", kib);
    int blocks = kib / 16;
    uint32_t **ptrs = malloc(sizeof(uint32_t *) * (size_t)blocks);
    if (!ptrs) {
        printf("memtest: FAILED (malloc of index)\n");
        return 1;
    }
    for (int b = 0; b < blocks; b++) {
        ptrs[b] = malloc(16384);
        if (!ptrs[b]) {
            printf("memtest: FAILED at block %d\n", b);
            return 1;
        }
        for (int i = 0; i < 4096; i++)
            ptrs[b][i] = (uint32_t)(b * 4096 + i) ^ 0xA5A5A5A5u;
    }
    for (int b = 0; b < blocks; b++)
        for (int i = 0; i < 4096; i++)
            if (ptrs[b][i] != ((uint32_t)(b * 4096 + i) ^ 0xA5A5A5A5u)) {
                printf("memtest: FAILED - corruption in block %d\n", b);
                return 1;
            }
    for (int b = 0; b < blocks; b++)
        free(ptrs[b]);
    struct vados_meminfo mi;
    meminfo(&mi);
    printf("memtest: PASSED (%d KiB verified, system free %lu KiB)\n", kib, mi.free_bytes / 1024);
    return 0;
}
