#ifndef VADOS_PCI_H
#define VADOS_PCI_H

#include "types.h"

struct pci_device {
    uint8_t bus, slot, func;
    uint16_t vendor_id, device_id;
    uint8_t class_code, subclass, prog_if, revision;
    uint8_t irq_line;
    uint32_t bar[6];
};

void pci_init(void);
size_t pci_count(void);
const struct pci_device *pci_get(size_t index);
const struct pci_device *pci_find(uint16_t vendor, uint16_t device);
const struct pci_device *pci_find_class(uint8_t class_code, uint8_t subclass);

uint32_t pci_read32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off);
uint16_t pci_read16(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off);
void pci_write32(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off, uint32_t v);
void pci_write16(uint8_t bus, uint8_t slot, uint8_t func, uint8_t off, uint16_t v);
/* Enable I/O + memory decoding and bus mastering (DMA). */
void pci_enable_device(const struct pci_device *d);

const char *pci_class_name(uint8_t class_code, uint8_t subclass);
const char *pci_vendor_name(uint16_t vendor);

#endif
