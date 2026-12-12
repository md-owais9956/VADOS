/* spawner: user space starting other user programs with spawn/waitpid. */
#include "vados.h"

int main(void)
{
    char *args[] = { "hello", "from", "spawner", 0 };
    printf("spawner[%d]: launching /bin/hello\n", getpid());
    pid_t child = spawn("/bin/hello", args);
    if (child < 0) {
        printf("spawner: spawn failed: %s\n", strerror(child));
        return 1;
    }
    int status = -1;
    pid_t r = waitpid(child, &status);
    printf("spawner: child %d exited with status %d (waitpid returned %d)\n", child, status, r);
    char *bad[] = { "faultkern", 0 };
    child = spawn("/bin/faultkern", bad);
    waitpid(child, &status);
    printf("spawner: faulting child %d was terminated with status %d; spawner survives\n", child, status);
    return status == 128 + 14 ? 0 : 1;
}
