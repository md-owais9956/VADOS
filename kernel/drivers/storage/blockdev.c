/* Block device registry and a small write-through sector cache. */
#include "blockdev.h"
#include "kstring.h"
#include "log.h"

#define MAX_BLOCKDEVS 8
#define CACHE_ENTRIES 128

static struct blockdev *devs[MAX_BLOCKDEVS];
static size_t ndevs;

struct cache_entry {
    struct blockdev *dev;
    uint64_t lba;
    uint64_t stamp;
    bool valid;
    uint8_t data[512];
};
static struct cache_entry cache[CACHE_ENTRIES];
static uint64_t clock_stamp;

void blockdev_register(struct blockdev *dev)
{
    if (ndevs >= MAX_BLOCKDEVS)
        return;
    dev->lock = (struct mutex)MUTEX_INIT("blockdev");
    devs[ndevs++] = dev;
}

size_t blockdev_count(void) { return ndevs; }
struct blockdev *blockdev_get(size_t i) { return i < ndevs ? devs[i] : NULL; }

struct blockdev *blockdev_find(const char *name)
{
    for (size_t i = 0; i < ndevs; i++)
        if (strcmp(devs[i]->name, name) == 0)
            return devs[i];
    return NULL;
}

static struct cache_entry *cache_lookup(struct blockdev *dev, uint64_t lba)
{
    for (int i = 0; i < CACHE_ENTRIES; i++)
        if (cache[i].valid && cache[i].dev == dev && cache[i].lba == lba)
            return &cache[i];
    return NULL;
}

static void cache_store(struct blockdev *dev, uint64_t lba, const void *data)
{
    struct cache_entry *e = cache_lookup(dev, lba);
    if (!e) {
        e = &cache[0];
        for (int i = 0; i < CACHE_ENTRIES; i++) {
            if (!cache[i].valid) {
                e = &cache[i];
                break;
            }
            if (cache[i].stamp < e->stamp)
                e = &cache[i];
        }
    }
    e->dev = dev;
    e->lba = lba;
    e->valid = true;
    e->stamp = ++clock_stamp;
    memcpy(e->data, data, 512);
}

int blockdev_read(struct blockdev *dev, uint64_t lba, uint32_t count, void *buf)
{
    if (lba + count > dev->sectors)
        return -EIO;
    mutex_lock(&dev->lock);
    int r = 0;
    if (count == 1 && dev->sector_size == 512) {
        struct cache_entry *e = cache_lookup(dev, lba);
        if (e) {
            memcpy(buf, e->data, 512);
            e->stamp = ++clock_stamp;
            dev->cache_hits++;
            mutex_unlock(&dev->lock);
            return 0;
        }
    }
    r = dev->read(dev, lba, count, buf);
    if (r == 0) {
        dev->reads += count;
        if (dev->sector_size == 512)
            for (uint32_t i = 0; i < count && i < 8; i++)
                cache_store(dev, lba + i, (uint8_t *)buf + i * 512);
    }
    mutex_unlock(&dev->lock);
    return r;
}

int blockdev_write(struct blockdev *dev, uint64_t lba, uint32_t count, const void *buf)
{
    if (dev->readonly)
        return -EROFS;
    if (lba + count > dev->sectors)
        return -EIO;
    mutex_lock(&dev->lock);
    int r = dev->write(dev, lba, count, buf);
    if (r == 0) {
        dev->writes += count;
        if (dev->sector_size == 512)
            for (uint32_t i = 0; i < count; i++) {
                if (i < 8 || cache_lookup(dev, lba + i))
                    cache_store(dev, lba + i, (const uint8_t *)buf + i * 512);
            }
    } else {
        /* drop possibly stale entries */
        for (uint32_t i = 0; i < count; i++) {
            struct cache_entry *e = cache_lookup(dev, lba + i);
            if (e)
                e->valid = false;
        }
    }
    mutex_unlock(&dev->lock);
    return r;
}
