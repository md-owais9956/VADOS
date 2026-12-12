/* fileio: exercises open/write/lseek/read/stat/unlink/mkdir from ring 3. */
#include "vados.h"

static int failures;
static void check(int cond, const char *what)
{
    printf("  [%s] %s\n", cond ? " OK " : "FAIL", what);
    if (!cond)
        failures++;
}

int main(int argc, char **argv)
{
    const char *dir = argc > 1 ? argv[1] : "/tmp";
    char path[128], sub[128];
    snprintf(path, sizeof(path), "%s/fileio.txt", dir);
    snprintf(sub, sizeof(sub), "%s/fileio.dir", dir);
    printf("fileio: testing in %s\n", dir);

    mkdir(dir);
    const char msg[] = "The Emperor is not as forgiving as I am.";
    int fd = open(path, O_WRONLY | O_CREAT | O_TRUNC);
    check(fd >= 0, "create file");
    check(write(fd, msg, sizeof(msg) - 1) == (ssize_t)(sizeof(msg) - 1), "write 40 bytes");
    close(fd);

    struct vados_stat st;
    check(stat(path, &st) == 0 && st.size == sizeof(msg) - 1, "stat reports correct size");

    char buf[64] = { 0 };
    fd = open(path, O_RDONLY);
    check(fd >= 0, "reopen for reading");
    check(read(fd, buf, sizeof(buf)) == (ssize_t)(sizeof(msg) - 1) && memcmp(buf, msg, sizeof(msg) - 1) == 0,
          "read back identical contents");
    check(lseek(fd, 4, SEEK_SET) == 4 && read(fd, buf, 7) == 7 && memcmp(buf, "Emperor", 7) == 0,
          "lseek + partial read");
    close(fd);

    fd = open(path, O_WRONLY | O_APPEND);
    check(fd >= 0 && write(fd, "!", 1) == 1, "append");
    close(fd);
    check(stat(path, &st) == 0 && st.size == sizeof(msg), "size grew after append");

    check(mkdir(sub) == 0, "mkdir");
    check(stat(sub, &st) == 0 && (st.mode & VADOS_S_IFDIR), "directory exists");
    check(unlink(sub) == 0, "remove directory");
    check(unlink(path) == 0, "delete file");
    check(stat(path, &st) == -ENOENT, "file is gone");
    check(open("/nonexistent/x", O_RDONLY) == -ENOENT, "missing path -> ENOENT");

    printf("fileio: %s (%d failure%s)\n", failures ? "FAILED" : "PASSED", failures, failures == 1 ? "" : "s");
    return failures ? 1 : 0;
}
