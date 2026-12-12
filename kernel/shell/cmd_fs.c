/* FILESYSTEM commands (IMPERIAL ARCHIVES). All operate through the VFS. */
#include "shell.h"
#include "heap.h"
#include "kprintf.h"
#include "kstring.h"
#include "timer.h"
#include "vfs.h"

static int cmd_pwd(struct shell *sh, int argc, char **argv)
{
    sh_printf(sh, "%s\n", sh->cwd);
    return 0;
}

static int cmd_cd(struct shell *sh, int argc, char **argv)
{
    const char *target = argc > 1 ? argv[1] : "/";
    char abs[VADOS_PATH_MAX];
    int r = vfs_normalize(sh->cwd, target, abs, sizeof(abs));
    if (r < 0)
        return sh_error(sh, "cd", target, r);
    struct vados_stat st;
    r = vfs_stat(abs, "/", &st);
    if (r < 0)
        return sh_error(sh, "cd", target, r);
    if (!(st.mode & VADOS_S_IFDIR))
        return sh_error(sh, "cd", target, -ENOTDIR);
    strlcpy(sh->cwd, abs, sizeof(sh->cwd));
    return 0;
}

static void format_mtime(char *buf, size_t n, uint64_t t)
{
    if (!t) {
        strlcpy(buf, "                ", n);
        return;
    }
    uint64_t days = t / 86400, rem = t % 86400;
    /* civil-from-days (Howard Hinnant) */
    int64_t z = (int64_t)days + 719468;
    int64_t era = z / 146097;
    uint64_t doe = (uint64_t)(z - era * 146097);
    uint64_t yoe = (doe - doe / 1460 + doe / 36524 - doe / 146096) / 365;
    int64_t y = (int64_t)yoe + era * 400;
    uint64_t doy = doe - (365 * yoe + yoe / 4 - yoe / 100);
    uint64_t mp = (5 * doy + 2) / 153;
    uint64_t d = doy - (153 * mp + 2) / 5 + 1;
    uint64_t m = mp < 10 ? mp + 3 : mp - 9;
    if (m <= 2)
        y++;
    snprintf(buf, n, "%04ld-%02lu-%02lu %02lu:%02lu", y, m, d, rem / 3600, (rem / 60) % 60);
}

static int list_dir(struct shell *sh, const char *path, bool longfmt)
{
    struct file *f;
    int r = vfs_open(path, O_RDONLY | O_DIRECTORY, sh->cwd, &f);
    if (r == -ENOTDIR) {
        struct vados_stat st;
        if (vfs_stat(path, sh->cwd, &st) == 0) {
            sh_printf(sh, "%-28s %10lu\n", path, st.size);
            return 0;
        }
    }
    if (r < 0)
        return sh_error(sh, "ls", path, r);
    struct vados_dirent ent;
    uint64_t files = 0, dirs = 0, bytes = 0;
    int col = 0;
    for (uint64_t i = 0; vfs_readdir(f, i, &ent) == 0; i++) {
        bool dir = ent.mode & VADOS_S_IFDIR;
        bool dev = ent.mode & VADOS_S_IFCHR;
        if (dir)
            dirs++;
        else
            files++, bytes += ent.size;
        if (longfmt) {
            char full[VADOS_PATH_MAX], when[24];
            struct vados_stat st = { 0 };
            char base[VADOS_PATH_MAX];
            vfs_normalize(sh->cwd, path, base, sizeof(base));
            snprintf(full, sizeof(full), "%s/%s", strcmp(base, "/") ? base : "", ent.name);
            vfs_stat(full, "/", &st);
            format_mtime(when, sizeof(when), st.mtime);
            sh_printf(sh, "%s %10lu  %s  %s%s%s\x1b[0m\n", dir ? "d" : dev ? "c" : "-", ent.size, when,
                      dir ? "\x1b[31m" : dev ? "\x1b[33m" : "", ent.name, dir ? "/" : "");
        } else {
            char name[VADOS_NAME_MAX + 2];
            snprintf(name, sizeof(name), "%s%s", ent.name, dir ? "/" : "");
            sh_printf(sh, "%s%-24s\x1b[0m", dir ? "\x1b[31m" : dev ? "\x1b[33m" : "", name);
            if (++col == 4) {
                sh_printf(sh, "\n");
                col = 0;
            }
        }
    }
    if (!longfmt && col)
        sh_printf(sh, "\n");
    if (longfmt)
        sh_printf(sh, "\x1b[90m%lu file(s), %lu dir(s), %lu bytes\x1b[0m\n", files, dirs, bytes);
    vfs_close(f);
    return 0;
}

static int cmd_ls(struct shell *sh, int argc, char **argv)
{
    bool longfmt = false;
    int status = 0, paths = 0;
    for (int i = 1; i < argc; i++)
        if (strcmp(argv[i], "-l") == 0)
            longfmt = true;
    for (int i = 1; i < argc; i++) {
        if (argv[i][0] == '-')
            continue;
        paths++;
        status |= list_dir(sh, argv[i], longfmt);
    }
    if (!paths)
        status = list_dir(sh, ".", longfmt);
    return status;
}

static int cmd_mkdir(struct shell *sh, int argc, char **argv)
{
    if (argc < 2)
        return sh_error(sh, "mkdir", "usage: mkdir <dir>...", -EINVAL);
    int status = 0;
    for (int i = 1; i < argc; i++) {
        int r = vfs_mkdir(argv[i], sh->cwd);
        if (r < 0)
            status = sh_error(sh, "mkdir", argv[i], r);
    }
    return status;
}

static int cmd_touch(struct shell *sh, int argc, char **argv)
{
    if (argc < 2)
        return sh_error(sh, "touch", "usage: touch <file>...", -EINVAL);
    int status = 0;
    for (int i = 1; i < argc; i++) {
        struct file *f;
        int r = vfs_open(argv[i], O_WRONLY | O_CREAT, sh->cwd, &f);
        if (r < 0) {
            status = sh_error(sh, "touch", argv[i], r);
            continue;
        }
        vfs_close(f);
    }
    return status;
}

static int cmd_cat(struct shell *sh, int argc, char **argv)
{
    if (argc < 2)
        return sh_error(sh, "cat", "usage: cat <file>...", -EINVAL);
    int status = 0;
    char *buf = kmalloc(1024);
    if (!buf)
        return sh_error(sh, "cat", NULL, -ENOMEM);
    for (int i = 1; i < argc; i++) {
        struct file *f;
        int r = vfs_open(argv[i], O_RDONLY, sh->cwd, &f);
        if (r < 0) {
            status = sh_error(sh, "cat", argv[i], r);
            continue;
        }
        if (f->vn->type == VN_DIR) {
            status = sh_error(sh, "cat", argv[i], -EISDIR);
            vfs_close(f);
            continue;
        }
        if (f->vn->type == VN_DEV) {
            /* devices like /dev/kmsg return one bounded read */
            ssize_t n = vfs_read(f, buf, 1024);
            if (n > 0)
                sh_write(sh, buf, (size_t)n);
            vfs_close(f);
            continue;
        }
        ssize_t n;
        bool last_nl = true;
        while ((n = vfs_read(f, buf, 1024)) > 0) {
            sh_write(sh, buf, (size_t)n);
            last_nl = buf[n - 1] == '\n';
        }
        if (n < 0)
            status = sh_error(sh, "cat", argv[i], (int)n);
        if (!last_nl && !sh->redirect)
            sh_printf(sh, "\n");
        vfs_close(f);
    }
    kfree(buf);
    return status;
}

static int cmd_rm(struct shell *sh, int argc, char **argv)
{
    if (argc < 2)
        return sh_error(sh, "rm", "usage: rm <path>...", -EINVAL);
    int status = 0;
    for (int i = 1; i < argc; i++) {
        int r = vfs_unlink(argv[i], sh->cwd);
        if (r < 0)
            status = sh_error(sh, "rm", argv[i], r);
    }
    return status;
}

static int copy_file(struct shell *sh, const char *cmd, const char *src, const char *dst)
{
    void *data;
    size_t size;
    int r = vfs_read_file(src, sh->cwd, &data, &size, 32 * 1024 * 1024);
    if (r < 0)
        return sh_error(sh, cmd, src, r);
    /* copying onto a directory places the file inside it */
    char target[VADOS_PATH_MAX];
    struct vados_stat st;
    if (vfs_stat(dst, sh->cwd, &st) == 0 && (st.mode & VADOS_S_IFDIR)) {
        const char *base = strrchr(src, '/');
        snprintf(target, sizeof(target), "%s/%s", dst, base ? base + 1 : src);
    } else {
        strlcpy(target, dst, sizeof(target));
    }
    r = vfs_write_file(target, sh->cwd, data, size, false);
    kfree(data);
    if (r < 0)
        return sh_error(sh, cmd, target, r);
    return 0;
}

static int cmd_cp(struct shell *sh, int argc, char **argv)
{
    if (argc != 3)
        return sh_error(sh, "cp", "usage: cp <src> <dst>", -EINVAL);
    return copy_file(sh, "cp", argv[1], argv[2]);
}

static int cmd_mv(struct shell *sh, int argc, char **argv)
{
    if (argc != 3)
        return sh_error(sh, "mv", "usage: mv <src> <dst>", -EINVAL);
    /* implemented as copy + delete, which also works across filesystems */
    if (copy_file(sh, "mv", argv[1], argv[2]) != 0)
        return 1;
    int r = vfs_unlink(argv[1], sh->cwd);
    return r < 0 ? sh_error(sh, "mv", argv[1], r) : 0;
}

static int cmd_stat(struct shell *sh, int argc, char **argv)
{
    if (argc < 2)
        return sh_error(sh, "stat", "usage: stat <path>", -EINVAL);
    struct vados_stat st;
    int r = vfs_stat(argv[1], sh->cwd, &st);
    if (r < 0)
        return sh_error(sh, "stat", argv[1], r);
    char when[24];
    format_mtime(when, sizeof(when), st.mtime);
    const char *type = (st.mode & VADOS_S_IFDIR) ? "directory" : (st.mode & VADOS_S_IFCHR) ? "character device" : "regular file";
    sh_printf(sh, "  File: %s\n  Type: %s\n  Size: %lu bytes\n  Inode: %lu\n  Modified: %s\n",
              argv[1], type, st.size, st.inode, st.mtime ? when : "unknown");
    return 0;
}

static int cmd_df(struct shell *sh, int argc, char **argv)
{
    size_t n;
    const struct fs_mount *m = vfs_mounts(&n);
    sh_heading(sh, "IMPERIAL ARCHIVES - MOUNTED FILESYSTEMS");
    sh_printf(sh, "  %-10s %-8s %12s %12s\n", "MOUNT", "TYPE", "SIZE", "FREE");
    for (size_t i = 0; i < n; i++) {
        uint64_t total = 0, free_b = 0;
        char a[32] = "-", b[32] = "-";
        if (m[i].statfs && m[i].statfs((struct fs_mount *)&m[i], &total, &free_b) == 0) {
            format_size(a, sizeof(a), total);
            format_size(b, sizeof(b), free_b);
        }
        sh_printf(sh, "  %-10s %-8s %12s %12s\n", m[i].path, m[i].fstype, a, b);
    }
    return 0;
}

static int cmd_hexdump(struct shell *sh, int argc, char **argv)
{
    if (argc < 2)
        return sh_error(sh, "hexdump", "usage: hexdump <file> [bytes]", -EINVAL);
    uint64_t limit = 256;
    if (argc > 2 && !parse_u64(argv[2], &limit))
        return sh_error(sh, "hexdump", argv[2], -EINVAL);
    void *data;
    size_t size;
    int r = vfs_read_file(argv[1], sh->cwd, &data, &size, 16 * 1024 * 1024);
    if (r < 0)
        return sh_error(sh, "hexdump", argv[1], r);
    const uint8_t *p = data;
    size_t n = MIN(size, (size_t)limit);
    for (size_t off = 0; off < n; off += 16) {
        sh_printf(sh, "\x1b[90m%08zx\x1b[0m  ", off);
        for (size_t i = 0; i < 16; i++) {
            if (off + i < n)
                sh_printf(sh, "%02x ", p[off + i]);
            else
                sh_printf(sh, "   ");
        }
        sh_printf(sh, " |");
        for (size_t i = 0; i < 16 && off + i < n; i++)
            sh_printf(sh, "%c", isprint(p[off + i]) ? p[off + i] : '.');
        sh_printf(sh, "|\n");
    }
    kfree(data);
    return 0;
}

static int cmd_write(struct shell *sh, int argc, char **argv)
{
    if (argc < 3)
        return sh_error(sh, "write", "usage: write <file> <text...>", -EINVAL);
    char line[SHELL_LINE_MAX] = "";
    for (int i = 2; i < argc; i++) {
        strlcat(line, argv[i], sizeof(line));
        strlcat(line, i + 1 < argc ? " " : "\n", sizeof(line));
    }
    int r = vfs_write_file(argv[1], sh->cwd, line, strlen(line), true);
    return r < 0 ? sh_error(sh, "write", argv[1], r) : 0;
}

static int cmd_sync(struct shell *sh, int argc, char **argv)
{
    int r = vfs_sync_all();
    if (r < 0)
        return sh_error(sh, "sync", NULL, r);
    sh_printf(sh, "All archives synchronised to storage.\n");
    return 0;
}

const struct shell_cmd shell_cmds_fs[] = {
    { "ls",      "FILESYSTEM", "ls [-l] [path...]",  "list directory contents", cmd_ls },
    { "cd",      "FILESYSTEM", "cd [dir]",           "change directory", cmd_cd },
    { "pwd",     "FILESYSTEM", "pwd",                "print working directory", cmd_pwd },
    { "mkdir",   "FILESYSTEM", "mkdir <dir>...",     "create directories", cmd_mkdir },
    { "touch",   "FILESYSTEM", "touch <file>...",    "create empty files", cmd_touch },
    { "cat",     "FILESYSTEM", "cat <file>...",      "print files", cmd_cat },
    { "rm",      "FILESYSTEM", "rm <path>...",       "delete files or empty directories", cmd_rm },
    { "rmdir",   "FILESYSTEM", "rmdir <dir>",        "remove an empty directory", cmd_rm },
    { "cp",      "FILESYSTEM", "cp <src> <dst>",     "copy a file", cmd_cp },
    { "mv",      "FILESYSTEM", "mv <src> <dst>",     "move/rename a file", cmd_mv },
    { "stat",    "FILESYSTEM", "stat <path>",        "file metadata", cmd_stat },
    { "df",      "FILESYSTEM", "df",                 "mounted filesystems and capacity", cmd_df },
    { "hexdump", "FILESYSTEM", "hexdump <file> [n]", "hex dump of a file", cmd_hexdump },
    { "write",   "FILESYSTEM", "write <file> <text>", "append a line of text to a file", cmd_write },
    { "sync",    "FILESYSTEM", "sync",               "flush filesystem caches to disk", cmd_sync },
    { NULL, NULL, NULL, NULL, NULL },
};
