/* ls: user-space directory listing via open + readdir. */
#include "vados.h"

int main(int argc, char **argv)
{
    char cwd[256];
    const char *path = argc > 1 ? argv[1] : (getcwd(cwd, sizeof(cwd)) > 0 ? cwd : "/");
    int fd = open(path, O_RDONLY | O_DIRECTORY);
    if (fd < 0) {
        printf("ls: %s: %s\n", path, strerror(fd));
        return 1;
    }
    struct vados_dirent e;
    for (uint64_t i = 0; readdir(fd, i, &e) == 0; i++) {
        if (e.mode & VADOS_S_IFDIR)
            printf("  \x1b[31m%s/\x1b[0m\n", e.name);
        else
            printf("  %-24s %8lu bytes\n", e.name, e.size);
    }
    close(fd);
    return 0;
}
