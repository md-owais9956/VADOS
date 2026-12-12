/* UDP sockets, DNS resolver and DHCP client. */
#include "net.h"
#include "cpu.h"
#include "heap.h"
#include "kprintf.h"
#include "kstring.h"
#include "log.h"
#include "process.h"
#include "sync.h"
#include "timer.h"

struct PACKED udp_hdr {
    uint16_t sport, dport, len, checksum;
};

#define UDP_QUEUE 8
#define UDP_MAX_SOCKETS 16
struct udp_dgram {
    uint32_t src;
    uint16_t sport;
    uint16_t len;
    uint8_t data[ETH_MTU];
};
struct udp_socket {
    bool used;
    uint16_t port;
    struct udp_dgram *queue;   /* UDP_QUEUE slots */
    uint32_t head, tail;
    struct waitq wq;
};
static struct udp_socket sockets[UDP_MAX_SOCKETS];
static uint16_t next_ephemeral = 49152;

struct udp_socket *udp_open(uint16_t port)
{
    struct udp_dgram *q = kzalloc(sizeof(struct udp_dgram) * UDP_QUEUE);
    if (!q)
        return NULL;
    uint64_t f = irq_save();
    if (port == 0) {
        for (int tries = 0; tries < 16384 && !port; tries++) {
            uint16_t cand = next_ephemeral++;
            if (next_ephemeral == 0)
                next_ephemeral = 49152;
            bool busy = false;
            for (int i = 0; i < UDP_MAX_SOCKETS; i++)
                busy |= sockets[i].used && sockets[i].port == cand;
            if (!busy)
                port = cand;
        }
    }
    struct udp_socket *s = NULL;
    for (int i = 0; i < UDP_MAX_SOCKETS; i++) {
        if (sockets[i].used && sockets[i].port == port) {
            s = NULL;
            break;
        }
        if (!s && !sockets[i].used)
            s = &sockets[i];
    }
    if (s && port) {
        s->used = true;
        s->port = port;
        s->queue = q;
        s->head = s->tail = 0;
        s->wq = (struct waitq)WAITQ_INIT;
    } else {
        s = NULL;
    }
    irq_restore(f);
    if (!s)
        kfree(q);
    return s;
}

void udp_close(struct udp_socket *s)
{
    if (!s)
        return;
    uint64_t f = irq_save();
    struct udp_dgram *q = s->queue;
    s->used = false;
    s->queue = NULL;
    waitq_wake_all(&s->wq);
    irq_restore(f);
    kfree(q);
}

uint16_t udp_local_port(struct udp_socket *s) { return s->port; }

static uint16_t udp_checksum(uint32_t src, uint32_t dst, const void *seg, size_t len)
{
    uint32_t sum = (src >> 16) + (src & 0xFFFF) + (dst >> 16) + (dst & 0xFFFF) + IPPROTO_UDP + (uint32_t)len;
    uint16_t c = net_checksum(seg, len, sum);
    return c ? c : 0xFFFF;
}

int udp_sendto(struct udp_socket *s, uint32_t dst, uint16_t dport, const void *buf, size_t len)
{
    struct netif *nif = net_default();
    if (!nif)
        return -ENODEV;
    if (len > ETH_MTU - 20 - sizeof(struct udp_hdr))
        return -EINVAL;
    uint8_t seg[ETH_MTU];
    struct udp_hdr *h = (struct udp_hdr *)seg;
    size_t total = sizeof(*h) + len;
    h->sport = htons(s->port);
    h->dport = htons(dport);
    h->len = htons((uint16_t)total);
    h->checksum = 0;
    memcpy(seg + sizeof(*h), buf, len);
    h->checksum = htons(udp_checksum(nif->ip, dst, seg, total));
    int r = ipv4_send(dst, IPPROTO_UDP, seg, total, true);
    return r < 0 ? r : (int)len;
}

int udp_recvfrom(struct udp_socket *s, void *buf, size_t max, uint32_t *src, uint16_t *sport, uint64_t timeout_ms)
{
    uint64_t deadline = timer_ms() + timeout_ms;
    uint64_t f = irq_save();
    while (s->head == s->tail) {
        uint64_t now = timer_ms();
        if (now >= deadline || process_should_exit() || !s->used) {
            irq_restore(f);
            return process_should_exit() ? -EINTR : -ETIMEDOUT;
        }
        waitq_wait(&s->wq, deadline - now);
    }
    struct udp_dgram *d = &s->queue[s->tail % UDP_QUEUE];
    size_t n = MIN(max, d->len);
    memcpy(buf, d->data, n);
    if (src)
        *src = d->src;
    if (sport)
        *sport = d->sport;
    s->tail++;
    irq_restore(f);
    return (int)n;
}

void udp_input(uint32_t src, uint32_t dst, const uint8_t *pkt, size_t len)
{
    if (len < sizeof(struct udp_hdr))
        return;
    const struct udp_hdr *h = (const struct udp_hdr *)pkt;
    size_t ulen = ntohs(h->len);
    if (ulen < sizeof(*h) || ulen > len)
        return;
    if (h->checksum &&
        net_checksum(pkt, ulen, (src >> 16) + (src & 0xFFFF) + (dst >> 16) + (dst & 0xFFFF) + IPPROTO_UDP + (uint32_t)ulen) != 0)
        return;
    uint16_t dport = ntohs(h->dport);
    uint64_t f = irq_save();
    for (int i = 0; i < UDP_MAX_SOCKETS; i++) {
        struct udp_socket *s = &sockets[i];
        if (!s->used || s->port != dport)
            continue;
        if (s->head - s->tail < UDP_QUEUE) {
            struct udp_dgram *d = &s->queue[s->head % UDP_QUEUE];
            d->src = src;
            d->sport = ntohs(h->sport);
            d->len = (uint16_t)(ulen - sizeof(*h));
            memcpy(d->data, pkt + sizeof(*h), d->len);
            s->head++;
            waitq_wake_all(&s->wq);
        }
        break;
    }
    irq_restore(f);
}

/* ---- DNS --------------------------------------------------------------------- */

static size_t dns_encode_name(const char *name, uint8_t *out, size_t max)
{
    size_t o = 0;
    while (*name) {
        const char *dot = strchr(name, '.');
        size_t l = dot ? (size_t)(dot - name) : strlen(name);
        if (l == 0 || l > 63 || o + l + 2 > max)
            return 0;
        out[o++] = (uint8_t)l;
        memcpy(out + o, name, l);
        o += l;
        name += l;
        if (*name == '.')
            name++;
    }
    out[o++] = 0;
    return o;
}

/* Skip a (possibly compressed) name; returns new offset or 0 on error. */
static size_t dns_skip_name(const uint8_t *msg, size_t len, size_t off)
{
    for (int guard = 0; guard < 128 && off < len; guard++) {
        uint8_t l = msg[off];
        if (l == 0)
            return off + 1;
        if ((l & 0xC0) == 0xC0)
            return off + 2 <= len ? off + 2 : 0;
        off += 1 + l;
    }
    return 0;
}

int dns_resolve(const char *name, uint32_t *ip_out, uint64_t timeout_ms)
{
    uint32_t lit;
    if (ip_parse(name, &lit) == 0) {
        *ip_out = lit;
        return 0;
    }
    struct netif *nif = net_default();
    if (!nif || !nif->configured)
        return -EHOSTUNREACH;
    if (!nif->dns)
        return -ENOENT;
    struct udp_socket *s = udp_open(0);
    if (!s)
        return -ENOMEM;
    uint8_t q[300];
    uint16_t id = (uint16_t)net_random();
    memset(q, 0, 12);
    q[0] = (uint8_t)(id >> 8);
    q[1] = (uint8_t)id;
    q[2] = 0x01;        /* recursion desired */
    q[5] = 1;           /* QDCOUNT */
    size_t nl = dns_encode_name(name, q + 12, sizeof(q) - 16);
    if (!nl) {
        udp_close(s);
        return -EINVAL;
    }
    size_t qlen = 12 + nl;
    q[qlen++] = 0; q[qlen++] = 1;   /* QTYPE A */
    q[qlen++] = 0; q[qlen++] = 1;   /* QCLASS IN */

    int result = -ETIMEDOUT;
    uint8_t *resp = kmalloc(ETH_MTU);
    uint64_t deadline = timer_ms() + timeout_ms;
    for (int attempt = 0; attempt < 3 && timer_ms() < deadline && result == -ETIMEDOUT; attempt++) {
        int r = udp_sendto(s, nif->dns, 53, q, qlen);
        if (r < 0) {
            result = r;
            break;
        }
        uint64_t until = MIN(deadline, timer_ms() + timeout_ms / 3 + 1);
        while (timer_ms() < until) {
            uint32_t from;
            uint16_t sport;
            int n = udp_recvfrom(s, resp, ETH_MTU, &from, &sport, until - timer_ms());
            if (n < 0)
                break;
            if (n < 12 || sport != 53 || ((resp[0] << 8) | resp[1]) != id || !(resp[2] & 0x80))
                continue;
            int rcode = resp[3] & 15;
            if (rcode == 3) {
                result = -ENOENT;
                break;
            }
            if (rcode != 0) {
                result = -EHOSTUNREACH;
                break;
            }
            size_t qd = (size_t)((resp[4] << 8) | resp[5]), an = (size_t)((resp[6] << 8) | resp[7]);
            size_t off = 12;
            for (size_t i = 0; i < qd && off; i++) {
                off = dns_skip_name(resp, (size_t)n, off);
                off = off ? off + 4 : 0;
            }
            result = -ENOENT;
            for (size_t i = 0; i < an && off; i++) {
                off = dns_skip_name(resp, (size_t)n, off);
                if (!off || off + 10 > (size_t)n)
                    break;
                uint16_t type = (uint16_t)((resp[off] << 8) | resp[off + 1]);
                uint16_t rdlen = (uint16_t)((resp[off + 8] << 8) | resp[off + 9]);
                off += 10;
                if (off + rdlen > (size_t)n)
                    break;
                if (type == 1 && rdlen == 4) {
                    *ip_out = ((uint32_t)resp[off] << 24) | ((uint32_t)resp[off + 1] << 16) |
                              ((uint32_t)resp[off + 2] << 8) | resp[off + 3];
                    result = 0;
                    break;
                }
                off += rdlen;
            }
            break;
        }
    }
    kfree(resp);
    udp_close(s);
    return result;
}

/* ---- DHCP --------------------------------------------------------------------- */

struct PACKED dhcp_msg {
    uint8_t op, htype, hlen, hops;
    uint32_t xid;
    uint16_t secs, flags;
    uint32_t ciaddr, yiaddr, siaddr, giaddr;
    uint8_t chaddr[16];
    uint8_t sname[64], file[128];
    uint32_t magic;
    uint8_t options[312];
};

static size_t dhcp_build(struct netif *nif, struct dhcp_msg *m, uint32_t xid, uint8_t type, uint32_t req_ip, uint32_t server)
{
    memset(m, 0, sizeof(*m));
    m->op = 1;
    m->htype = 1;
    m->hlen = 6;
    m->xid = htonl(xid);
    m->flags = htons(0x8000);   /* ask for broadcast replies: we have no address yet */
    memcpy(m->chaddr, nif->mac, 6);
    m->magic = htonl(0x63825363);
    uint8_t *o = m->options;
    *o++ = 53; *o++ = 1; *o++ = type;
    if (req_ip) {
        *o++ = 50; *o++ = 4;
        uint32_t v = htonl(req_ip);
        memcpy(o, &v, 4);
        o += 4;
    }
    if (server) {
        *o++ = 54; *o++ = 4;
        uint32_t v = htonl(server);
        memcpy(o, &v, 4);
        o += 4;
    }
    *o++ = 12; *o++ = 5; memcpy(o, "vados", 5); o += 5;          /* host name */
    *o++ = 55; *o++ = 4; *o++ = 1; *o++ = 3; *o++ = 6; *o++ = 51; /* params */
    *o++ = 255;
    return (size_t)(o - (uint8_t *)m);
}

struct dhcp_offer { uint8_t type; uint32_t yiaddr, server, mask, router, dns, lease; };

static bool dhcp_parse(const uint8_t *buf, size_t n, uint32_t xid, const uint8_t *mac, struct dhcp_offer *out)
{
    if (n < offsetof(struct dhcp_msg, options))
        return false;
    const struct dhcp_msg *m = (const struct dhcp_msg *)buf;
    if (m->op != 2 || ntohl(m->xid) != xid || ntohl(m->magic) != 0x63825363 || memcmp(m->chaddr, mac, 6) != 0)
        return false;
    memset(out, 0, sizeof(*out));
    out->yiaddr = ntohl(m->yiaddr);
    const uint8_t *o = m->options, *end = buf + n;
    while (o < end && *o != 255) {
        if (*o == 0) {
            o++;
            continue;
        }
        if (o + 2 > end || o + 2 + o[1] > end)
            break;
        uint8_t code = o[0], l = o[1];
        const uint8_t *v = o + 2;
        uint32_t val = l >= 4 ? ((uint32_t)v[0] << 24) | ((uint32_t)v[1] << 16) | ((uint32_t)v[2] << 8) | v[3] : 0;
        switch (code) {
        case 53: if (l >= 1) out->type = v[0]; break;
        case 54: out->server = val; break;
        case 1: out->mask = val; break;
        case 3: out->router = val; break;
        case 6: out->dns = val; break;
        case 51: out->lease = val; break;
        }
        o += 2 + l;
    }
    return out->type != 0;
}

static bool dhcp_wait(struct udp_socket *s, struct netif *nif, uint32_t xid, uint8_t want, struct dhcp_offer *out, uint64_t timeout)
{
    uint8_t *buf = kmalloc(ETH_MTU);
    uint64_t deadline = timer_ms() + timeout;
    bool ok = false;
    while (!ok && timer_ms() < deadline) {
        int n = udp_recvfrom(s, buf, ETH_MTU, NULL, NULL, deadline - timer_ms());
        if (n < 0)
            break;
        if (dhcp_parse(buf, (size_t)n, xid, nif->mac, out) && (out->type == want || out->type == 6 /* NAK */))
            ok = true;
    }
    kfree(buf);
    return ok && out->type == want;
}

static int prefix_len(uint32_t mask)
{
    int n = 0;
    while (mask & 0x80000000u) {
        n++;
        mask <<= 1;
    }
    return n;
}

int net_dhcp(struct netif *nif, uint64_t timeout_ms)
{
    struct udp_socket *s = udp_open(68);
    if (!s)
        return -EBUSY;
    struct dhcp_msg *m = kmalloc(sizeof(*m));
    uint32_t xid = net_random();
    struct dhcp_offer offer, ack;
    int result = -ETIMEDOUT;

    size_t len = dhcp_build(nif, m, xid, 1 /* DISCOVER */, 0, 0);
    if (udp_sendto(s, 0xFFFFFFFF, 67, m, len) < 0 || !dhcp_wait(s, nif, xid, 2 /* OFFER */, &offer, timeout_ms / 2))
        goto out;
    len = dhcp_build(nif, m, xid, 3 /* REQUEST */, offer.yiaddr, offer.server);
    if (udp_sendto(s, 0xFFFFFFFF, 67, m, len) < 0 || !dhcp_wait(s, nif, xid, 5 /* ACK */, &ack, timeout_ms / 2))
        goto out;
    nif->ip = ack.yiaddr;
    nif->netmask = ack.mask ? ack.mask : offer.mask ? offer.mask : 0xFFFFFF00;
    nif->gateway = ack.router ? ack.router : offer.router;
    nif->dns = ack.dns ? ack.dns : offer.dns;
    nif->lease_seconds = ack.lease;
    nif->configured = true;
    result = 0;
    char a[16], g[16], d[16];
    klog_ok("DHCP LEASE ACQUIRED: %s/%d gateway %s dns %s (lease %us)", ip_to_str(nif->ip, a),
            prefix_len(nif->netmask), ip_to_str(nif->gateway, g), ip_to_str(nif->dns, d), nif->lease_seconds);
    notify_post(LOG_OK, "Galactic Network", "Link established: %s", a);
out:
    kfree(m);
    udp_close(s);
    return result;
}
