/*
 * FAT32 filesystem driver (read/write).
 *
 * Supports: superfloppy volumes and MBR partitions (types 0x0B/0x0C),
 * cluster-chain I/O, long file names (read and write, VFAT LFN entries with
 * checksummed 8.3 aliases), NT lower-case flags for plain 8.3 names, file
 * creation/extension/truncation/deletion, directory creation/removal,
 * timestamps from the RTC, both FAT copies and the FSInfo free-cluster hint.
 *
 * Not supported: FAT12/FAT16, files larger than 4 GiB, rename.
 * All entry points run under the VFS archive lock, so no internal locking.
 */
#include "vfs.h"
#include "blockdev.h"
#include "heap.h"
#include "kprintf.h"
#include "kstring.h"
#include "log.h"
#include "timer.h"

#define ATTR_READ_ONLY 0x01
#define ATTR_HIDDEN    0x02
#define ATTR_SYSTEM    0x04
#define ATTR_VOLUME_ID 0x08
#define ATTR_DIRECTORY 0x10
#define ATTR_ARCHIVE   0x20
#define ATTR_LFN       0x0F

#define FAT_EOC   0x0FFFFFF8
#define FAT_MASK  0x0FFFFFFF
#define DIRENT_SIZE 32
#define LFN_MAX_ENTRIES 20

struct fat_dirent {
    uint8_t name[11];
    uint8_t attr;
    uint8_t nt_case;
    uint8_t ctime_tenth;
    uint16_t ctime, cdate, adate;
    uint16_t cluster_hi;
    uint16_t mtime, mdate;
    uint16_t cluster_lo;
    uint32_t size;
} PACKED;
STATIC_ASSERT(sizeof(struct fat_dirent) == 32, "FAT dirent is 32 bytes");

struct fat_fs {
    struct blockdev *dev;
    uint64_t part_lba;
    uint32_t spc;               /* sectors per cluster */
    uint32_t cluster_bytes;
    uint32_t num_fats;
    uint32_t fat_sectors;
    uint32_t root_cluster;
    uint32_t total_clusters;
    uint64_t fat_lba, data_lba;
    uint32_t fsinfo_sector;
    uint32_t free_clusters;
    uint32_t next_free;
    char label[12];
    struct fat_node *nodes;     /* vnode cache */
    struct fat_node *root;
};

struct dirloc {
    uint64_t lba;
    uint16_t off;
};

struct fat_node {
    struct vnode vn;
    struct fat_fs *fs;
    uint32_t first_cluster;
    struct dirloc loc;          /* where the short entry lives (unused for root) */
    bool is_root;
    struct fat_node *next;
};

static const struct vnode_ops fat_ops;

/* ---- low-level helpers ----------------------------------------------- */

static int read_sector(struct fat_fs *fs, uint64_t lba, void *buf)
{
    return blockdev_read(fs->dev, lba, 1, buf);
}

static int write_sector(struct fat_fs *fs, uint64_t lba, const void *buf)
{
    return blockdev_write(fs->dev, lba, 1, buf);
}

static uint64_t cluster_lba(struct fat_fs *fs, uint32_t c)
{
    return fs->data_lba + (uint64_t)(c - 2) * fs->spc;
}

static int fat_get(struct fat_fs *fs, uint32_t cluster, uint32_t *out)
{
    uint8_t sec[512];
    uint64_t off = (uint64_t)cluster * 4;
    int r = read_sector(fs, fs->fat_lba + off / 512, sec);
    if (r < 0)
        return r;
    uint32_t v;
    memcpy(&v, sec + off % 512, 4);
    *out = v & FAT_MASK;
    return 0;
}

static int fat_set(struct fat_fs *fs, uint32_t cluster, uint32_t value)
{
    uint8_t sec[512];
    uint64_t off = (uint64_t)cluster * 4;
    for (uint32_t f = 0; f < fs->num_fats; f++) {
        uint64_t lba = fs->fat_lba + (uint64_t)f * fs->fat_sectors + off / 512;
        int r = read_sector(fs, lba, sec);
        if (r < 0)
            return r;
        uint32_t old;
        memcpy(&old, sec + off % 512, 4);
        uint32_t v = (old & ~FAT_MASK) | (value & FAT_MASK);
        memcpy(sec + off % 512, &v, 4);
        r = write_sector(fs, lba, sec);
        if (r < 0)
            return r;
    }
    return 0;
}

static bool is_eoc(uint32_t v) { return v >= FAT_EOC; }

static int write_fsinfo(struct fat_fs *fs)
{
    if (!fs->fsinfo_sector || fs->fsinfo_sector == 0xFFFF)
        return 0;
    uint8_t sec[512];
    uint64_t lba = fs->part_lba + fs->fsinfo_sector;
    int r = read_sector(fs, lba, sec);
    if (r < 0)
        return r;
    if (memcmp(sec, "RRaA", 4) != 0 || memcmp(sec + 484, "rrAa", 4) != 0)
        return 0;
    memcpy(sec + 488, &fs->free_clusters, 4);
    memcpy(sec + 492, &fs->next_free, 4);
    return write_sector(fs, lba, sec);
}

static int zero_cluster(struct fat_fs *fs, uint32_t c)
{
    uint8_t zero[512];
    memset(zero, 0, sizeof(zero));
    for (uint32_t s = 0; s < fs->spc; s++) {
        int r = write_sector(fs, cluster_lba(fs, c) + s, zero);
        if (r < 0)
            return r;
    }
    return 0;
}

/* Allocate one cluster, link it after `prev` (0 = new chain). */
static int alloc_cluster(struct fat_fs *fs, uint32_t prev, bool zero, uint32_t *out)
{
    if (fs->free_clusters == 0)
        return -ENOSPC;
    uint32_t start = fs->next_free >= 2 && fs->next_free < fs->total_clusters + 2 ? fs->next_free : 2;
    uint32_t c = start;
    for (uint32_t n = 0; n < fs->total_clusters; n++) {
        uint32_t v;
        int r = fat_get(fs, c, &v);
        if (r < 0)
            return r;
        if (v == 0) {
            r = fat_set(fs, c, FAT_MASK); /* end of chain */
            if (r < 0)
                return r;
            if (prev && (r = fat_set(fs, prev, c)) < 0)
                return r;
            if (zero && (r = zero_cluster(fs, c)) < 0)
                return r;
            fs->free_clusters--;
            fs->next_free = c + 1;
            *out = c;
            return 0;
        }
        if (++c >= fs->total_clusters + 2)
            c = 2;
    }
    return -ENOSPC;
}

static int free_chain(struct fat_fs *fs, uint32_t c)
{
    unsigned guard = 0;
    while (c >= 2 && !is_eoc(c) && guard++ <= fs->total_clusters) {
        uint32_t next;
        int r = fat_get(fs, c, &next);
        if (r < 0)
            return r;
        if ((r = fat_set(fs, c, 0)) < 0)
            return r;
        fs->free_clusters++;
        if (c < fs->next_free)
            fs->next_free = c;
        c = next;
    }
    return 0;
}

/* Cluster at chain position `index` (0-based), or 0 if the chain is shorter. */
static int chain_nth(struct fat_fs *fs, uint32_t first, uint64_t index, uint32_t *out)
{
    uint32_t c = first;
    for (uint64_t i = 0; i < index; i++) {
        if (c < 2 || is_eoc(c)) {
            *out = 0;
            return 0;
        }
        int r = fat_get(fs, c, &c);
        if (r < 0)
            return r;
    }
    *out = (c < 2 || is_eoc(c)) ? 0 : c;
    return 0;
}

static void fat_timestamp_vals(uint16_t *date, uint16_t *time)
{
    struct rtc_time t;
    rtc_read(&t);
    *date = (uint16_t)(((t.year >= 1980 ? t.year - 1980 : 0) << 9) | (t.month << 5) | t.day);
    *time = (uint16_t)((t.hour << 11) | (t.minute << 5) | (t.second / 2));
}
/* packed-struct safe: go through locals */
#define fat_timestamp(dp, tp) do { uint16_t d_, t_; fat_timestamp_vals(&d_, &t_); *(dp) = d_; *(tp) = t_; } while (0)

static uint64_t fat_to_unix(uint16_t date, uint16_t time)
{
    static const uint16_t days_before[] = { 0, 31, 59, 90, 120, 151, 181, 212, 243, 273, 304, 334 };
    unsigned y = 1980 + (date >> 9), m = (date >> 5) & 15, d = date & 31;
    if (m < 1 || m > 12 || d < 1)
        return 0;
    uint64_t days = 0;
    for (unsigned yy = 1970; yy < y; yy++)
        days += (yy % 4 == 0 && (yy % 100 || yy % 400 == 0)) ? 366 : 365;
    days += days_before[m - 1] + d - 1;
    if (m > 2 && y % 4 == 0 && (y % 100 || y % 400 == 0))
        days++;
    return days * 86400 + (uint64_t)(time >> 11) * 3600 + ((time >> 5) & 63) * 60 + (time & 31) * 2;
}

/* ---- directory iteration ------------------------------------------------ */

struct dir_entry_info {
    struct fat_dirent de;
    struct dirloc loc;                  /* short entry */
    struct dirloc lfn_locs[LFN_MAX_ENTRIES];
    int lfn_count;
    char name[VADOS_NAME_MAX + 1];
};

/* Calls cb for each live entry; stops when cb returns non-zero (returned). */
typedef int (*dir_cb)(struct fat_fs *fs, struct dir_entry_info *e, void *ctx);

static uint8_t lfn_checksum(const uint8_t *short_name)
{
    uint8_t sum = 0;
    for (int i = 0; i < 11; i++)
        sum = (uint8_t)(((sum & 1) << 7) + (sum >> 1) + short_name[i]);
    return sum;
}

static void short_to_name(const struct fat_dirent *de, char *out)
{
    int n = 0;
    bool lower_base = de->nt_case & 0x08, lower_ext = de->nt_case & 0x10;
    for (int i = 0; i < 8 && de->name[i] != ' '; i++)
        out[n++] = lower_base ? (char)tolower(de->name[i]) : (char)de->name[i];
    if (de->name[0] == 0x05)
        out[0] = (char)0xE5;
    if (de->name[8] != ' ') {
        out[n++] = '.';
        for (int i = 8; i < 11 && de->name[i] != ' '; i++)
            out[n++] = lower_ext ? (char)tolower(de->name[i]) : (char)de->name[i];
    }
    out[n] = 0;
}

static int dir_iterate(struct fat_fs *fs, uint32_t first_cluster, dir_cb cb, void *ctx)
{
    struct dir_entry_info *info = kzalloc(sizeof(*info));
    uint8_t *sec = kmalloc(512);
    if (!info || !sec) {
        kfree(info);
        kfree(sec);
        return -ENOMEM;
    }
    uint16_t lfn_buf[LFN_MAX_ENTRIES * 13 + 1];
    uint8_t lfn_sum = 0;
    int lfn_expect = 0;
    int result = 0;
    uint32_t c = first_cluster;
    unsigned guard = 0;

    while (c >= 2 && !is_eoc(c) && guard++ <= fs->total_clusters) {
        for (uint32_t s = 0; s < fs->spc; s++) {
            uint64_t lba = cluster_lba(fs, c) + s;
            int r = read_sector(fs, lba, sec);
            if (r < 0) {
                result = r;
                goto out;
            }
            for (uint16_t off = 0; off < 512; off += DIRENT_SIZE) {
                struct fat_dirent *de = (struct fat_dirent *)(sec + off);
                if (de->name[0] == 0x00)
                    goto out;                    /* end of directory */
                if (de->name[0] == 0xE5) {
                    info->lfn_count = 0;
                    lfn_expect = 0;
                    continue;
                }
                if (de->attr == ATTR_LFN) {
                    uint8_t *raw = (uint8_t *)de;
                    int ord = raw[0] & 0x1F;
                    if (raw[0] & 0x40) {
                        info->lfn_count = 0;
                        lfn_expect = ord;
                        lfn_sum = raw[13];
                        memset(lfn_buf, 0, sizeof(lfn_buf));
                    }
                    if (ord < 1 || ord > LFN_MAX_ENTRIES || ord > lfn_expect || raw[13] != lfn_sum) {
                        info->lfn_count = 0;
                        lfn_expect = 0;
                        continue;
                    }
                    uint16_t *dst = lfn_buf + (ord - 1) * 13;
                    static const int pos[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
                    for (int k = 0; k < 13; k++)
                        memcpy(&dst[k], raw + pos[k], 2);
                    if (info->lfn_count < LFN_MAX_ENTRIES)
                        info->lfn_locs[info->lfn_count++] = (struct dirloc){ lba, off };
                    continue;
                }
                if (de->attr & ATTR_VOLUME_ID) {
                    info->lfn_count = 0;
                    lfn_expect = 0;
                    continue;
                }
                info->de = *de;
                info->loc = (struct dirloc){ lba, off };
                if (info->lfn_count && info->lfn_count == lfn_expect && lfn_checksum(de->name) == lfn_sum) {
                    int n = 0;
                    for (int k = 0; k < info->lfn_count * 13 && lfn_buf[k] && lfn_buf[k] != 0xFFFF && n < VADOS_NAME_MAX; k++)
                        info->name[n++] = lfn_buf[k] < 0x80 ? (char)lfn_buf[k] : '?';
                    info->name[n] = 0;
                } else {
                    info->lfn_count = 0;
                    short_to_name(de, info->name);
                }
                int cr = cb(fs, info, ctx);
                info->lfn_count = 0;
                lfn_expect = 0;
                if (cr) {
                    result = cr;
                    goto out;
                }
            }
        }
        int r = fat_get(fs, c, &c);
        if (r < 0) {
            result = r;
            break;
        }
    }
out:
    kfree(sec);
    kfree(info);
    return result;
}

/* ---- vnode cache --------------------------------------------------------- */

static struct fat_node *node_get(struct fat_fs *fs, const struct dir_entry_info *e)
{
    for (struct fat_node *n = fs->nodes; n; n = n->next)
        if (n->loc.lba == e->loc.lba && n->loc.off == e->loc.off) {
            vnode_ref(&n->vn);
            return n;
        }
    struct fat_node *n = kzalloc(sizeof(*n));
    if (!n)
        return NULL;
    n->fs = fs;
    n->loc = e->loc;
    n->first_cluster = ((uint32_t)e->de.cluster_hi << 16) | e->de.cluster_lo;
    n->vn.type = (e->de.attr & ATTR_DIRECTORY) ? VN_DIR : VN_FILE;
    n->vn.size = (e->de.attr & ATTR_DIRECTORY) ? 0 : e->de.size;
    n->vn.inode = (e->loc.lba << 4) | (e->loc.off / 32);
    n->vn.mtime = fat_to_unix(e->de.mdate, e->de.mtime);
    n->vn.ops = &fat_ops;
    n->vn.data = n;
    n->vn.mount = fs->root->vn.mount;
    n->vn.refcount = 1;
    n->next = fs->nodes;
    fs->nodes = n;
    return n;
}

static void fat_release(struct vnode *vn)
{
    struct fat_node *n = vn->data;
    if (n->is_root)
        return;
    struct fat_fs *fs = n->fs;
    for (struct fat_node **pp = &fs->nodes; *pp; pp = &(*pp)->next)
        if (*pp == n) {
            *pp = n->next;
            break;
        }
    kfree(n);
}

/* Rewrite size / first cluster / mtime of the node's directory entry. */
static int update_dirent(struct fat_node *n)
{
    if (n->is_root)
        return 0;
    uint8_t sec[512];
    int r = read_sector(n->fs, n->loc.lba, sec);
    if (r < 0)
        return r;
    struct fat_dirent *de = (struct fat_dirent *)(sec + n->loc.off);
    de->cluster_hi = (uint16_t)(n->first_cluster >> 16);
    de->cluster_lo = (uint16_t)n->first_cluster;
    if (n->vn.type == VN_FILE)
        de->size = (uint32_t)n->vn.size;
    fat_timestamp(&de->mdate, &de->mtime);
    de->adate = de->mdate;
    de->attr |= (n->vn.type == VN_FILE) ? ATTR_ARCHIVE : 0;
    n->vn.mtime = fat_to_unix(de->mdate, de->mtime);
    return write_sector(n->fs, n->loc.lba, sec);
}

/* ---- file data ------------------------------------------------------------ */

static ssize_t fat_read(struct vnode *vn, uint64_t off, void *buf, size_t len)
{
    struct fat_node *n = vn->data;
    struct fat_fs *fs = n->fs;
    if (off >= vn->size)
        return 0;
    len = (size_t)MIN((uint64_t)len, vn->size - off);
    uint8_t *sec = kmalloc(512);
    if (!sec)
        return -ENOMEM;
    size_t done = 0;
    uint32_t c;
    int r = chain_nth(fs, n->first_cluster, off / fs->cluster_bytes, &c);
    while (r == 0 && done < len && c) {
        uint32_t in_cluster = (uint32_t)((off + done) % fs->cluster_bytes);
        while (in_cluster < fs->cluster_bytes && done < len) {
            uint32_t s = in_cluster / 512, so = in_cluster % 512;
            size_t chunk = MIN((size_t)(512 - so), len - done);
            if ((r = read_sector(fs, cluster_lba(fs, c) + s, sec)) < 0)
                break;
            memcpy((uint8_t *)buf + done, sec + so, chunk);
            done += chunk;
            in_cluster += (uint32_t)chunk;
        }
        if (r < 0 || done >= len)
            break;
        r = fat_get(fs, c, &c);
        if (r == 0 && is_eoc(c))
            c = 0;
    }
    kfree(sec);
    if (r < 0 && done == 0)
        return r;
    return (ssize_t)done;
}

/* Make sure the chain covers `bytes`; returns the cluster count. */
static int ensure_clusters(struct fat_node *n, uint64_t bytes)
{
    struct fat_fs *fs = n->fs;
    uint64_t need = (bytes + fs->cluster_bytes - 1) / fs->cluster_bytes;
    if (need == 0)
        return 0;
    uint32_t c = n->first_cluster, last = 0;
    uint64_t have = 0;
    unsigned guard = 0;
    while (c >= 2 && !is_eoc(c) && guard++ <= fs->total_clusters) {
        have++;
        last = c;
        int r = fat_get(fs, c, &c);
        if (r < 0)
            return r;
    }
    while (have < need) {
        uint32_t nc;
        int r = alloc_cluster(fs, last, n->vn.type == VN_DIR, &nc);
        if (r < 0)
            return r;
        if (!n->first_cluster)
            n->first_cluster = nc;
        last = nc;
        have++;
    }
    return 0;
}

static ssize_t fat_write(struct vnode *vn, uint64_t off, const void *buf, size_t len)
{
    struct fat_node *n = vn->data;
    struct fat_fs *fs = n->fs;
    if (off + len > 0xFFFFFFFFULL)
        return -EFBIG;
    if (len == 0)
        return 0;
    uint64_t old_size = vn->size;
    int r = ensure_clusters(n, off + len);
    if (r < 0) {
        write_fsinfo(fs);
        return r;
    }
    uint8_t *sec = kmalloc(512);
    if (!sec)
        return -ENOMEM;
    /* zero-fill a gap between the old end and the write offset */
    uint64_t pos = MIN(old_size, off);
    size_t done = 0;
    while (pos < off + len) {
        uint32_t c;
        if ((r = chain_nth(fs, n->first_cluster, pos / fs->cluster_bytes, &c)) < 0 || !c) {
            r = r < 0 ? r : -EIO;
            break;
        }
        uint32_t in_cluster = (uint32_t)(pos % fs->cluster_bytes);
        uint32_t s = in_cluster / 512, so = in_cluster % 512;
        uint64_t lba = cluster_lba(fs, c) + s;
        size_t chunk = (size_t)MIN((uint64_t)(512 - so), off + len - pos);
        bool partial = so != 0 || chunk != 512;
        if (partial && (r = read_sector(fs, lba, sec)) < 0)
            break;
        if (pos < off) {
            chunk = (size_t)MIN((uint64_t)chunk, off - pos);
            memset(sec + so, 0, chunk);
        } else {
            memcpy(sec + so, (const uint8_t *)buf + done, chunk);
            done += chunk;
        }
        if ((r = write_sector(fs, lba, sec)) < 0)
            break;
        pos += chunk;
    }
    kfree(sec);
    if (off + done > vn->size)
        vn->size = off + done;
    int r2 = update_dirent(n);
    write_fsinfo(fs);
    if (done == 0)
        return r < 0 ? r : r2;
    return (ssize_t)done;
}

static int fat_truncate(struct vnode *vn, uint64_t size)
{
    struct fat_node *n = vn->data;
    struct fat_fs *fs = n->fs;
    if (size >= vn->size) {
        if (size == vn->size)
            return 0;
        int r = ensure_clusters(n, size);
        if (r < 0)
            return r;
        vn->size = size;
        return update_dirent(n);
    }
    uint64_t keep = (size + fs->cluster_bytes - 1) / fs->cluster_bytes;
    int r;
    if (keep == 0) {
        r = free_chain(fs, n->first_cluster);
        n->first_cluster = 0;
    } else {
        uint32_t last;
        r = chain_nth(fs, n->first_cluster, keep - 1, &last);
        if (r == 0 && last) {
            uint32_t rest;
            r = fat_get(fs, last, &rest);
            if (r == 0)
                r = fat_set(fs, last, FAT_MASK);
            if (r == 0 && !is_eoc(rest))
                r = free_chain(fs, rest);
        }
    }
    if (r < 0)
        return r;
    vn->size = size;
    r = update_dirent(n);
    write_fsinfo(fs);
    return r;
}

/* ---- lookup / readdir ---------------------------------------------------- */

struct find_ctx {
    const char *name;
    struct dir_entry_info found;
    bool ok;
    uint64_t index, target;
};

static int find_cb(struct fat_fs *fs, struct dir_entry_info *e, void *vctx)
{
    struct find_ctx *ctx = vctx;
    char short_name[13];
    short_to_name(&e->de, short_name);
    if (strcasecmp(e->name, ctx->name) == 0 || strcasecmp(short_name, ctx->name) == 0) {
        ctx->found = *e;
        ctx->ok = true;
        return 1;
    }
    return 0;
}

static int find_entry(struct fat_node *dir, const char *name, struct dir_entry_info *out)
{
    if (strcmp(name, ".") == 0 || strcmp(name, "..") == 0)
        return -ENOENT; /* the VFS normalises these away */
    struct find_ctx *ctx = kzalloc(sizeof(*ctx));
    if (!ctx)
        return -ENOMEM;
    ctx->name = name;
    int r = dir_iterate(dir->fs, dir->first_cluster, find_cb, ctx);
    bool ok = ctx->ok;
    if (ok)
        *out = ctx->found;
    kfree(ctx);
    if (r < 0)
        return r;
    return ok ? 0 : -ENOENT;
}

static int fat_lookup(struct vnode *dirvn, const char *name, struct vnode **out)
{
    struct fat_node *dir = dirvn->data;
    struct dir_entry_info *e = kmalloc(sizeof(*e));
    if (!e)
        return -ENOMEM;
    int r = find_entry(dir, name, e);
    if (r == 0) {
        struct fat_node *n = node_get(dir->fs, e);
        if (!n)
            r = -ENOMEM;
        else
            *out = &n->vn;
    }
    kfree(e);
    return r;
}

static int readdir_cb(struct fat_fs *fs, struct dir_entry_info *e, void *vctx)
{
    struct find_ctx *ctx = vctx;
    if (e->name[0] == '.' && (e->name[1] == 0 || (e->name[1] == '.' && e->name[2] == 0)))
        return 0;
    if (ctx->index++ == ctx->target) {
        ctx->found = *e;
        ctx->ok = true;
        return 1;
    }
    return 0;
}

static int fat_readdir(struct vnode *dirvn, uint64_t index, struct vados_dirent *out)
{
    struct fat_node *dir = dirvn->data;
    struct find_ctx *ctx = kzalloc(sizeof(*ctx));
    if (!ctx)
        return -ENOMEM;
    ctx->target = index;
    int r = dir_iterate(dir->fs, dir->first_cluster, readdir_cb, ctx);
    if (r >= 0 && ctx->ok) {
        strlcpy(out->name, ctx->found.name, sizeof(out->name));
        out->size = ctx->found.de.size;
        out->mode = (ctx->found.de.attr & ATTR_DIRECTORY) ? VADOS_S_IFDIR : VADOS_S_IFREG;
        out->inode = (ctx->found.loc.lba << 4) | (ctx->found.loc.off / 32);
        r = 0;
    } else if (r >= 0) {
        r = -ENOENT;
    }
    kfree(ctx);
    return r;
}

/* ---- creating entries ------------------------------------------------------ */

static bool valid_char(char c)
{
    return isalnum(c) || strchr("!#$%&'()-@^_`{}~", c) != NULL;
}

/* Try to express `name` as a plain 8.3 entry; sets NT case flags. */
static bool make_short(const char *name, uint8_t out[11], uint8_t *nt_case)
{
    memset(out, ' ', 11);
    const char *dot = strrchr(name, '.');
    size_t blen = dot ? (size_t)(dot - name) : strlen(name);
    size_t elen = dot ? strlen(dot + 1) : 0;
    if (blen == 0 || blen > 8 || elen > 3 || (dot && elen == 0))
        return false;
    bool b_up = false, b_lo = false, e_up = false, e_lo = false;
    for (size_t i = 0; i < blen; i++) {
        char c = name[i];
        if (!valid_char(c))
            return false;
        b_up |= c >= 'A' && c <= 'Z';
        b_lo |= c >= 'a' && c <= 'z';
        out[i] = (uint8_t)toupper(c);
    }
    for (size_t i = 0; i < elen; i++) {
        char c = dot[1 + i];
        if (!valid_char(c))
            return false;
        e_up |= c >= 'A' && c <= 'Z';
        e_lo |= c >= 'a' && c <= 'z';
        out[8 + i] = (uint8_t)toupper(c);
    }
    if ((b_up && b_lo) || (e_up && e_lo))
        return false; /* mixed case needs a long name */
    *nt_case = (uint8_t)((b_lo ? 0x08 : 0) | (e_lo ? 0x10 : 0));
    return true;
}

struct short_check_ctx {
    const uint8_t *short_name;
    bool exists;
};

static int short_exists_cb(struct fat_fs *fs, struct dir_entry_info *e, void *vctx)
{
    struct short_check_ctx *c = vctx;
    if (memcmp(e->de.name, c->short_name, 11) == 0) {
        c->exists = true;
        return 1;
    }
    return 0;
}

static int make_alias(struct fat_node *dir, const char *name, uint8_t out[11])
{
    memset(out, ' ', 11);
    const char *dot = strrchr(name, '.');
    int n = 0;
    for (const char *p = name; *p && p != dot && n < 6; p++)
        if (valid_char(*p))
            out[n++] = (uint8_t)toupper(*p);
    if (n == 0)
        out[n++] = '_';
    if (dot) {
        int k = 0;
        for (const char *p = dot + 1; *p && k < 3; p++)
            if (valid_char(*p))
                out[8 + k++] = (uint8_t)toupper(*p);
    }
    for (int seq = 1; seq < 1000; seq++) {
        char tail[8];
        int tl = snprintf(tail, sizeof(tail), "~%d", seq);
        int base = MIN(n, 8 - tl);
        uint8_t cand[11];
        memcpy(cand, out, 11);
        for (int i = 0; i < tl; i++)
            cand[base + i] = (uint8_t)tail[i];
        for (int i = base + tl; i < 8; i++)
            cand[i] = ' ';
        struct short_check_ctx c = { cand, false };
        int r = dir_iterate(dir->fs, dir->first_cluster, short_exists_cb, &c);
        if (r < 0)
            return r;
        if (!c.exists) {
            memcpy(out, cand, 11);
            return 0;
        }
    }
    return -EEXIST;
}

/* Collect `count` consecutive free directory slots, growing the directory. */
static int find_free_slots(struct fat_node *dir, int count, struct dirloc *locs)
{
    struct fat_fs *fs = dir->fs;
    uint8_t sec[512];
    int run = 0;
    uint32_t c = dir->first_cluster, last = 0;
    unsigned guard = 0;
    while (c >= 2 && !is_eoc(c) && guard++ <= fs->total_clusters) {
        for (uint32_t s = 0; s < fs->spc; s++) {
            uint64_t lba = cluster_lba(fs, c) + s;
            int r = read_sector(fs, lba, sec);
            if (r < 0)
                return r;
            for (uint16_t off = 0; off < 512; off += 32) {
                if (sec[off] == 0x00 || sec[off] == 0xE5) {
                    locs[run++] = (struct dirloc){ lba, off };
                    if (run == count)
                        return 0;
                } else {
                    run = 0;
                }
            }
        }
        last = c;
        int r = fat_get(fs, c, &c);
        if (r < 0)
            return r;
    }
    /* grow the directory by one zeroed cluster */
    uint32_t nc;
    int r = alloc_cluster(fs, last, true, &nc);
    if (r < 0)
        return r;
    for (uint32_t s = 0; s < fs->spc && run < count; s++)
        for (uint16_t off = 0; off < 512 && run < count; off += 32)
            locs[run++] = (struct dirloc){ cluster_lba(fs, nc) + s, off };
    return run == count ? 0 : -ENOSPC;
}

static int write_entry(struct fat_fs *fs, struct dirloc loc, const void *entry)
{
    uint8_t sec[512];
    int r = read_sector(fs, loc.lba, sec);
    if (r < 0)
        return r;
    memcpy(sec + loc.off, entry, 32);
    return write_sector(fs, loc.lba, sec);
}

static int fat_create(struct vnode *dirvn, const char *name, enum vnode_type type, struct vnode **out)
{
    struct fat_node *dir = dirvn->data;
    struct fat_fs *fs = dir->fs;
    size_t nlen = strlen(name);
    if (nlen == 0 || nlen > 255)
        return -ENAMETOOLONG;
    for (const char *p = name; *p; p++)
        if ((uint8_t)*p < 0x20 || (uint8_t)*p >= 0x7F || strchr("\"*/:<>?\\|", *p))
            return -EINVAL;

    struct dir_entry_info *e = kzalloc(sizeof(*e));
    if (!e)
        return -ENOMEM;
    int r = find_entry(dir, name, e);
    if (r == 0) {
        kfree(e);
        return -EEXIST;
    }

    struct fat_dirent de;
    memset(&de, 0, sizeof(de));
    uint8_t nt_case = 0;
    bool need_lfn = !make_short(name, de.name, &nt_case);
    if (need_lfn && (r = make_alias(dir, name, de.name)) < 0) {
        kfree(e);
        return r;
    }
    de.nt_case = need_lfn ? 0 : nt_case;
    de.attr = type == VN_DIR ? ATTR_DIRECTORY : ATTR_ARCHIVE;
    fat_timestamp(&de.cdate, &de.ctime);
    de.mdate = de.adate = de.cdate;
    de.mtime = de.ctime;

    uint32_t dir_cluster = 0;
    if (type == VN_DIR) {
        if ((r = alloc_cluster(fs, 0, true, &dir_cluster)) < 0) {
            kfree(e);
            return r;
        }
        de.cluster_hi = (uint16_t)(dir_cluster >> 16);
        de.cluster_lo = (uint16_t)dir_cluster;
        /* "." and ".." */
        struct fat_dirent dots[2];
        memset(dots, 0, sizeof(dots));
        memset(dots[0].name, ' ', 11);
        memset(dots[1].name, ' ', 11);
        dots[0].name[0] = '.';
        dots[1].name[0] = dots[1].name[1] = '.';
        dots[0].attr = dots[1].attr = ATTR_DIRECTORY;
        dots[0].cluster_hi = de.cluster_hi;
        dots[0].cluster_lo = de.cluster_lo;
        uint32_t parent = dir->is_root ? 0 : dir->first_cluster;
        dots[1].cluster_hi = (uint16_t)(parent >> 16);
        dots[1].cluster_lo = (uint16_t)parent;
        for (int i = 0; i < 2; i++) {
            dots[i].cdate = dots[i].mdate = dots[i].adate = de.cdate;
            dots[i].ctime = dots[i].mtime = de.ctime;
        }
        uint8_t sec[512];
        memset(sec, 0, sizeof(sec));
        memcpy(sec, dots, sizeof(dots));
        if ((r = write_sector(fs, cluster_lba(fs, dir_cluster), sec)) < 0) {
            kfree(e);
            return r;
        }
    }

    int lfn_entries = need_lfn ? (int)((nlen + 12) / 13) : 0;
    struct dirloc locs[LFN_MAX_ENTRIES + 1];
    r = find_free_slots(dir, lfn_entries + 1, locs);
    if (r < 0) {
        if (dir_cluster)
            free_chain(fs, dir_cluster);
        kfree(e);
        write_fsinfo(fs);
        return r;
    }
    uint8_t sum = lfn_checksum(de.name);
    for (int i = 0; i < lfn_entries; i++) {
        int ord = lfn_entries - i;              /* written last-part first */
        uint8_t lfn[32];
        memset(lfn, 0, sizeof(lfn));
        lfn[0] = (uint8_t)(ord | (i == 0 ? 0x40 : 0));
        lfn[11] = ATTR_LFN;
        lfn[13] = sum;
        static const int pos[13] = { 1, 3, 5, 7, 9, 14, 16, 18, 20, 22, 24, 28, 30 };
        for (int k = 0; k < 13; k++) {
            size_t ci = (size_t)(ord - 1) * 13 + (size_t)k;
            uint16_t ch = ci < nlen ? (uint8_t)name[ci] : (ci == nlen ? 0x0000 : 0xFFFF);
            memcpy(lfn + pos[k], &ch, 2);
        }
        if ((r = write_entry(fs, locs[i], lfn)) < 0)
            break;
    }
    if (r == 0)
        r = write_entry(fs, locs[lfn_entries], &de);
    write_fsinfo(fs);
    if (r < 0) {
        kfree(e);
        return r;
    }

    /* look it up again to obtain a cached vnode */
    memset(e, 0, sizeof(*e));
    e->de = de;
    e->loc = locs[lfn_entries];
    struct fat_node *n = node_get(fs, e);
    kfree(e);
    if (!n)
        return -ENOMEM;
    dirvn->mtime = rtc_unix_time();
    *out = &n->vn;
    return 0;
}

static int empty_cb(struct fat_fs *fs, struct dir_entry_info *e, void *vctx)
{
    bool *has = vctx;
    if (e->name[0] == '.' && (e->name[1] == 0 || (e->name[1] == '.' && e->name[2] == 0)))
        return 0;
    *has = true;
    return 1;
}

static int fat_unlink(struct vnode *dirvn, const char *name)
{
    struct fat_node *dir = dirvn->data;
    struct fat_fs *fs = dir->fs;
    struct dir_entry_info *e = kmalloc(sizeof(*e));
    if (!e)
        return -ENOMEM;
    int r = find_entry(dir, name, e);
    if (r < 0) {
        kfree(e);
        return r;
    }
    uint32_t first = ((uint32_t)e->de.cluster_hi << 16) | e->de.cluster_lo;
    if (e->de.attr & ATTR_DIRECTORY) {
        bool has_entries = false;
        r = dir_iterate(fs, first, empty_cb, &has_entries);
        if (r < 0 || has_entries) {
            kfree(e);
            return r < 0 ? r : -ENOTEMPTY;
        }
    }
    /* refuse to delete a file that is open */
    for (struct fat_node *n = fs->nodes; n; n = n->next)
        if (n->loc.lba == e->loc.lba && n->loc.off == e->loc.off && n->vn.refcount > 0) {
            kfree(e);
            return -EBUSY;
        }
    uint8_t deleted[32];
    memcpy(deleted, &e->de, 32);
    deleted[0] = 0xE5;
    r = write_entry(fs, e->loc, deleted);
    for (int i = 0; r == 0 && i < e->lfn_count; i++) {
        uint8_t sec[512];
        if ((r = read_sector(fs, e->lfn_locs[i].lba, sec)) < 0)
            break;
        sec[e->lfn_locs[i].off] = 0xE5;
        r = write_sector(fs, e->lfn_locs[i].lba, sec);
    }
    if (r == 0 && first >= 2)
        r = free_chain(fs, first);
    write_fsinfo(fs);
    kfree(e);
    return r;
}

static const struct vnode_ops fat_ops = {
    .read = fat_read,
    .write = fat_write,
    .lookup = fat_lookup,
    .create = fat_create,
    .unlink = fat_unlink,
    .readdir = fat_readdir,
    .truncate = fat_truncate,
    .release = fat_release,
};

/* ---- mount ------------------------------------------------------------------ */

static int fat_statfs(struct fs_mount *m, uint64_t *total, uint64_t *free_bytes)
{
    struct fat_fs *fs = m->fsdata;
    *total = (uint64_t)fs->total_clusters * fs->cluster_bytes;
    *free_bytes = (uint64_t)fs->free_clusters * fs->cluster_bytes;
    return 0;
}

static int fat_sync(struct fs_mount *m)
{
    return write_fsinfo(m->fsdata);
}

static bool looks_fat32(const uint8_t *bs)
{
    uint16_t bps;
    memcpy(&bps, bs + 11, 2);
    return bs[510] == 0x55 && bs[511] == 0xAA && bps == 512 && memcmp(bs + 82, "FAT32   ", 8) == 0;
}

int fat32_mount(struct blockdev *dev, const char *path)
{
    uint8_t bs[512];
    if (blockdev_read(dev, 0, 1, bs) < 0)
        return -EIO;
    uint64_t part = 0;
    if (!looks_fat32(bs)) {
        /* MBR: look for a FAT32 partition */
        bool found = false;
        for (int i = 0; i < 4; i++) {
            const uint8_t *pe = bs + 446 + i * 16;
            if (pe[4] == 0x0B || pe[4] == 0x0C) {
                uint32_t start;
                memcpy(&start, pe + 8, 4);
                part = start;
                found = true;
                break;
            }
        }
        if (!found || blockdev_read(dev, part, 1, bs) < 0 || !looks_fat32(bs))
            return -ENODEV;
    }

    struct fat_fs *fs = kzalloc(sizeof(*fs));
    if (!fs)
        return -ENOMEM;
    uint16_t reserved, fsinfo;
    uint32_t total16, total32, fat_size, root;
    memcpy(&reserved, bs + 14, 2);
    memcpy(&total16, bs + 19, 2);
    total16 &= 0xFFFF;
    memcpy(&total32, bs + 32, 4);
    memcpy(&fat_size, bs + 36, 4);
    memcpy(&root, bs + 44, 4);
    memcpy(&fsinfo, bs + 48, 2);
    fs->dev = dev;
    fs->part_lba = part;
    fs->spc = bs[13];
    fs->num_fats = bs[16];
    fs->fat_sectors = fat_size;
    fs->root_cluster = root;
    fs->cluster_bytes = fs->spc * 512;
    fs->fat_lba = part + reserved;
    fs->data_lba = fs->fat_lba + (uint64_t)fs->num_fats * fat_size;
    fs->fsinfo_sector = fsinfo;
    uint32_t total = total16 ? total16 : total32;
    if (fs->spc == 0 || fs->num_fats == 0 || total <= reserved + fs->num_fats * fat_size) {
        kfree(fs);
        return -ENODEV;
    }
    fs->total_clusters = (uint32_t)((total - (fs->data_lba - part)) / fs->spc);
    memcpy(fs->label, bs + 71, 11);
    fs->label[11] = 0;
    for (int i = 10; i >= 0 && fs->label[i] == ' '; i--)
        fs->label[i] = 0;

    /* count free clusters (authoritative; the FSInfo value is only a hint) */
    uint8_t *sec = kmalloc(512);
    if (!sec) {
        kfree(fs);
        return -ENOMEM;
    }
    uint32_t free_count = 0, first_free = 0;
    uint64_t entries = (uint64_t)fs->total_clusters + 2;
    for (uint64_t s = 0; s * 128 < entries; s++) {
        if (blockdev_read(dev, fs->fat_lba + s, 1, sec) < 0) {
            kfree(sec);
            kfree(fs);
            return -EIO;
        }
        for (uint32_t i = 0; i < 128; i++) {
            uint64_t c = s * 128 + i;
            if (c < 2 || c >= entries)
                continue;
            uint32_t v;
            memcpy(&v, sec + i * 4, 4);
            if ((v & FAT_MASK) == 0) {
                free_count++;
                if (!first_free)
                    first_free = (uint32_t)c;
            }
        }
    }
    kfree(sec);
    fs->free_clusters = free_count;
    fs->next_free = first_free ? first_free : 2;

    struct fat_node *rootn = kzalloc(sizeof(*rootn));
    if (!rootn) {
        kfree(fs);
        return -ENOMEM;
    }
    rootn->fs = fs;
    rootn->is_root = true;
    rootn->first_cluster = root;
    rootn->vn.type = VN_DIR;
    rootn->vn.ops = &fat_ops;
    rootn->vn.data = rootn;
    rootn->vn.refcount = 1;
    rootn->vn.inode = 1;
    fs->root = rootn;

    int r = vfs_mount(path, "fat32", &rootn->vn, fs, fat_statfs, fat_sync);
    if (r < 0) {
        kfree(rootn);
        kfree(fs);
        return r;
    }
    write_fsinfo(fs);
    klog_ok("FAT32: volume '%s' on %s: %u clusters of %u bytes, %u free (%lu MiB)", fs->label, dev->name,
            fs->total_clusters, fs->cluster_bytes, fs->free_clusters,
            (uint64_t)fs->free_clusters * fs->cluster_bytes / (1024 * 1024));
    return 0;
}
