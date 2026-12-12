/* PCI bus enumeration via configuration mechanism #1 (ports 0xCF8/0xCFC). */
#include "pci.h"
#include "cpu.h"
#include "log.h"

#define PCI_ADDR 0xCF8
#define PCI_DATA 0xCFC
#define MAX_PCI_DEVICES 64

static struct pci_device devices[MAX_PCI_DEVICES];
static size_t device_count;

static uint32_t cfg_addr(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off)
{
    return (1u << 31) | ((uint32_t)bus << 16) | ((uint32_t)slot << 11) | ((uint32_t)func << 8) | (off & 0xFC);
}

uint32_t pci_read32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off)
{
    uint64_t f = irq_save();
    outl(PCI_ADDR, cfg_addr(bus, slot, func, off));
    uint32_t v = inl(PCI_DATA);
    irq_restore(f);
    return v;
}

uint16_t pci_read16(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off)
{
    return (uint16_t)(pci_read32(bus, slot, func, off) >> ((off & 2) * 8));
}

void pci_write32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off, uint32_t v)
{
    uint64_t f = irq_save();
    outl(PCI_ADDR, cfg_addr(bus, slot, func, off));
    outl(PCI_DATA, v);
    irq_restore(f);
}

void pci_write16(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off, uint16_t v)
{
    uint32_t old = pci_read32(bus, slot, func, off);
    unsigned shift = (off & 2) * 8;
    old &= ~(0xFFFFu << shift);
    old |= (uint32_t)v << shift;
    pci_write32(bus, slot, func, off, old);
}

void pci_enable_device(const struct pci_device *d)
{
    uint16_t cmd = pci_read16(d->bus, d->slot, d->func, 0x04);
    cmd |= 0x0007; /* I/O space, memory space, bus master */
    cmd &= (uint16_t)~0x0400; /* make sure legacy INTx is not disabled */
    pci_write16(d->bus, d->slot, d->func, 0x04, cmd);
}

static void probe(uint8_t bus, uint8_t slot, uint8_t func)
{
    uint32_t id = pci_read32(bus, slot, func, 0);
    if ((id & 0xFFFF) == 0xFFFF || device_count >= MAX_PCI_DEVICES)
        return;
    struct pci_device *d = &devices[device_count++];
    d->bus = bus;
    d->slot = slot;
    d->func = func;
    d->vendor_id = id & 0xFFFF;
    d->device_id = id >> 16;
    uint32_t cls = pci_read32(bus, slot, func, 0x08);
    d->revision = cls & 0xFF;
    d->prog_if = (cls >> 8) & 0xFF;
    d->subclass = (cls >> 16) & 0xFF;
    d->class_code = cls >> 24;
    d->irq_line = pci_read32(bus, slot, func, 0x3C) & 0xFF;
    for (int i = 0; i < 6; i++)
        d->bar[i] = pci_read32(bus, slot, func, (uint8_t)(0x10 + i * 4));
}

void pci_init(void)
{
    device_count = 0;
    for (unsigned bus = 0; bus < 256; bus++) {
        for (uint8_t slot = 0; slot < 32; slot++) {
            uint32_t id = pci_read32((uint8_t)bus, slot, 0, 0);
            if ((id & 0xFFFF) == 0xFFFF)
                continue;
            uint8_t header = (pci_read32((uint8_t)bus, slot, 0, 0x0C) >> 16) & 0xFF;
            uint8_t funcs = (header & 0x80) ? 8 : 1;
            for (uint8_t fn = 0; fn < funcs; fn++)
                probe((uint8_t)bus, slot, fn);
        }
    }
    klog_ok("PCI: %zu device(s) enumerated", device_count);
    for (size_t i = 0; i < device_count; i++) {
        struct pci_device *d = &devices[i];
        klog_info("PCI: %02x:%02x.%x %04x:%04x %s (%s)", d->bus, d->slot, d->func, d->vendor_id, d->device_id,
                  pci_class_name(d->class_code, d->subclass), pci_vendor_name(d->vendor_id));
    }
}

size_t pci_count(void) { return device_count; }
const struct pci_device *pci_get(size_t i) { return i < device_count ? &devices[i] : NULL; }

const struct pci_device *pci_find(uint16_t vendor, uint16_t device)
{
    for (size_t i = 0; i < device_count; i++)
        if (devices[i].vendor_id == vendor && devices[i].device_id == device)
            return &devices[i];
    return NULL;
}

const struct pci_device *pci_find_class(uint8_t class_code, uint8_t subclass)
{
    for (size_t i = 0; i < device_count; i++)
        if (devices[i].class_code == class_code && devices[i].subclass == subclass)
            return &devices[i];
    return NULL;
}

const char *pci_class_name(uint8_t c, uint8_t s)
{
    switch (c) {
    case 0x01:
        switch (s) {
        case 0x01: return "IDE controller";
        case 0x06: return "SATA controller";
        case 0x08: return "NVMe controller";
        default: return "Mass storage controller";
        }
    case 0x02: return s == 0x00 ? "Ethernet controller" : "Network controller";
    case 0x03: return s == 0x00 ? "VGA display controller" : "Display controller";
    case 0x04: return s == 0x01 ? "Audio device" : s == 0x03 ? "HD audio controller" : "Multimedia device";
    case 0x05: return "Memory controller";
    case 0x06:
        switch (s) {
        case 0x00: return "Host bridge";
        case 0x01: return "ISA bridge";
        case 0x04: return "PCI-to-PCI bridge";
        case 0x80: return "System bridge";
        default: return "Bridge device";
        }
    case 0x07: return "Communication controller";
    case 0x08: return "System peripheral";
    case 0x0C: return s == 0x03 ? "USB controller" : "Serial bus controller";
    default: return "Unclassified device";
    }
}

const char *pci_vendor_name(uint16_t v)
{
    switch (v) {
    case 0x8086: return "Intel";
    case 0x10EC: return "Realtek";
    case 0x1234: return "QEMU/Bochs";
    case 0x1AF4: return "Red Hat (virtio)";
    case 0x1B36: return "Red Hat (QEMU)";
    case 0x1022: return "AMD";
    case 0x10DE: return "NVIDIA";
    case 0x15AD: return "VMware";
    case 0x80EE: return "VirtualBox";
    default: return "unknown vendor";
    }
}
