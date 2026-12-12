/* ask: reads a line from the terminal (canonical tty input) and answers. */
#include "vados.h"

int main(void)
{
    char name[64];
    printf("Identify yourself, commander: ");
    ssize_t n = read(STDIN, name, sizeof(name) - 1);
    if (n <= 0) {
        printf("\nNo response. The Emperor is displeased.\n");
        return 1;
    }
    name[n] = 0;
    if (name[n - 1] == '\n')
        name[n - 1] = 0;
    printf("Welcome aboard, %s. Your clearance has been recorded.\n", name);
    return 0;
}
