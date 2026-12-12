/* VFS core: mounts, path resolution, open files and file operations. */
#include "vfs.h"
#include "heap.h"
#include "kstring.h"
#include "log.h"
#include "sync.h"
#include "timer.h"

static struct fs_mount mounts[VFS_MAX_MOUNTS];
static size_t mount_count;
static struct mutex archive_lock = MUTEX_INIT("imperial-archives");

void vfs_init(void)
{
    mount_count = 0;
}

const struct fs_mount *vfs_mounts(size_t *count)
{
    *count = mount_count;
    return mounts;
}

int vfs_mount(const char *path, const char *fstype, struct vnode *root, void *fsdata,
              int (*statfs)(struct fs_mount *, uint64_t *, uint64_t *),
              int (*sync)(struct fs_mount *))
{
    if (mount_count >= VFS_MAX_MOUNTS || !root)
        return -ENOMEM;
    struct fs_mount *m = &mounts[mount_count];
    memset(m, 0, sizeof(*m));
    strlcpy(m->path, path, sizeof(m->path));
    m->fstype = fstype;
    m->root = root;
    m->fsdata = fsdata;
    m->statfs = statfs;
    m->sync = sync;
    root->mount = m;
    mount_count++;
    klog_ok("ARCHIVES: mounted %s filesystem at %s", fstype, path);
    return 0;
}

void vnode_ref(struct vnode *vn)
{
    if (vn)
        __atomic_add_fetch(&vn->refcount, 1, __ATOMIC_SEQ_CST);
}

void vnode_release(struct vnode *vn)
{
    if (!vn)
        return;
    if (__atomic_sub_fetch(&vn->refcount, 1, __ATOMIC_SEQ_CST) == 0 && vn->ops->release)
        vn->ops->release(vn);
}

int vfs_normalize(const char *cwd, const char *path, char *out, size_t out_size)
{
    char tmp[VADOS_PATH_MAX * 2];
    if (!path || !*path)
        return -ENOENT;
    if (path[0] == '/') {
        if (strlcpy(tmp, path, sizeof(tmp)) >= sizeof(tmp))
            return -ENAMETOOLONG;
    } else {
        if (strlcpy(tmp, cwd && *cwd ? cwd : "/", sizeof(tmp)) >= sizeof(tmp) ||
            strlcat(tmp, "/", sizeof(tmp)) >= sizeof(tmp) ||
            strlcat(tmp, path, sizeof(tmp)) >= sizeof(tmp))
            return -ENAMETOOLONG;
    }

    /* component stack */
    size_t len = 0;
    out[0] = 0;
    char *p = tmp;
    while (*p) {
        while (*p == '/')
            p++;
        if (!*p)
            break;
        char *start = p;
        while (*p && *p != '/')
            p++;
        size_t clen = (size_t)(p - start);
        if (clen == 1 && start[0] == '.')
            continue;
        if (clen == 2 && start[0] == '.' && start[1] == '.') {
            while (len > 0 && out[len - 1] != '/')
                len--;
            if (len > 0)
                len--;
            out[len] = 0;
            continue;
        }
        if (clen > VADOS_NAME_MAX)
            return -ENAMETOOLONG;
        if (len + 1 + clen + 1 > out_size)
            return -ENAMETOOLONG;
        out[len++] = '/';
        memcpy(out + len, start, clen);
        len += clen;
        out[len] = 0;
    }
    if (len == 0) {
        if (out_size < 2)
            return -ENAMETOOLONG;
        out[0] = '/';
        out[1] = 0;
    }
    return 0;
}

/* Longest mount path that prefixes `abs` on a component boundary. */
static struct fs_mount *find_mount(const char *abs, const char **rest)
{
    struct fs_mount *best = NULL;
    size_t best_len = 0;
    for (size_t i = 0; i < mount_count; i++) {
        size_t ml = strlen(mounts[i].path);
        bool match;
        if (ml == 1)
            match = true; /* "/" */
        else
            match = strncmp(abs, mounts[i].path, ml) == 0 && (abs[ml] == 0 || abs[ml] == '/');
        if (match && ml >= best_len) {
            best = &mounts[i];
            best_len = ml;
        }
    }
    if (best)
        *rest = abs + (best_len == 1 ? 0 : best_len);
    return best;
}

/* Walk an absolute, normalised path. Caller holds archive_lock. */
static int walk(const char *abs, struct vnode **out)
{
    const char *rest;
    struct fs_mount *m = find_mount(abs, &rest);
    if (!m)
        return -ENOENT;
    struct vnode *cur = m->root;
    vnode_ref(cur);
    char name[VADOS_NAME_MAX + 1];
    while (*rest) {
        while (*rest == '/')
            rest++;
        if (!*rest)
            break;
        size_t n = 0;
        while (rest[n] && rest[n] != '/')
            n++;
        memcpy(name, rest, n);
        name[n] = 0;
        rest += n;
        if (cur->type != VN_DIR) {
            vnode_release(cur);
            return -ENOTDIR;
        }
        struct vnode *next;
        int r = cur->ops->lookup ? cur->ops->lookup(cur, name, &next) : -ENOENT;
        vnode_release(cur);
        if (r < 0)
            return r;
        cur = next;
    }
    *out = cur;
    return 0;
}

/* Split into parent directory vnode + final name. Caller holds the lock. */
static int walk_parent(const char *abs, struct vnode **dir, char *name)
{
    const char *slash = strrchr(abs, '/');
    if (!slash || slash[1] == 0)
        return -EINVAL; /* the root itself */
    char parent[VADOS_PATH_MAX];
    size_t plen = (size_t)(slash - abs);
    if (plen == 0) {
        strlcpy(parent, "/", sizeof(parent));
    } else {
        memcpy(parent, abs, plen);
        parent[plen] = 0;
    }
    strlcpy(name, slash + 1, VADOS_NAME_MAX + 1);
    /* a mount point cannot be created or removed through its parent */
    const char *rest;
    struct fs_mount *m = find_mount(abs, &rest);
    if (m && *rest == 0 && strcmp(m->path, "/") != 0)
        return -EBUSY;
    int r = walk(parent, dir);
    if (r < 0)
        return r;
    if ((*dir)->type != VN_DIR) {
        vnode_release(*dir);
        return -ENOTDIR;
    }
    return 0;
}

int vfs_resolve(const char *path, const char *cwd, struct vnode **out)
{
    char abs[VADOS_PATH_MAX];
    int r = vfs_normalize(cwd, path, abs, sizeof(abs));
    if (r < 0)
        return r;
    mutex_lock(&archive_lock);
    r = walk(abs, out);
    mutex_unlock(&archive_lock);
    return r;
}

int vfs_open(const char *path, int flags, const char *cwd, struct file **out)
{
    char abs[VADOS_PATH_MAX];
    int r = vfs_normalize(cwd, path, abs, sizeof(abs));
    if (r < 0)
        return r;

    mutex_lock(&archive_lock);
    struct vnode *vn;
    r = walk(abs, &vn);
    if (r == -ENOENT && (flags & O_CREAT)) {
        struct vnode *dir;
        char name[VADOS_NAME_MAX + 1];
        r = walk_parent(abs, &dir, name);
        if (r == 0) {
            if (dir->mount && dir->mount->readonly)
                r = -EROFS;
            else
                r = dir->ops->create ? dir->ops->create(dir, name, VN_FILE, &vn) : -EROFS;
            vnode_release(dir);
        }
    }
    if (r < 0) {
        mutex_unlock(&archive_lock);
        return r;
    }
    if ((flags & O_DIRECTORY) && vn->type != VN_DIR) {
        vnode_release(vn);
        mutex_unlock(&archive_lock);
        return -ENOTDIR;
    }
    if (vn->type == VN_DIR && (flags & O_ACCMODE) != O_RDONLY) {
        vnode_release(vn);
        mutex_unlock(&archive_lock);
        return -EISDIR;
    }
    if ((flags & O_TRUNC) && vn->type == VN_FILE && (flags & O_ACCMODE) != O_RDONLY) {
        r = vn->ops->truncate ? vn->ops->truncate(vn, 0) : -EROFS;
        if (r < 0) {
            vnode_release(vn);
            mutex_unlock(&archive_lock);
            return r;
        }
    }
    mutex_unlock(&archive_lock);

    struct file *f = kzalloc(sizeof(*f));
    if (!f) {
        vnode_release(vn);
        return -ENOMEM;
    }
    f->vn = vn;
    f->flags = flags;
    f->refcount = 1;
    f->offset = (flags & O_APPEND) ? vn->size : 0;
    *out = f;
    return 0;
}

struct file *vfs_dup(struct file *f)
{
    if (f)
        __atomic_add_fetch(&f->refcount, 1, __ATOMIC_SEQ_CST);
    return f;
}

void vfs_close(struct file *f)
{
    if (!f)
        return;
    if (__atomic_sub_fetch(&f->refcount, 1, __ATOMIC_SEQ_CST) > 0)
        return;
    bool dev = f->vn->type == VN_DEV;
    if (!dev)
        mutex_lock(&archive_lock);
    vnode_release(f->vn);
    if (!dev)
        mutex_unlock(&archive_lock);
    kfree(f);
}

ssize_t vfs_read(struct file *f, void *buf, size_t len)
{
    if ((f->flags & O_ACCMODE) == O_WRONLY)
        return -EBADF;
    struct vnode *vn = f->vn;
    if (vn->type == VN_DIR)
        return -EISDIR;
    if (!vn->ops->read)
        return -EINVAL;
    if (vn->type == VN_DEV)
        return vn->ops->read(vn, f->offset, buf, len);
    mutex_lock(&archive_lock);
    ssize_t n = vn->ops->read(vn, f->offset, buf, len);
    if (n > 0)
        f->offset += (uint64_t)n;
    mutex_unlock(&archive_lock);
    return n;
}

ssize_t vfs_write(struct file *f, const void *buf, size_t len)
{
    if ((f->flags & O_ACCMODE) == O_RDONLY)
        return -EBADF;
    struct vnode *vn = f->vn;
    if (vn->type == VN_DIR)
        return -EISDIR;
    if (!vn->ops->write)
        return -EINVAL;
    if (vn->type == VN_DEV)
        return vn->ops->write(vn, f->offset, buf, len);
    if (vn->mount && vn->mount->readonly)
        return -EROFS;
    mutex_lock(&archive_lock);
    if (f->flags & O_APPEND)
        f->offset = vn->size;
    ssize_t n = vn->ops->write(vn, f->offset, buf, len);
    if (n > 0) {
        f->offset += (uint64_t)n;
        vn->mtime = rtc_unix_time();
    }
    mutex_unlock(&archive_lock);
    return n;
}

off_t vfs_lseek(struct file *f, off_t off, int whence)
{
    if (f->vn->type == VN_DEV)
        return -ESPIPE;
    int64_t base;
    switch (whence) {
    case SEEK_SET: base = 0; break;
    case SEEK_CUR: base = (int64_t)f->offset; break;
    case SEEK_END: base = (int64_t)f->vn->size; break;
    default: return -EINVAL;
    }
    if (base + off < 0)
        return -EINVAL;
    f->offset = (uint64_t)(base + off);
    return (off_t)f->offset;
}

int vfs_readdir(struct file *f, uint64_t index, struct vados_dirent *out)
{
    if (f->vn->type != VN_DIR)
        return -ENOTDIR;
    if (!f->vn->ops->readdir)
        return -EINVAL;
    mutex_lock(&archive_lock);
    int r = f->vn->ops->readdir(f->vn, index, out);
    mutex_unlock(&archive_lock);
    return r;
}

static uint32_t mode_of(const struct vnode *vn)
{
    switch (vn->type) {
    case VN_DIR: return VADOS_S_IFDIR | 0755;
    case VN_DEV: return VADOS_S_IFCHR | 0666;
    default: return VADOS_S_IFREG | 0644;
    }
}

int vfs_stat(const char *path, const char *cwd, struct vados_stat *out)
{
    struct vnode *vn;
    int r = vfs_resolve(path, cwd, &vn);
    if (r < 0)
        return r;
    out->size = vn->size;
    out->mode = mode_of(vn);
    out->nlink = 1;
    out->inode = vn->inode;
    out->mtime = vn->mtime;
    mutex_lock(&archive_lock);
    vnode_release(vn);
    mutex_unlock(&archive_lock);
    return 0;
}

int vfs_mkdir(const char *path, const char *cwd)
{
    char abs[VADOS_PATH_MAX], name[VADOS_NAME_MAX + 1];
    int r = vfs_normalize(cwd, path, abs, sizeof(abs));
    if (r < 0)
        return r;
    mutex_lock(&archive_lock);
    struct vnode *existing;
    if (walk(abs, &existing) == 0) {
        vnode_release(existing);
        mutex_unlock(&archive_lock);
        return -EEXIST;
    }
    struct vnode *dir;
    r = walk_parent(abs, &dir, name);
    if (r == 0) {
        struct vnode *vn;
        if (dir->mount && dir->mount->readonly)
            r = -EROFS;
        else
            r = dir->ops->create ? dir->ops->create(dir, name, VN_DIR, &vn) : -EROFS;
        if (r == 0)
            vnode_release(vn);
        vnode_release(dir);
    }
    mutex_unlock(&archive_lock);
    return r;
}

int vfs_unlink(const char *path, const char *cwd)
{
    char abs[VADOS_PATH_MAX], name[VADOS_NAME_MAX + 1];
    int r = vfs_normalize(cwd, path, abs, sizeof(abs));
    if (r < 0)
        return r;
    mutex_lock(&archive_lock);
    struct vnode *dir;
    r = walk_parent(abs, &dir, name);
    if (r == 0) {
        if (dir->mount && dir->mount->readonly)
            r = -EROFS;
        else
            r = dir->ops->unlink ? dir->ops->unlink(dir, name) : -EROFS;
        vnode_release(dir);
    }
    mutex_unlock(&archive_lock);
    return r;
}

int vfs_read_file(const char *path, const char *cwd, void **buf, size_t *size, size_t max)
{
    struct file *f;
    int r = vfs_open(path, O_RDONLY, cwd, &f);
    if (r < 0)
        return r;
    if (f->vn->type != VN_FILE) {
        int err = f->vn->type == VN_DIR ? -EISDIR : -EINVAL;
        vfs_close(f);
        return err;
    }
    size_t len = f->vn->size;
    if (len > max) {
        vfs_close(f);
        return -EFBIG;
    }
    char *data = kmalloc(len + 1);
    if (!data) {
        vfs_close(f);
        return -ENOMEM;
    }
    size_t got = 0;
    while (got < len) {
        ssize_t n = vfs_read(f, data + got, len - got);
        if (n < 0) {
            kfree(data);
            vfs_close(f);
            return (int)n;
        }
        if (n == 0)
            break;
        got += (size_t)n;
    }
    data[got] = 0;
    vfs_close(f);
    *buf = data;
    *size = got;
    return 0;
}

int vfs_write_file(const char *path, const char *cwd, const void *buf, size_t len, bool append)
{
    struct file *f;
    int r = vfs_open(path, O_WRONLY | O_CREAT | (append ? O_APPEND : O_TRUNC), cwd, &f);
    if (r < 0)
        return r;
    size_t done = 0;
    while (done < len) {
        ssize_t n = vfs_write(f, (const char *)buf + done, len - done);
        if (n <= 0) {
            vfs_close(f);
            return n < 0 ? (int)n : -EIO;
        }
        done += (size_t)n;
    }
    vfs_close(f);
    return 0;
}

int vfs_sync_all(void)
{
    int result = 0;
    mutex_lock(&archive_lock);
    for (size_t i = 0; i < mount_count; i++) {
        if (mounts[i].sync) {
            int r = mounts[i].sync(&mounts[i]);
            if (r < 0)
                result = r;
        }
    }
    mutex_unlock(&archive_lock);
    return result;
}

const char *vfs_strerror(int err)
{
    switch (err < 0 ? -err : err) {
    case 0: return "success";
    case EPERM: return "operation not permitted";
    case ENOENT: return "no such file or directory";
    case ESRCH: return "no such process";
    case EINTR: return "interrupted";
    case EIO: return "input/output error";
    case ENOEXEC: return "not a valid executable";
    case EBADF: return "bad file descriptor";
    case ECHILD: return "no child process";
    case ENOMEM: return "out of memory";
    case EACCES: return "permission denied";
    case EFAULT: return "bad address";
    case EBUSY: return "resource busy";
    case EEXIST: return "file exists";
    case ENODEV: return "no such device";
    case ENOTDIR: return "not a directory";
    case EISDIR: return "is a directory";
    case EINVAL: return "invalid argument";
    case EMFILE: return "too many open files";
    case EFBIG: return "file too large";
    case ENOSPC: return "no space left on device";
    case ESPIPE: return "illegal seek";
    case EROFS: return "read-only filesystem";
    case ENAMETOOLONG: return "name too long or not representable";
    case ENOSYS: return "function not implemented";
    case ENOTEMPTY: return "directory not empty";
    case ETIMEDOUT: return "timed out";
    case ECONNREFUSED: return "connection refused";
    case EHOSTUNREACH: return "host unreachable";
    case ECONNRESET: return "connection reset";
    case ENOTCONN: return "not connected";
    default: return "unknown error";
    }
}
