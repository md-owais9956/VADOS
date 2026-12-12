/*
 * GALACTIC NETWORK core: interface registry, receive queue + rx thread,
 * Ethernet, ARP, IPv4 and ICMP.
 */
#include "net.h"
#include "cpu.h"
#include "heap.h"
#include "kprintf.h"
#include "kstring.h"
#include "log.h"
#include "process.h"
#include "sched.h"
#include "sync.h"
#include "timer.h"

static struct netif *g_nif;          /* single interface: the first NIC found */

/* ---- helpers --------------------------------------------------------------- */

uint16_t net_checksum(const void *data, size_t len, uint32_t sum)
{
    const uint8_t *p = data;
    while (len > 1) {
        sum += (uint32_t)((p[0] << 8) | p[1]);
        p += 2;
        len -= 2;
    }
    if (len)
        sum += (uint32_t)(p[0] << 8);
    while (sum >> 16)
        sum = (sum & 0xFFFF) + (sum >> 16);
    return (uint16_t)~sum;  /* host order; store with htons() */
}

static uint64_t rng;
uint32_t net_random(void)
{
    if (!rng)
        rng = rdtsc() | 1;
    rng ^= rng << 13;
    rng ^= rng >> 7;
    rng ^= rng << 17;
    return (uint32_t)(rng >> 16);
}

char *ip_to_str(uint32_t ip, char *buf)
{
    snprintf(buf, 16, "%u.%u.%u.%u", ip >> 24, (ip >> 16) & 255, (ip >> 8) & 255, ip & 255);
    return buf;
}

int ip_parse(const char *s, uint32_t *out)
{
    uint32_t ip = 0;
    for (int part = 0; part < 4; part++) {
        if (*s < '0' || *s > '9')
            return -EINVAL;
        uint32_t v = 0;
        int digits = 0;
        while (*s >= '0' && *s <= '9') {
            v = v * 10 + (uint32_t)(*s++ - '0');
            if (++digits > 3 || v > 255)
                return -EINVAL;
        }
        ip = (ip << 8) | v;
        if (part < 3) {
            if (*s != '.')
                return -EINVAL;
            s++;
        }
    }
    if (*s)
        return -EINVAL;
    *out = ip;
    return 0;
}

char *mac_to_str(const uint8_t *m, char *buf)
{
    snprintf(buf, 18, "%02x:%02x:%02x:%02x:%02x:%02x", m[0], m[1], m[2], m[3], m[4], m[5]);
    return buf;
}

struct netif *net_default(void) { return g_nif; }
bool net_available(void) { return g_nif && g_nif->configured; }
uint32_t net_gateway(void) { return g_nif ? g_nif->gateway : 0; }

/* ---- receive queue ------------------------------------------------------------- */

#define RXQ_SLOTS 64
struct rx_slot {
    struct netif *nif;
    uint16_t len;
    uint8_t data[ETH_FRAME_MAX + 4];
};
static struct rx_slot rxq[RXQ_SLOTS];
static volatile uint32_t rxq_head, rxq_tail;
static struct semaphore rxq_sem = SEMAPHORE_INIT(0);

void net_rx_enqueue(struct netif *nif, const void *frame, size_t len)
{
    uint64_t f = irq_save();
    if (len > ETH_FRAME_MAX + 4 || rxq_head - rxq_tail >= RXQ_SLOTS) {
        nif->rx_dropped++;
        irq_restore(f);
        return;
    }
    struct rx_slot *s = &rxq[rxq_head % RXQ_SLOTS];
    s->nif = nif;
    s->len = (uint16_t)len;
    memcpy(s->data, frame, len);
    rxq_head++;
    nif->rx_packets++;
    nif->rx_bytes += len;
    sem_up(&rxq_sem);
    irq_restore(f);
}

static int net_rx_thread(void *arg)
{
    UNUSED(arg);
    static uint8_t frame[ETH_FRAME_MAX + 4];
    for (;;) {
        sem_down(&rxq_sem, 0);
        uint64_t f = irq_save();
        if (rxq_tail == rxq_head) {
            irq_restore(f);
            continue;
        }
        struct rx_slot *s = &rxq[rxq_tail % RXQ_SLOTS];
        struct netif *nif = s->nif;
        size_t len = s->len;
        memcpy(frame, s->data, len);
        rxq_tail++;
        irq_restore(f);
        eth_input(nif, frame, len);
    }
    return 0;
}

void netif_register(struct netif *nif)
{
    if (!g_nif)
        g_nif = nif;
    char mac[18];
    klog_ok("NETWORK INTERFACE %s ONLINE (%s, MAC %s)", nif->name, nif->driver, mac_to_str(nif->mac, mac));
}

/* ---- Ethernet --------------------------------------------------------------------- */

struct PACKED eth_hdr {
    uint8_t dst[6], src[6];
    uint16_t type;
};

static const uint8_t mac_broadcast[6] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF };

int eth_send(struct netif *nif, const uint8_t *dst, uint16_t type, const void *payload, size_t len)
{
    if (len > ETH_MTU)
        return -EINVAL;
    uint8_t frame[ETH_FRAME_MAX];
    struct eth_hdr *h = (struct eth_hdr *)frame;
    memcpy(h->dst, dst, 6);
    memcpy(h->src, nif->mac, 6);
    h->type = htons(type);
    memcpy(frame + sizeof(*h), payload, len);
    size_t total = sizeof(*h) + len;
    if (total < 60) {   /* pad to the Ethernet minimum */
        memset(frame + total, 0, 60 - total);
        total = 60;
    }
    int r = nif->transmit(nif, frame, total);
    if (r == 0) {
        nif->tx_packets++;
        nif->tx_bytes += total;
    } else {
        nif->tx_errors++;
    }
    return r;
}

void eth_input(struct netif *nif, const uint8_t *frame, size_t len)
{
    if (len < sizeof(struct eth_hdr))
        return;
    const struct eth_hdr *h = (const struct eth_hdr *)frame;
    if (memcmp(h->dst, nif->mac, 6) != 0 && memcmp(h->dst, mac_broadcast, 6) != 0)
        return;
    const uint8_t *payload = frame + sizeof(*h);
    size_t plen = len - sizeof(*h);
    switch (ntohs(h->type)) {
    case ETHERTYPE_ARP:
        arp_input(nif, payload, plen);
        break;
    case ETHERTYPE_IPV4:
        ipv4_input(nif, h->src, payload, plen);
        break;
    default:
        break;
    }
}

/* ---- ARP ----------------------------------------------------------------------------- */

struct PACKED arp_pkt {
    uint16_t htype, ptype;
    uint8_t hlen, plen;
    uint16_t oper;
    uint8_t sha[6];
    uint32_t spa;
    uint8_t tha[6];
    uint32_t tpa;
};

#define ARP_ENTRIES 32
#define ARP_TTL_MS  (5 * 60 * 1000)
static struct { uint32_t ip; uint8_t mac[6]; uint64_t stamp; bool valid; } arp_cache[ARP_ENTRIES];
static struct waitq arp_wq = WAITQ_INIT;

void arp_learn(uint32_t ip, const uint8_t *mac)
{
    if (!ip)
        return;
    uint64_t f = irq_save();
    int slot = -1, oldest = 0;
    for (int i = 0; i < ARP_ENTRIES; i++) {
        if (arp_cache[i].valid && arp_cache[i].ip == ip) {
            slot = i;
            break;
        }
        if (slot < 0 && !arp_cache[i].valid)
            slot = i;
        if (arp_cache[i].stamp < arp_cache[oldest].stamp)
            oldest = i;
    }
    if (slot < 0)
        slot = oldest;
    arp_cache[slot].ip = ip;
    memcpy(arp_cache[slot].mac, mac, 6);
    arp_cache[slot].stamp = timer_ms();
    arp_cache[slot].valid = true;
    waitq_wake_all(&arp_wq);
    irq_restore(f);
}

bool arp_lookup(uint32_t ip, uint8_t *mac_out)
{
    if (ip == 0xFFFFFFFF) {
        memcpy(mac_out, mac_broadcast, 6);
        return true;
    }
    bool found = false;
    uint64_t f = irq_save();
    for (int i = 0; i < ARP_ENTRIES; i++) {
        if (arp_cache[i].valid && arp_cache[i].ip == ip) {
            if (timer_ms() - arp_cache[i].stamp > ARP_TTL_MS) {
                arp_cache[i].valid = false;
                break;
            }
            memcpy(mac_out, arp_cache[i].mac, 6);
            found = true;
            break;
        }
    }
    irq_restore(f);
    return found;
}

size_t arp_snapshot(struct arp_entry_info *out, size_t max)
{
    size_t n = 0;
    uint64_t now = timer_ms();
    uint64_t f = irq_save();
    for (int i = 0; i < ARP_ENTRIES && n < max; i++) {
        if (!arp_cache[i].valid)
            continue;
        out[n].ip = arp_cache[i].ip;
        memcpy(out[n].mac, arp_cache[i].mac, 6);
        out[n].age_ms = now - arp_cache[i].stamp;
        n++;
    }
    irq_restore(f);
    return n;
}

static int arp_send(struct netif *nif, uint16_t oper, const uint8_t *tha, uint32_t tpa)
{
    struct arp_pkt p;
    p.htype = htons(1);
    p.ptype = htons(ETHERTYPE_IPV4);
    p.hlen = 6;
    p.plen = 4;
    p.oper = htons(oper);
    memcpy(p.sha, nif->mac, 6);
    p.spa = htonl(nif->ip);
    memcpy(p.tha, oper == 1 ? (const uint8_t *)"\0\0\0\0\0\0" : tha, 6);
    p.tpa = htonl(tpa);
    return eth_send(nif, oper == 1 ? mac_broadcast : tha, ETHERTYPE_ARP, &p, sizeof(p));
}

void arp_input(struct netif *nif, const uint8_t *pkt, size_t len)
{
    if (len < sizeof(struct arp_pkt))
        return;
    const struct arp_pkt *p = (const struct arp_pkt *)pkt;
    if (ntohs(p->htype) != 1 || ntohs(p->ptype) != ETHERTYPE_IPV4 || p->hlen != 6 || p->plen != 4)
        return;
    uint32_t spa = ntohl(p->spa), tpa = ntohl(p->tpa);
    uint16_t oper = ntohs(p->oper);
    if (nif->configured && tpa == nif->ip) {
        arp_learn(spa, p->sha);
        if (oper == 1)
            arp_send(nif, 2, p->sha, spa);
    } else if (oper == 2) {
        arp_learn(spa, p->sha);
    }
}

int arp_resolve(uint32_t ip, uint8_t *mac_out, uint64_t timeout_ms)
{
    struct netif *nif = g_nif;
    if (!nif)
        return -ENODEV;
    if (arp_lookup(ip, mac_out))
        return 0;
    uint64_t deadline = timer_ms() + timeout_ms;
    while (timer_ms() < deadline) {
        arp_send(nif, 1, NULL, ip);
        uint64_t until = MIN(deadline, timer_ms() + 500);
        while (timer_ms() < until) {
            if (arp_lookup(ip, mac_out))
                return 0;
            uint64_t f = irq_save();
            waitq_wait(&arp_wq, until - timer_ms() + 1);
            irq_restore(f);
            if (process_should_exit())
                return -EINTR;
        }
    }
    return arp_lookup(ip, mac_out) ? 0 : -ETIMEDOUT;
}

/* ---- IPv4 ------------------------------------------------------------------------------- */

struct PACKED ipv4_hdr {
    uint8_t ver_ihl, tos;
    uint16_t total_len, id, frag;
    uint8_t ttl, proto;
    uint16_t checksum;
    uint32_t src, dst;
};

static uint16_t ip_id;

int net_resolve_next_hop(uint32_t dst)
{
    struct netif *nif = g_nif;
    uint8_t mac[6];
    if (!nif)
        return -ENODEV;
    if (dst == 0xFFFFFFFF)
        return 0;
    if (!nif->configured)
        return -EHOSTUNREACH;
    uint32_t hop = (dst & nif->netmask) == (nif->ip & nif->netmask) ? dst : nif->gateway;
    int r = arp_resolve(hop, mac, 2000);
    return r == -ETIMEDOUT ? -EHOSTUNREACH : r;
}

int ipv4_send(uint32_t dst, uint8_t proto, const void *payload, size_t len, bool blocking)
{
    struct netif *nif = g_nif;
    if (!nif)
        return -ENODEV;
    if (len + sizeof(struct ipv4_hdr) > ETH_MTU)
        return -EINVAL;
    uint8_t mac[6];
    if (dst == 0xFFFFFFFF) {
        memcpy(mac, mac_broadcast, 6);
    } else {
        if (!nif->configured)
            return -EHOSTUNREACH;
        bool onlink = (dst & nif->netmask) == (nif->ip & nif->netmask);
        uint32_t hop = onlink ? dst : nif->gateway;
        if (!hop)
            return -EHOSTUNREACH;
        if (blocking) {
            int r = arp_resolve(hop, mac, 2000);
            if (r < 0)
                return r == -ETIMEDOUT ? -EHOSTUNREACH : r;
        } else if (!arp_lookup(hop, mac)) {
            return -EHOSTUNREACH;
        }
    }
    uint8_t pkt[ETH_MTU];
    struct ipv4_hdr *h = (struct ipv4_hdr *)pkt;
    h->ver_ihl = 0x45;
    h->tos = 0;
    h->total_len = htons((uint16_t)(sizeof(*h) + len));
    h->id = htons(__atomic_add_fetch(&ip_id, 1, __ATOMIC_RELAXED));
    h->frag = htons(0x4000); /* don't fragment */
    h->ttl = 64;
    h->proto = proto;
    h->checksum = 0;
    h->src = htonl(nif->ip);
    h->dst = htonl(dst);
    h->checksum = htons(net_checksum(h, sizeof(*h), 0));
    memcpy(pkt + sizeof(*h), payload, len);
    return eth_send(nif, mac, ETHERTYPE_IPV4, pkt, sizeof(*h) + len);
}

void ipv4_input(struct netif *nif, const uint8_t *src_mac, const uint8_t *pkt, size_t len)
{
    if (len < sizeof(struct ipv4_hdr))
        return;
    const struct ipv4_hdr *h = (const struct ipv4_hdr *)pkt;
    size_t ihl = (size_t)(h->ver_ihl & 15) * 4;
    size_t total = ntohs(h->total_len);
    if ((h->ver_ihl >> 4) != 4 || ihl < 20 || total < ihl || total > len)
        return;
    if (net_checksum(h, ihl, 0) != 0)
        return;
    if (ntohs(h->frag) & 0x3FFF)
        return;             /* fragments are not reassembled */
    uint32_t src = ntohl(h->src), dst = ntohl(h->dst);
    bool for_us = dst == 0xFFFFFFFF || !nif->configured || dst == nif->ip ||
                  dst == (nif->ip | ~nif->netmask);
    if (!for_us)
        return;
    /* Remember the sender's MAC for on-link peers (saves an ARP round trip
     * for replies sent from the rx thread). */
    if (nif->configured && src && (src & nif->netmask) == (nif->ip & nif->netmask))
        arp_learn(src, src_mac);
    const uint8_t *payload = pkt + ihl;
    size_t plen = total - ihl;
    switch (h->proto) {
    case IPPROTO_ICMP:
        icmp_input(src, payload, plen, h->ttl);
        break;
    case IPPROTO_UDP:
        udp_input(src, dst, payload, plen);
        break;
    case IPPROTO_TCP:
        tcp_input(src, dst, payload, plen);
        break;
    default:
        break;
    }
}

/* ---- ICMP --------------------------------------------------------------------------------- */

struct PACKED icmp_echo {
    uint8_t type, code;
    uint16_t checksum, id, seq;
};

static struct {
    bool waiting, done;
    uint16_t id, seq;
    uint64_t sent_tsc;
    uint64_t rtt_us;
} ping_state;
static struct waitq ping_wq = WAITQ_INIT;
static struct mutex ping_lock = MUTEX_INIT("ping");
static uint64_t tsc_per_us;

void icmp_input(uint32_t src, const uint8_t *pkt, size_t len, uint8_t ttl)
{
    UNUSED(ttl);
    if (len < sizeof(struct icmp_echo) || len > ETH_MTU - 20)
        return;
    if (net_checksum(pkt, len, 0) != 0)
        return;
    const struct icmp_echo *e = (const struct icmp_echo *)pkt;
    if (e->type == 8 && e->code == 0) {
        /* echo request: answer with the same payload */
        uint8_t reply[ETH_MTU];
        memcpy(reply, pkt, len);
        struct icmp_echo *r = (struct icmp_echo *)reply;
        r->type = 0;
        r->checksum = 0;
        r->checksum = htons(net_checksum(reply, len, 0));
        ipv4_send(src, IPPROTO_ICMP, reply, len, false);
    } else if (e->type == 0) {
        uint64_t f = irq_save();
        if (ping_state.waiting && ntohs(e->id) == ping_state.id && ntohs(e->seq) == ping_state.seq) {
            uint64_t dt = rdtsc() - ping_state.sent_tsc;
            ping_state.rtt_us = tsc_per_us ? dt / tsc_per_us : 0;
            ping_state.done = true;
            waitq_wake_all(&ping_wq);
        }
        irq_restore(f);
    }
}

int icmp_ping(uint32_t dst, uint16_t seq, uint32_t *rtt_us, uint64_t timeout_ms)
{
    if (!g_nif)
        return -ENODEV;
    if (!tsc_per_us)
        tsc_per_us = cpu_get_info()->tsc_mhz;
    mutex_lock(&ping_lock);
    uint8_t pkt[sizeof(struct icmp_echo) + 32];
    struct icmp_echo *e = (struct icmp_echo *)pkt;
    e->type = 8;
    e->code = 0;
    e->id = htons(0x7AD0);
    e->seq = htons(seq);
    for (size_t i = 0; i < 32; i++)
        pkt[sizeof(*e) + i] = (uint8_t)("VADOS-IMPERIAL-PROBE-0123456789!"[i]);
    e->checksum = 0;
    e->checksum = htons(net_checksum(pkt, sizeof(pkt), 0));

    uint64_t f = irq_save();
    ping_state.waiting = true;
    ping_state.done = false;
    ping_state.id = 0x7AD0;
    ping_state.seq = seq;
    irq_restore(f);

    /* resolve the next hop before stamping the send time */
    int r = net_resolve_next_hop(dst);
    if (r < 0) {
        ping_state.waiting = false;
        mutex_unlock(&ping_lock);
        return r;
    }
    ping_state.sent_tsc = rdtsc();
    r = ipv4_send(dst, IPPROTO_ICMP, pkt, sizeof(pkt), true);
    if (r < 0) {
        ping_state.waiting = false;
        mutex_unlock(&ping_lock);
        return r;
    }
    uint64_t deadline = timer_ms() + timeout_ms;
    f = irq_save();
    while (!ping_state.done && timer_ms() < deadline && !process_should_exit())
        waitq_wait(&ping_wq, deadline - timer_ms() + 1);
    bool ok = ping_state.done;
    ping_state.waiting = false;
    irq_restore(f);
    if (ok && rtt_us)
        *rtt_us = (uint32_t)ping_state.rtt_us;
    mutex_unlock(&ping_lock);
    return ok ? 0 : -ETIMEDOUT;
}

/* ---- bring-up ------------------------------------------------------------------------------ */

static int net_config_thread(void *arg)
{
    struct netif *nif = arg;
    for (int attempt = 0; attempt < 3; attempt++) {
        if (net_dhcp(nif, 4000) == 0)
            return 0;
    }
    klog_warn("NETWORK: no DHCP lease obtained - interface %s left unconfigured", nif->name);
    notify_post(LOG_WARN, "Galactic Network", "DHCP failed - no IPv4 address");
    return 1;
}

void net_init(void)
{
    if (rtl8139_probe() < 0 || !g_nif) {
        klog_warn("NETWORK: no supported network adapter found (supported: RTL8139)");
        return;
    }
    process_create_kernel("net-rx", net_rx_thread, NULL, PROC_FLAG_PROTECTED);
    process_create_kernel("net-dhcp", net_config_thread, g_nif, PROC_FLAG_KILLABLE);
}
