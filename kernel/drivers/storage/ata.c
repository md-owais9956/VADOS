/*
 * ATA (IDE) disk driver, PIO mode, polling.
 *
 * Probes the four legacy positions (primary/secondary x master/slave) with
 * IDENTIFY DEVICE. ATAPI devices (the boot CD-ROM) answer with a signature
 * and are skipped. LBA28 is used where possible, LBA48 for larger disks.
 * Drive interrupts are masked (nIEN) and completion is polled; each channel
 * is serialised by the block layer's mutex.
 */
#include "blockdev.h"
#include "cpu.h"
#include "kprintf.h"
#include "kstring.h"
#include "log.h"

#define ATA_REG_DATA     0
#define ATA_REG_ERROR    1
#define ATA_REG_SECCOUNT 2
#define ATA_REG_LBA0     3
#define ATA_REG_LBA1     4
#define ATA_REG_LBA2     5
#define ATA_REG_DRIVE    6
#define ATA_REG_STATUS   7
#define ATA_REG_COMMAND  7

#define ATA_SR_ERR  0x01
#define ATA_SR_DRQ  0x08
#define ATA_SR_DF   0x20
#define ATA_SR_BSY  0x80

#define ATA_CMD_READ_PIO      0x20
#define ATA_CMD_READ_PIO_EXT  0x24
#define ATA_CMD_WRITE_PIO     0x30
#define ATA_CMD_WRITE_PIO_EXT 0x34
#define ATA_CMD_FLUSH         0xE7
#define ATA_CMD_FLUSH_EXT     0xEA
#define ATA_CMD_IDENTIFY      0xEC

struct ata_drive {
    uint16_t io, ctrl;
    bool slave;
    bool lba48;
    struct blockdev dev;
};

static struct ata_drive drives[4];

static void delay400ns(uint16_t ctrl)
{
    for (int i = 0; i < 4; i++)
        inb(ctrl);
}

static int wait_not_busy(uint16_t io)
{
    for (int i = 0; i < 2000000; i++) {
        uint8_t s = inb(io + ATA_REG_STATUS);
        if (!(s & ATA_SR_BSY))
            return 0;
        cpu_pause();
    }
    return -ETIMEDOUT;
}

static int wait_drq(uint16_t io)
{
    for (int i = 0; i < 2000000; i++) {
        uint8_t s = inb(io + ATA_REG_STATUS);
        if (s & (ATA_SR_ERR | ATA_SR_DF))
            return -EIO;
        if (!(s & ATA_SR_BSY) && (s & ATA_SR_DRQ))
            return 0;
        cpu_pause();
    }
    return -ETIMEDOUT;
}

static void select_lba(struct ata_drive *d, uint64_t lba, uint32_t count, bool write)
{
    uint16_t io = d->io;
    if (d->lba48) {
        outb(io + ATA_REG_DRIVE, (uint8_t)(0x40 | (d->slave ? 0x10 : 0)));
        delay400ns(d->ctrl);
        outb(io + ATA_REG_SECCOUNT, (uint8_t)(count >> 8));
        outb(io + ATA_REG_LBA0, (uint8_t)(lba >> 24));
        outb(io + ATA_REG_LBA1, (uint8_t)(lba >> 32));
        outb(io + ATA_REG_LBA2, (uint8_t)(lba >> 40));
        outb(io + ATA_REG_SECCOUNT, (uint8_t)count);
        outb(io + ATA_REG_LBA0, (uint8_t)lba);
        outb(io + ATA_REG_LBA1, (uint8_t)(lba >> 8));
        outb(io + ATA_REG_LBA2, (uint8_t)(lba >> 16));
        outb(io + ATA_REG_COMMAND, write ? ATA_CMD_WRITE_PIO_EXT : ATA_CMD_READ_PIO_EXT);
    } else {
        outb(io + ATA_REG_DRIVE, (uint8_t)(0xE0 | (d->slave ? 0x10 : 0) | ((lba >> 24) & 0x0F)));
        delay400ns(d->ctrl);
        outb(io + ATA_REG_SECCOUNT, (uint8_t)count);
        outb(io + ATA_REG_LBA0, (uint8_t)lba);
        outb(io + ATA_REG_LBA1, (uint8_t)(lba >> 8));
        outb(io + ATA_REG_LBA2, (uint8_t)(lba >> 16));
        outb(io + ATA_REG_COMMAND, write ? ATA_CMD_WRITE_PIO : ATA_CMD_READ_PIO);
    }
}

static int ata_rw(struct blockdev *bd, uint64_t lba, uint32_t count, void *buf, bool write)
{
    struct ata_drive *d = bd->priv;
    uint32_t max_per_cmd = d->lba48 ? 65535 : 255;
    uint8_t *p = buf;
    while (count) {
        uint32_t n = MIN(count, max_per_cmd);
        if (wait_not_busy(d->io) < 0)
            return -EIO;
        select_lba(d, lba, n, write);
        for (uint32_t s = 0; s < n; s++) {
            int r = wait_drq(d->io);
            if (r < 0) {
                klog_err("ATA: %s %s error at LBA %lu (status %02x, error %02x)", bd->name,
                         write ? "write" : "read", lba + s, inb(d->io + ATA_REG_STATUS), inb(d->io + ATA_REG_ERROR));
                return -EIO;
            }
            uint16_t *w = (uint16_t *)(p + (uint64_t)s * 512);
            if (write) {
                for (int i = 0; i < 256; i++)
                    outw(d->io + ATA_REG_DATA, w[i]);
            } else {
                for (int i = 0; i < 256; i++)
                    w[i] = inw(d->io + ATA_REG_DATA);
            }
        }
        if (write) {
            outb(d->io + ATA_REG_COMMAND, d->lba48 ? ATA_CMD_FLUSH_EXT : ATA_CMD_FLUSH);
            if (wait_not_busy(d->io) < 0)
                return -EIO;
        }
        lba += n;
        count -= n;
        p += (uint64_t)n * 512;
    }
    return 0;
}

static int ata_read(struct blockdev *bd, uint64_t lba, uint32_t count, void *buf)
{
    return ata_rw(bd, lba, count, buf, false);
}

static int ata_write(struct blockdev *bd, uint64_t lba, uint32_t count, const void *buf)
{
    return ata_rw(bd, lba, count, (void *)buf, true);
}

static bool identify(struct ata_drive *d, const char *name)
{
    uint16_t io = d->io;
    outb(d->ctrl, 0x02); /* nIEN: no interrupts, we poll */
    outb(io + ATA_REG_DRIVE, (uint8_t)(0xA0 | (d->slave ? 0x10 : 0)));
    delay400ns(d->ctrl);
    outb(io + ATA_REG_SECCOUNT, 0);
    outb(io + ATA_REG_LBA0, 0);
    outb(io + ATA_REG_LBA1, 0);
    outb(io + ATA_REG_LBA2, 0);
    outb(io + ATA_REG_COMMAND, ATA_CMD_IDENTIFY);
    if (inb(io + ATA_REG_STATUS) == 0)
        return false; /* no device */
    for (int i = 0; i < 1000000; i++) {
        uint8_t s = inb(io + ATA_REG_STATUS);
        if (s == 0xFF)
            return false; /* floating bus */
        if (!(s & ATA_SR_BSY))
            break;
    }
    if (inb(io + ATA_REG_LBA1) != 0 || inb(io + ATA_REG_LBA2) != 0)
        return false; /* ATAPI or SATA signature: not a plain ATA disk */
    if (wait_drq(io) < 0)
        return false;
    uint16_t id[256];
    for (int i = 0; i < 256; i++)
        id[i] = inw(io + ATA_REG_DATA);

    d->lba48 = id[83] & (1 << 10);
    uint64_t sectors = d->lba48 ? ((uint64_t)id[100] | ((uint64_t)id[101] << 16) | ((uint64_t)id[102] << 32))
                                : ((uint64_t)id[60] | ((uint64_t)id[61] << 16));
    if (!sectors)
        return false;
    /* model string: 40 bytes, byte-swapped words */
    char model[41];
    for (int i = 0; i < 20; i++) {
        model[i * 2] = (char)(id[27 + i] >> 8);
        model[i * 2 + 1] = (char)(id[27 + i] & 0xFF);
    }
    model[40] = 0;
    for (int i = 39; i >= 0 && model[i] == ' '; i--)
        model[i] = 0;

    struct blockdev *b = &d->dev;
    strlcpy(b->name, name, sizeof(b->name));
    strlcpy(b->model, model, sizeof(b->model));
    b->sectors = sectors;
    b->sector_size = 512;
    b->priv = d;
    b->read = ata_read;
    b->write = ata_write;
    blockdev_register(b);
    klog_ok("ATA: %s '%s' %lu MiB (%s, PIO)", name, model, sectors / 2048, d->lba48 ? "LBA48" : "LBA28");
    return true;
}

void ata_init(void)
{
    static const struct { uint16_t io, ctrl; bool slave; const char *name; } pos[4] = {
        { 0x1F0, 0x3F6, false, "hda" }, { 0x1F0, 0x3F6, true, "hdb" },
        { 0x170, 0x376, false, "hdc" }, { 0x170, 0x376, true, "hdd" },
    };
    int found = 0;
    for (int i = 0; i < 4; i++) {
        drives[i].io = pos[i].io;
        drives[i].ctrl = pos[i].ctrl;
        drives[i].slave = pos[i].slave;
        if (identify(&drives[i], pos[i].name))
            found++;
    }
    if (!found)
        klog_warn("ATA: no ATA disks found (persistent storage unavailable)");
}
