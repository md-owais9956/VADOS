/*
 * Initial RAM disk loader. The initrd is a POSIX ustar archive that Limine
 * loads as a boot module; its contents are unpacked into the ramfs through
 * the normal VFS API (directories first-come, regular files copied).
 */
#include "vfs.h"
#include "kstring.h"
#include "log.h"
#include "kprintf.h"

struct ustar_header {
    char name[100];
    char mode[8];
    char uid[8];
    char gid[8];
    char size[12];
    char mtime[12];
    char checksum[8];
    char typeflag;
    char linkname[100];
    char magic[6];
    char version[2];
    char uname[32];
    char gname[32];
    char devmajor[8];
    char devminor[8];
    char prefix[155];
    char pad[12];
} PACKED;

STATIC_ASSERT(sizeof(struct ustar_header) == 512, "ustar header is one block");

static uint64_t octal(const char *s, size_t n)
{
    uint64_t v = 0;
    for (size_t i = 0; i < n && s[i] >= '0' && s[i] <= '7'; i++)
        v = v * 8 + (uint64_t)(s[i] - '0');
    return v;
}

static bool header_valid(const struct ustar_header *h)
{
    uint64_t want = octal(h->checksum, sizeof(h->checksum));
    uint64_t sum = 0;
    const uint8_t *b = (const uint8_t *)h;
    for (size_t i = 0; i < 512; i++)
        sum += (i >= 148 && i < 156) ? ' ' : b[i];
    return sum == want;
}

int initrd_load(const void *data, size_t size, const char *target)
{
    const uint8_t *p = data;
    size_t off = 0;
    unsigned files = 0, dirs = 0;

    while (off + 512 <= size) {
        const struct ustar_header *h = (const void *)(p + off);
        if (h->name[0] == 0)
            break; /* end-of-archive marker */
        if (memcmp(h->magic, "ustar", 5) != 0 || !header_valid(h)) {
            klog_err("INITRD: corrupt archive header at offset %zu", off);
            return -EIO;
        }
        uint64_t fsize = octal(h->size, sizeof(h->size));
        if (off + 512 + fsize > size) {
            klog_err("INITRD: truncated archive");
            return -EIO;
        }

        char rel[VADOS_PATH_MAX], path[VADOS_PATH_MAX];
        rel[0] = 0;
        if (h->prefix[0]) {
            strlcpy(rel, h->prefix, MIN(sizeof(rel), sizeof(h->prefix) + 1));
            strlcat(rel, "/", sizeof(rel));
        }
        char name[101];
        memcpy(name, h->name, 100);
        name[100] = 0;
        strlcat(rel, name, sizeof(rel));
        const char *r = rel;
        while (r[0] == '.' && r[1] == '/')
            r += 2;
        snprintf(path, sizeof(path), "%s/%s", target, r);

        if (*r) {
            if (h->typeflag == '5') {
                int e = vfs_mkdir(path, "/");
                if (e == 0)
                    dirs++;
                else if (e != -EEXIST)
                    klog_warn("INITRD: mkdir %s: %s", path, vfs_strerror(e));
            } else if (h->typeflag == '0' || h->typeflag == 0) {
                int e = vfs_write_file(path, "/", p + off + 512, (size_t)fsize, false);
                if (e == 0)
                    files++;
                else
                    klog_warn("INITRD: write %s: %s", path, vfs_strerror(e));
            }
        }
        off += 512 + ALIGN_UP(fsize, 512);
    }
    klog_ok("INITRD: unpacked %u files and %u directories into %s", files, dirs, *target ? target : "/");
    return 0;
}
