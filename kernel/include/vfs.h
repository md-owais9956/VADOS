/*
 * IMPERIAL ARCHIVES - the VADOS virtual filesystem.
 *
 * Filesystems expose vnodes with a small operation table. The VFS owns path
 * normalisation, mount-point resolution, open-file objects and locking:
 * one archive mutex serialises metadata and regular-file I/O, while device
 * vnodes (which may block for a long time, e.g. a terminal read) are called
 * without it.
 */
#ifndef VADOS_VFS_H
#define VADOS_VFS_H

#include "types.h"
#include "abi/vados_abi.h"

enum vnode_type {
    VN_FILE = 1,
    VN_DIR,
    VN_DEV,
};

struct vnode;
struct fs_mount;

struct vnode_ops {
    ssize_t (*read)(struct vnode *vn, uint64_t off, void *buf, size_t len);
    ssize_t (*write)(struct vnode *vn, uint64_t off, const void *buf, size_t len);
    /* returns a referenced vnode */
    int (*lookup)(struct vnode *dir, const char *name, struct vnode **out);
    int (*create)(struct vnode *dir, const char *name, enum vnode_type type, struct vnode **out);
    int (*unlink)(struct vnode *dir, const char *name);
    int (*readdir)(struct vnode *dir, uint64_t index, struct vados_dirent *out);
    int (*truncate)(struct vnode *vn, uint64_t size);
    void (*release)(struct vnode *vn);          /* last reference dropped */
};

struct vnode {
    enum vnode_type type;
    uint64_t size;
    uint64_t inode;
    uint64_t mtime;
    const struct vnode_ops *ops;
    struct fs_mount *mount;
    void *data;
    int refcount;
};

struct fs_mount {
    char path[64];
    const char *fstype;
    struct vnode *root;
    void *fsdata;
    bool readonly;
    /* optional capacity report in bytes */
    int (*statfs)(struct fs_mount *m, uint64_t *total, uint64_t *free);
    int (*sync)(struct fs_mount *m);
};

struct file {
    struct vnode *vn;
    uint64_t offset;
    int flags;
    int refcount;
};

#define VFS_MAX_MOUNTS 8

void vfs_init(void);
int  vfs_mount(const char *path, const char *fstype, struct vnode *root, void *fsdata,
               int (*statfs)(struct fs_mount *, uint64_t *, uint64_t *),
               int (*sync)(struct fs_mount *));
const struct fs_mount *vfs_mounts(size_t *count);

/* Canonicalise `path` relative to `cwd` (handles ., .., //). */
int  vfs_normalize(const char *cwd, const char *path, char *out, size_t out_size);
int  vfs_resolve(const char *path, const char *cwd, struct vnode **out);

int  vfs_open(const char *path, int flags, const char *cwd, struct file **out);
void vfs_close(struct file *f);
struct file *vfs_dup(struct file *f);
ssize_t vfs_read(struct file *f, void *buf, size_t len);
ssize_t vfs_write(struct file *f, const void *buf, size_t len);
off_t vfs_lseek(struct file *f, off_t off, int whence);
int  vfs_readdir(struct file *f, uint64_t index, struct vados_dirent *out);

int  vfs_stat(const char *path, const char *cwd, struct vados_stat *out);
int  vfs_mkdir(const char *path, const char *cwd);
int  vfs_unlink(const char *path, const char *cwd);
int  vfs_read_file(const char *path, const char *cwd, void **buf, size_t *size, size_t max);
int  vfs_write_file(const char *path, const char *cwd, const void *buf, size_t len, bool append);
int  vfs_sync_all(void);

void vnode_ref(struct vnode *vn);
void vnode_release(struct vnode *vn);

const char *vfs_strerror(int err);

/* Filesystem drivers */
struct vnode *ramfs_create_root(void);
struct vnode *devfs_create_root(void);
int initrd_load(const void *data, size_t size, const char *target);

struct blockdev;
/* Mount a FAT32 volume found on `dev` at `path`. */
int fat32_mount(struct blockdev *dev, const char *path);

#endif
