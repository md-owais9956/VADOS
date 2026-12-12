/*
 * devfs: character devices under /dev.
 *   tty     the calling process's controlling terminal
 *   null    discards writes, reads EOF
 *   zero    reads zeros
 *   random  pseudo-random bytes (xorshift seeded from the TSC; NOT
 *           cryptographically secure)
 *   kmsg    the kernel log as text (read-only)
 */
#include "vfs.h"
#include "cpu.h"
#include "kprintf.h"
#include "kstring.h"
#include "log.h"
#include "process.h"
#include "tty.h"

enum dev_id { DEV_TTY, DEV_NULL, DEV_ZERO, DEV_RANDOM, DEV_KMSG, DEV_COUNT };
static const char *const dev_names[DEV_COUNT] = { "kmsg", "null", "random", "tty", "zero" };
static const enum dev_id dev_order[DEV_COUNT] = { DEV_KMSG, DEV_NULL, DEV_RANDOM, DEV_TTY, DEV_ZERO };

static struct vnode dev_nodes[DEV_COUNT];
static struct vnode dev_root;
static uint64_t rng_state;

static ssize_t dev_read(struct vnode *vn, uint64_t off, void *buf, size_t len)
{
    enum dev_id id = (enum dev_id)(uint64_t)vn->data;
    switch (id) {
    case DEV_TTY: {
        struct process *p = process_current();
        if (!p->tty)
            return -ENODEV;
        return tty_read_line(p->tty, buf, len);
    }
    case DEV_NULL:
        return 0;
    case DEV_ZERO:
        memset(buf, 0, len);
        return (ssize_t)len;
    case DEV_RANDOM: {
        uint8_t *b = buf;
        if (!rng_state)
            rng_state = rdtsc() | 1;
        for (size_t i = 0; i < len; i++) {
            rng_state ^= rng_state << 13;
            rng_state ^= rng_state >> 7;
            rng_state ^= rng_state << 17;
            b[i] = (uint8_t)rng_state;
        }
        return (ssize_t)len;
    }
    case DEV_KMSG: {
        /* `off` counts log records already consumed through this vnode
         * position; devices are not seekable so render from the start. */
        UNUSED(off);
        size_t n = 0;
        struct log_record r;
        for (uint64_t s = log_first_seq(); log_read(s, &r) && n + 1 < len; s = r.seq + 1) {
            char line[LOG_MSG_MAX + 32];
            int l = snprintf(line, sizeof(line), "[%5lu.%03lu] %s %s\n", r.ms / 1000, r.ms % 1000,
                             log_level_tag((enum log_level)r.level), r.msg);
            if (n + (size_t)l >= len)
                break;
            memcpy((char *)buf + n, line, (size_t)l);
            n += (size_t)l;
        }
        return (ssize_t)n;
    }
    default:
        return -ENODEV;
    }
}

static ssize_t dev_write(struct vnode *vn, uint64_t off, const void *buf, size_t len)
{
    UNUSED(off);
    enum dev_id id = (enum dev_id)(uint64_t)vn->data;
    switch (id) {
    case DEV_TTY: {
        struct process *p = process_current();
        if (!p->tty)
            return -ENODEV;
        tty_write(p->tty, buf, len);
        return (ssize_t)len;
    }
    case DEV_NULL:
    case DEV_ZERO:
    case DEV_RANDOM:
        return (ssize_t)len;
    default:
        return -EROFS;
    }
}

static const struct vnode_ops dev_ops = {
    .read = dev_read,
    .write = dev_write,
};

static int devdir_lookup(struct vnode *dir, const char *name, struct vnode **out)
{
    UNUSED(dir);
    for (int i = 0; i < DEV_COUNT; i++) {
        enum dev_id id = dev_order[i];
        if (strcmp(dev_names[i], name) == 0) {
            vnode_ref(&dev_nodes[id]);
            *out = &dev_nodes[id];
            return 0;
        }
    }
    return -ENOENT;
}

static int devdir_readdir(struct vnode *dir, uint64_t index, struct vados_dirent *out)
{
    UNUSED(dir);
    if (index >= DEV_COUNT)
        return -ENOENT;
    strlcpy(out->name, dev_names[index], sizeof(out->name));
    out->inode = 1000 + index;
    out->size = 0;
    out->mode = VADOS_S_IFCHR;
    return 0;
}

static const struct vnode_ops devdir_ops = {
    .lookup = devdir_lookup,
    .readdir = devdir_readdir,
};

struct vnode *devfs_create_root(void)
{
    dev_root.type = VN_DIR;
    dev_root.ops = &devdir_ops;
    dev_root.inode = 999;
    dev_root.size = DEV_COUNT;
    dev_root.refcount = 1;
    for (int i = 0; i < DEV_COUNT; i++) {
        enum dev_id id = dev_order[i];
        dev_nodes[id].type = VN_DEV;
        dev_nodes[id].ops = &dev_ops;
        dev_nodes[id].data = (void *)(uint64_t)id;
        dev_nodes[id].inode = 1000 + (uint64_t)i;
        dev_nodes[id].refcount = 1; /* static: never released */
    }
    return &dev_root;
}
