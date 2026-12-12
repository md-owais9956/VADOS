#ifndef VADOS_BLOCKDEV_H
#define VADOS_BLOCKDEV_H

#include "types.h"
#include "abi/vados_abi.h"
#include "sync.h"

struct blockdev {
    char name[16];
    char model[41];
    uint64_t sectors;
    uint32_t sector_size;
    bool readonly;
    void *priv;
    int (*read)(struct blockdev *dev, uint64_t lba, uint32_t count, void *buf);
    int (*write)(struct blockdev *dev, uint64_t lba, uint32_t count, const void *buf);
    uint64_t reads, writes;         /* sectors transferred */
    uint64_t cache_hits;
    struct mutex lock;
};

void blockdev_register(struct blockdev *dev);
size_t blockdev_count(void);
struct blockdev *blockdev_get(size_t index);
struct blockdev *blockdev_find(const char *name);

/* Cached, serialised sector I/O (write-through cache). */
int blockdev_read(struct blockdev *dev, uint64_t lba, uint32_t count, void *buf);
int blockdev_write(struct blockdev *dev, uint64_t lba, uint32_t count, const void *buf);

void ata_init(void);

#endif
