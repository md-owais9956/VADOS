/* cat: copy files (or the terminal) to standard output. */
#include "vados.h"

int main(int argc, char **argv)
{
    char buf[512];
    int status = 0;
    for (int a = 1; a < argc || a == 1; a++) {
        int fd = argc > 1 ? open(argv[a], O_RDONLY) : STDIN;
        if (fd < 0) {
            printf("cat: %s: %s\n", argv[a], strerror(fd));
            status = 1;
            continue;
        }
        ssize_t n;
        while ((n = read(fd, buf, sizeof(buf))) > 0)
            write(STDOUT, buf, (size_t)n);
        if (fd != STDIN)
            close(fd);
        if (argc == 1)
            break;
    }
    return status;
}
