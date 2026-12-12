/* ramfs: an in-memory hierarchical filesystem (the root of IMPERIAL ARCHIVES). */
#include "vfs.h"
#include "heap.h"
#include "kstring.h"
#include "timer.h"

struct ramfs_node {
    struct vnode vn;
    char *name;
    struct ramfs_node *parent;
    struct ramfs_node *children;
    struct ramfs_node *next;
    uint8_t *data;
    size_t capacity;
    bool unlinked;
};

static uint64_t next_inode = 1;
static const struct vnode_ops ramfs_ops;

static struct ramfs_node *node_new(const char *name, enum vnode_type type)
{
    struct ramfs_node *n = kzalloc(sizeof(*n));
    if (!n)
        return NULL;
    n->name = strdup(name);
    if (!n->name) {
        kfree(n);
        return NULL;
    }
    n->vn.type = type;
    n->vn.ops = &ramfs_ops;
    n->vn.data = n;
    n->vn.inode = next_inode++;
    n->vn.mtime = rtc_unix_time();
    n->vn.refcount = 0;
    return n;
}

static void node_free(struct ramfs_node *n)
{
    kfree(n->data);
    kfree(n->name);
    kfree(n);
}

static ssize_t ramfs_read(struct vnode *vn, uint64_t off, void *buf, size_t len)
{
    struct ramfs_node *n = vn->data;
    if (off >= vn->size)
        return 0;
    size_t avail = (size_t)(vn->size - off);
    if (len > avail)
        len = avail;
    memcpy(buf, n->data + off, len);
    return (ssize_t)len;
}

static int ensure_capacity(struct ramfs_node *n, size_t need)
{
    if (need <= n->capacity)
        return 0;
    size_t cap = MAX(need, n->capacity * 2);
    cap = MAX(cap, (size_t)64);
    uint8_t *d = krealloc(n->data, cap);
    if (!d)
        return -ENOSPC;
    n->data = d;
    n->capacity = cap;
    return 0;
}

static ssize_t ramfs_write(struct vnode *vn, uint64_t off, const void *buf, size_t len)
{
    struct ramfs_node *n = vn->data;
    if (off + len < off || off + len > 64ULL * 1024 * 1024)
        return -EFBIG;
    if (ensure_capacity(n, (size_t)(off + len)) < 0)
        return -ENOSPC;
    if (off > vn->size)
        memset(n->data + vn->size, 0, (size_t)(off - vn->size));
    memcpy(n->data + off, buf, len);
    if (off + len > vn->size)
        vn->size = off + len;
    return (ssize_t)len;
}

static int ramfs_truncate(struct vnode *vn, uint64_t size)
{
    struct ramfs_node *n = vn->data;
    if (size > vn->size) {
        if (ensure_capacity(n, (size_t)size) < 0)
            return -ENOSPC;
        memset(n->data + vn->size, 0, (size_t)(size - vn->size));
    }
    vn->size = size;
    return 0;
}

static struct ramfs_node *find_child(struct ramfs_node *dir, const char *name)
{
    for (struct ramfs_node *c = dir->children; c; c = c->next)
        if (strcmp(c->name, name) == 0)
            return c;
    return NULL;
}

static int ramfs_lookup(struct vnode *dir, const char *name, struct vnode **out)
{
    struct ramfs_node *c = find_child(dir->data, name);
    if (!c)
        return -ENOENT;
    vnode_ref(&c->vn);
    *out = &c->vn;
    return 0;
}

static int ramfs_create(struct vnode *dir, const char *name, enum vnode_type type, struct vnode **out)
{
    struct ramfs_node *d = dir->data;
    if (find_child(d, name))
        return -EEXIST;
    if (!*name || strlen(name) > VADOS_NAME_MAX)
        return -ENAMETOOLONG;
    struct ramfs_node *n = node_new(name, type);
    if (!n)
        return -ENOMEM;
    n->vn.mount = dir->mount;
    n->parent = d;
    /* keep entries sorted by name for stable listings */
    struct ramfs_node **pp = &d->children;
    while (*pp && strcmp((*pp)->name, name) < 0)
        pp = &(*pp)->next;
    n->next = *pp;
    *pp = n;
    dir->size++;
    vnode_ref(&n->vn);
    *out = &n->vn;
    return 0;
}

static int ramfs_unlink(struct vnode *dir, const char *name)
{
    struct ramfs_node *d = dir->data;
    struct ramfs_node **pp = &d->children;
    while (*pp && strcmp((*pp)->name, name) != 0)
        pp = &(*pp)->next;
    struct ramfs_node *n = *pp;
    if (!n)
        return -ENOENT;
    if (n->vn.type == VN_DIR && n->children)
        return -ENOTEMPTY;
    *pp = n->next;
    dir->size--;
    n->unlinked = true;
    if (n->vn.refcount == 0)
        node_free(n);
    return 0;
}

static int ramfs_readdir(struct vnode *dir, uint64_t index, struct vados_dirent *out)
{
    struct ramfs_node *c = ((struct ramfs_node *)dir->data)->children;
    while (c && index--)
        c = c->next;
    if (!c)
        return -ENOENT;
    strlcpy(out->name, c->name, sizeof(out->name));
    out->inode = c->vn.inode;
    out->size = c->vn.size;
    out->mode = c->vn.type == VN_DIR ? VADOS_S_IFDIR : c->vn.type == VN_DEV ? VADOS_S_IFCHR : VADOS_S_IFREG;
    return 0;
}

static void ramfs_release(struct vnode *vn)
{
    struct ramfs_node *n = vn->data;
    if (n->unlinked)
        node_free(n);
}

static const struct vnode_ops ramfs_ops = {
    .read = ramfs_read,
    .write = ramfs_write,
    .lookup = ramfs_lookup,
    .create = ramfs_create,
    .unlink = ramfs_unlink,
    .readdir = ramfs_readdir,
    .truncate = ramfs_truncate,
    .release = ramfs_release,
};

struct vnode *ramfs_create_root(void)
{
    struct ramfs_node *root = node_new("/", VN_DIR);
    if (!root)
        return NULL;
    root->vn.refcount = 1; /* held by the mount table forever */
    return &root->vn;
}
