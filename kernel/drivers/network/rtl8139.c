/*
 * Realtek RTL8139 Fast Ethernet driver (PCI 10EC:8139).
 *
 * Port-I/O programming model: an 8 KiB (+wrap slack) receive ring that the
 * NIC fills by DMA, and four transmit descriptors with their own DMA
 * buffers. Received frames are copied out in the IRQ handler and handed to
 * the network core's rx queue.
 */
#include "net.h"
#include "cpu.h"
#include "interrupts.h"
#include "kprintf.h"
#include "kstring.h"
#include "log.h"
#include "pci.h"
#include "pmm.h"
#include "timer.h"
#include "vmm.h"

#define REG_IDR0    0x00
#define REG_TSD0    0x10
#define REG_TSAD0   0x20
#define REG_RBSTART 0x30
#define REG_CR      0x37
#define REG_CAPR    0x38
#define REG_IMR     0x3C
#define REG_ISR     0x3E
#define REG_TCR     0x40
#define REG_RCR     0x44
#define REG_CONFIG1 0x52
#define REG_MSR     0x58

#define CR_BUFE  0x01
#define CR_TE    0x04
#define CR_RE    0x08
#define CR_RST   0x10

#define ISR_ROK  0x0001
#define ISR_RER  0x0002
#define ISR_TOK  0x0004
#define ISR_TER  0x0008
#define ISR_RXOVW 0x0010
#define ISR_FOVW 0x0040

#define TSD_OWN  (1u << 13)
#define TSD_TOK  (1u << 15)

#define RX_RING  8192
#define RX_ALLOC (RX_RING + 16 + 1536)

struct rtl8139 {
    uint16_t io;
    uint8_t irq;
    uint8_t *rx;            /* virtual address of the rx ring */
    uint64_t rx_phys;
    uint8_t *tx[4];
    uint64_t tx_phys[4];
    uint32_t rx_off;
    int tx_cur;
    uint64_t irqs;
};

static struct rtl8139 nic;
static struct netif rtl_if;

static int rtl_transmit(struct netif *nif, const void *frame, size_t len)
{
    UNUSED(nif);
    if (len > 1792)
        return -EINVAL;
    uint64_t f = irq_save();
    int d = nic.tx_cur;
    uint16_t tsd = (uint16_t)(nic.io + REG_TSD0 + 4 * d);
    /* wait for the descriptor to be released by the NIC (OWN set = host owns) */
    uint64_t spins = 0;
    while (!(inl(tsd) & TSD_OWN)) {
        if (++spins > 2000000) {
            irq_restore(f);
            return -EBUSY;
        }
        cpu_pause();
    }
    memcpy(nic.tx[d], frame, len);
    outl((uint16_t)(nic.io + REG_TSAD0 + 4 * d), (uint32_t)nic.tx_phys[d]);
    outl(tsd, (uint32_t)len);       /* clears OWN: start transmission */
    nic.tx_cur = (d + 1) & 3;
    irq_restore(f);
    return 0;
}

static void rtl_receive(void)
{
    while (!(inb(nic.io + REG_CR) & CR_BUFE)) {
        uint8_t *hdr = nic.rx + nic.rx_off;
        uint16_t status = (uint16_t)(hdr[0] | (hdr[1] << 8));
        uint16_t len = (uint16_t)(hdr[2] | (hdr[3] << 8));   /* includes 4-byte CRC */
        if (!(status & 1) || len < 64 || len > 1792) {
            /* corrupt ring state: reset the receiver */
            rtl_if.rx_dropped++;
            outb(nic.io + REG_CR, CR_TE);
            nic.rx_off = 0;
            outl(nic.io + REG_RBSTART, (uint32_t)nic.rx_phys);
            outw(nic.io + REG_CAPR, (uint16_t)(0 - 16));
            outb(nic.io + REG_CR, CR_TE | CR_RE);
            return;
        }
        /* WRAP mode: the frame may run past RX_RING into the slack area */
        net_rx_enqueue(&rtl_if, hdr + 4, len - 4u);
        nic.rx_off = (nic.rx_off + len + 4 + 3) & ~3u;
        nic.rx_off %= RX_RING;
        outw(nic.io + REG_CAPR, (uint16_t)(nic.rx_off - 16));
    }
}

static void rtl_irq(struct interrupt_frame *frame)
{
    UNUSED(frame);
    uint16_t isr = inw(nic.io + REG_ISR);
    if (!isr)
        return;
    outw(nic.io + REG_ISR, isr);   /* acknowledge */
    nic.irqs++;
    if (isr & (ISR_ROK | ISR_RER | ISR_RXOVW | ISR_FOVW))
        rtl_receive();
    if (isr & ISR_TER)
        rtl_if.tx_errors++;
    uint8_t msr = inb(nic.io + REG_MSR);
    rtl_if.link_up = !(msr & 0x04);     /* LINKB: 0 = link ok */
}

int rtl8139_probe(void)
{
    const struct pci_device *d = pci_find(0x10EC, 0x8139);
    if (!d)
        return -ENODEV;
    if (!(d->bar[0] & 1)) {
        klog_err("RTL8139: BAR0 is not an I/O BAR");
        return -ENODEV;
    }
    pci_enable_device(d);
    nic.io = (uint16_t)(d->bar[0] & ~3u);
    nic.irq = d->irq_line;
    if (nic.irq >= 16) {
        klog_err("RTL8139: no legacy IRQ routed");
        return -ENODEV;
    }

    outb(nic.io + REG_CONFIG1, 0x00);       /* power on */
    outb(nic.io + REG_CR, CR_RST);
    uint64_t t0 = timer_ms();
    while (inb(nic.io + REG_CR) & CR_RST) {
        if (timer_ms() - t0 > 1000) {
            klog_err("RTL8139: reset timed out");
            return -EIO;
        }
        cpu_pause();
    }

    size_t rx_pages = (RX_ALLOC + PAGE_SIZE - 1) / PAGE_SIZE;
    nic.rx_phys = pmm_alloc_contiguous(rx_pages, 0x100000000ULL);
    uint64_t txp = pmm_alloc_contiguous(2, 0x100000000ULL);
    if (!nic.rx_phys || !txp) {
        klog_err("RTL8139: cannot allocate DMA buffers below 4 GiB");
        return -ENOMEM;
    }
    nic.rx = phys_to_virt(nic.rx_phys);
    memset(nic.rx, 0, rx_pages * PAGE_SIZE);
    for (int i = 0; i < 4; i++) {
        nic.tx_phys[i] = txp + (uint64_t)i * 2048;
        nic.tx[i] = phys_to_virt(nic.tx_phys[i]);
    }

    for (int i = 0; i < 6; i++)
        rtl_if.mac[i] = inb((uint16_t)(nic.io + REG_IDR0 + i));

    outl(nic.io + REG_RBSTART, (uint32_t)nic.rx_phys);
    outw(nic.io + REG_IMR, ISR_ROK | ISR_RER | ISR_TOK | ISR_TER | ISR_RXOVW | ISR_FOVW);
    /* accept broadcast + multicast + physical match; WRAP; 8K ring; unlimited DMA burst */
    outl(nic.io + REG_RCR, 0x0E | (1u << 7) | (7u << 8));
    outl(nic.io + REG_TCR, (6u << 8));      /* max DMA burst 1024 bytes */
    outb(nic.io + REG_CR, CR_TE | CR_RE);
    nic.rx_off = 0;

    strlcpy(rtl_if.name, "eth0", sizeof(rtl_if.name));
    rtl_if.driver = "rtl8139";
    rtl_if.transmit = rtl_transmit;
    rtl_if.priv = &nic;
    rtl_if.link_up = !(inb(nic.io + REG_MSR) & 0x04);
    irq_register(nic.irq, rtl_irq);
    klog_info("RTL8139 at I/O 0x%x IRQ %u", nic.io, nic.irq);
    netif_register(&rtl_if);
    return 0;
}
