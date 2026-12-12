/*
 * TCP - client-side (active open) connections.
 *
 * Implemented: three-way handshake, in-order data receive into a 32 KiB
 * ring with window advertisement, stop-and-wait transmit with retransmission,
 * FIN/RST handling, connection table. Not implemented: listening sockets,
 * out-of-order reassembly (out-of-order segments are dropped and re-ACKed),
 * congestion control, SACK, window scaling.
 *
 * Concurrency: the kernel is single-CPU; connection state is touched only
 * with interrupts disabled, which also excludes the net-rx thread.
 */
#include "net.h"
#include "cpu.h"
#include "heap.h"
#include "kstring.h"
#include "log.h"
#include "process.h"
#include "sync.h"
#include "timer.h"

#define TCP_FIN 0x01
#define TCP_SYN 0x02
#define TCP_RST 0x04
#define TCP_PSH 0x08
#define TCP_ACK 0x10

#define TCP_RXBUF   32768
#define TCP_MSS     1400
#define TCP_MAX_CONNS 16

struct PACKED tcp_hdr {
    uint16_t sport, dport;
    uint32_t seq, ack;
    uint8_t off, flags;
    uint16_t window, checksum, urgent;
};

enum tcp_state { TCP_CLOSED, TCP_SYN_SENT, TCP_ESTABLISHED, TCP_FIN_WAIT_1, TCP_FIN_WAIT_2,
                 TCP_CLOSE_WAIT, TCP_LAST_ACK, TCP_TIME_WAIT };
static const char *const state_names[] = { "CLOSED", "SYN_SENT", "ESTABLISHED", "FIN_WAIT_1",
                                           "FIN_WAIT_2", "CLOSE_WAIT", "LAST_ACK", "TIME_WAIT" };

struct tcp_conn {
    bool used;
    enum tcp_state state;
    uint32_t remote_ip;
    uint16_t local_port, remote_port;
    uint32_t snd_una, snd_nxt, rcv_nxt;
    uint16_t peer_window;
    uint8_t *rxbuf;
    uint32_t rx_head, rx_tail;      /* free-running; used = head - tail */
    bool fin_received, reset;
    struct waitq wq;
    uint64_t rx_bytes, tx_bytes;
};

static struct tcp_conn conns[TCP_MAX_CONNS];
static uint16_t next_port = 50000;

static inline bool seq_lt(uint32_t a, uint32_t b) { return (int32_t)(a - b) < 0; }
static inline bool seq_le(uint32_t a, uint32_t b) { return (int32_t)(a - b) <= 0; }

static uint16_t tcp_checksum(uint32_t src, uint32_t dst, const void *seg, size_t len)
{
    uint32_t sum = (src >> 16) + (src & 0xFFFF) + (dst >> 16) + (dst & 0xFFFF) + IPPROTO_TCP + (uint32_t)len;
    return net_checksum(seg, len, sum);
}

static int tcp_raw_send(uint32_t src_ip, uint32_t dst, uint16_t sport, uint16_t dport, uint32_t seq, uint32_t ack,
                        uint8_t flags, uint16_t window, const void *data, size_t len, bool blocking, bool mss_opt)
{
    uint8_t seg[ETH_MTU];
    struct tcp_hdr *h = (struct tcp_hdr *)seg;
    size_t hlen = sizeof(*h) + (mss_opt ? 4 : 0);
    h->sport = htons(sport);
    h->dport = htons(dport);
    h->seq = htonl(seq);
    h->ack = htonl(ack);
    h->off = (uint8_t)((hlen / 4) << 4);
    h->flags = flags;
    h->window = htons(window);
    h->checksum = 0;
    h->urgent = 0;
    if (mss_opt) {
        seg[20] = 2;
        seg[21] = 4;
        seg[22] = TCP_MSS >> 8;
        seg[23] = TCP_MSS & 0xFF;
    }
    if (len)
        memcpy(seg + hlen, data, len);
    h->checksum = htons(tcp_checksum(src_ip, dst, seg, hlen + len));
    return ipv4_send(dst, IPPROTO_TCP, seg, hlen + len, blocking);
}

static uint16_t rx_window(struct tcp_conn *c)
{
    uint32_t free_space = TCP_RXBUF - (c->rx_head - c->rx_tail);
    return (uint16_t)MIN(free_space, 65535u);
}

static int conn_send(struct tcp_conn *c, uint32_t seq, uint8_t flags, const void *data, size_t len, bool blocking)
{
    struct netif *nif = net_default();
    if (!nif)
        return -ENODEV;
    return tcp_raw_send(nif->ip, c->remote_ip, c->local_port, c->remote_port, seq, c->rcv_nxt, flags,
                        rx_window(c), data, len, blocking, (flags & TCP_SYN) != 0);
}

/* Wait (IRQs disabled by caller) until cond() or timeout. */
static void conn_wait(struct tcp_conn *c, uint64_t deadline)
{
    uint64_t now = timer_ms();
    if (now < deadline)
        waitq_wait(&c->wq, deadline - now);
}

int tcp_connect(uint32_t dst, uint16_t port, struct tcp_conn **out, uint64_t timeout_ms)
{
    struct netif *nif = net_default();
    if (!nif || !nif->configured)
        return -EHOSTUNREACH;
    int r = net_resolve_next_hop(dst);
    if (r < 0)
        return r;
    uint8_t *buf = kmalloc(TCP_RXBUF);
    if (!buf)
        return -ENOMEM;

    uint64_t f = irq_save();
    struct tcp_conn *c = NULL;
    for (int i = 0; i < TCP_MAX_CONNS; i++)
        if (!conns[i].used) {
            c = &conns[i];
            break;
        }
    if (!c) {
        irq_restore(f);
        kfree(buf);
        return -ENFILE;
    }
    memset(c, 0, sizeof(*c));
    c->used = true;
    c->rxbuf = buf;
    c->remote_ip = dst;
    c->remote_port = port;
    c->local_port = next_port++;
    if (next_port < 50000)
        next_port = 50000;
    uint32_t iss = net_random();
    c->snd_una = iss;
    c->snd_nxt = iss + 1;
    c->state = TCP_SYN_SENT;
    c->wq = (struct waitq)WAITQ_INIT;

    uint64_t deadline = timer_ms() + timeout_ms;
    int result = -ETIMEDOUT;
    for (int attempt = 0; attempt < 4 && timer_ms() < deadline; attempt++) {
        conn_send(c, iss, TCP_SYN, NULL, 0, false);
        uint64_t until = MIN(deadline, timer_ms() + 1000u * (1u << attempt));
        while (c->state == TCP_SYN_SENT && !c->reset && timer_ms() < until && !process_should_exit())
            conn_wait(c, until);
        if (c->state == TCP_ESTABLISHED) {
            result = 0;
            break;
        }
        if (c->reset) {
            result = -ECONNREFUSED;
            break;
        }
        if (process_should_exit()) {
            result = -EINTR;
            break;
        }
    }
    if (result < 0) {
        c->used = false;
        c->state = TCP_CLOSED;
        irq_restore(f);
        kfree(buf);
        return result;
    }
    irq_restore(f);
    *out = c;
    return 0;
}

int tcp_send(struct tcp_conn *c, const void *data, size_t len)
{
    const uint8_t *p = data;
    size_t sent = 0;
    uint64_t f = irq_save();
    while (sent < len) {
        if (c->reset) {
            irq_restore(f);
            return -ECONNRESET;
        }
        if (c->state != TCP_ESTABLISHED && c->state != TCP_CLOSE_WAIT) {
            irq_restore(f);
            return -ENOTCONN;
        }
        size_t chunk = MIN(len - sent, (size_t)TCP_MSS);
        if (c->peer_window && chunk > c->peer_window)
            chunk = c->peer_window;
        if (chunk == 0)
            chunk = 1;          /* zero-window probe */
        uint32_t seq = c->snd_nxt;
        c->snd_nxt += (uint32_t)chunk;
        bool acked = false;
        for (int attempt = 0; attempt < 6 && !acked; attempt++) {
            conn_send(c, seq, TCP_ACK | TCP_PSH, p + sent, chunk, false);
            uint64_t until = timer_ms() + 500u * (1u << MIN(attempt, 3));
            while (seq_lt(c->snd_una, c->snd_nxt) && !c->reset && timer_ms() < until && !process_should_exit())
                conn_wait(c, until);
            acked = !seq_lt(c->snd_una, c->snd_nxt);
            if (process_should_exit()) {
                irq_restore(f);
                return -EINTR;
            }
        }
        if (!acked) {
            c->reset = true;
            c->state = TCP_CLOSED;
            irq_restore(f);
            return -ETIMEDOUT;
        }
        sent += chunk;
        c->tx_bytes += chunk;
    }
    irq_restore(f);
    return (int)sent;
}

int tcp_recv(struct tcp_conn *c, void *buf, size_t max, uint64_t timeout_ms)
{
    uint64_t deadline = timer_ms() + timeout_ms;
    uint64_t f = irq_save();
    while (c->rx_head == c->rx_tail) {
        if (c->fin_received) {
            irq_restore(f);
            return 0;
        }
        if (c->reset) {
            irq_restore(f);
            return -ECONNRESET;
        }
        if (timer_ms() >= deadline || process_should_exit()) {
            irq_restore(f);
            return process_should_exit() ? -EINTR : -ETIMEDOUT;
        }
        conn_wait(c, deadline);
    }
    bool window_was_small = rx_window(c) < TCP_MSS;
    size_t n = 0;
    uint8_t *out = buf;
    while (n < max && c->rx_tail != c->rx_head) {
        out[n++] = c->rxbuf[c->rx_tail % TCP_RXBUF];
        c->rx_tail++;
    }
    if (window_was_small && rx_window(c) >= TCP_MSS)
        conn_send(c, c->snd_nxt, TCP_ACK, NULL, 0, false);   /* window update */
    irq_restore(f);
    return (int)n;
}

void tcp_close(struct tcp_conn *c)
{
    if (!c)
        return;
    uint64_t f = irq_save();
    if (!c->reset && (c->state == TCP_ESTABLISHED || c->state == TCP_CLOSE_WAIT)) {
        c->state = c->state == TCP_ESTABLISHED ? TCP_FIN_WAIT_1 : TCP_LAST_ACK;
        uint32_t fin_seq = c->snd_nxt;
        c->snd_nxt++;
        for (int attempt = 0; attempt < 3; attempt++) {
            conn_send(c, fin_seq, TCP_FIN | TCP_ACK, NULL, 0, false);
            uint64_t until = timer_ms() + 700;
            while (c->state != TCP_CLOSED && c->state != TCP_TIME_WAIT && c->state != TCP_FIN_WAIT_2 &&
                   !c->reset && timer_ms() < until)
                conn_wait(c, until);
            if (c->state != TCP_FIN_WAIT_1 && c->state != TCP_LAST_ACK)
                break;
        }
        /* FIN_WAIT_2: give the peer a moment to send its FIN */
        uint64_t until = timer_ms() + 500;
        while (c->state == TCP_FIN_WAIT_2 && timer_ms() < until)
            conn_wait(c, until);
    }
    uint8_t *buf = c->rxbuf;
    c->rxbuf = NULL;
    c->state = TCP_CLOSED;
    c->used = false;
    waitq_wake_all(&c->wq);
    irq_restore(f);
    kfree(buf);
}

void tcp_input(uint32_t src, uint32_t dst, const uint8_t *pkt, size_t len)
{
    if (len < sizeof(struct tcp_hdr))
        return;
    if (tcp_checksum(src, dst, pkt, len) != 0)
        return;
    const struct tcp_hdr *h = (const struct tcp_hdr *)pkt;
    size_t hlen = (size_t)(h->off >> 4) * 4;
    if (hlen < 20 || hlen > len)
        return;
    uint16_t sport = ntohs(h->sport), dport = ntohs(h->dport);
    uint32_t seq = ntohl(h->seq), ack = ntohl(h->ack);
    uint8_t flags = h->flags;
    const uint8_t *data = pkt + hlen;
    size_t dlen = len - hlen;

    uint64_t f = irq_save();
    struct tcp_conn *c = NULL;
    for (int i = 0; i < TCP_MAX_CONNS; i++)
        if (conns[i].used && conns[i].remote_ip == src && conns[i].remote_port == sport && conns[i].local_port == dport) {
            c = &conns[i];
            break;
        }
    if (!c || c->state == TCP_CLOSED) {
        irq_restore(f);
        if (!(flags & TCP_RST)) {
            /* no listener: refuse with RST (RFC 793 reset generation) */
            if (flags & TCP_ACK)
                tcp_raw_send(dst, src, dport, sport, ack, 0, TCP_RST, 0, NULL, 0, false, false);
            else
                tcp_raw_send(dst, src, dport, sport, 0, seq + (uint32_t)dlen + ((flags & TCP_SYN) ? 1 : 0),
                             TCP_RST | TCP_ACK, 0, NULL, 0, false, false);
        }
        return;
    }
    c->peer_window = ntohs(h->window);

    if (flags & TCP_RST) {
        c->reset = true;
        c->state = TCP_CLOSED;
        waitq_wake_all(&c->wq);
        irq_restore(f);
        return;
    }

    if (c->state == TCP_SYN_SENT) {
        if ((flags & (TCP_SYN | TCP_ACK)) == (TCP_SYN | TCP_ACK) && ack == c->snd_nxt) {
            c->rcv_nxt = seq + 1;
            c->snd_una = ack;
            c->state = TCP_ESTABLISHED;
            conn_send(c, c->snd_nxt, TCP_ACK, NULL, 0, false);
            waitq_wake_all(&c->wq);
        }
        irq_restore(f);
        return;
    }

    if (flags & TCP_ACK) {
        if (seq_lt(c->snd_una, ack) && seq_le(ack, c->snd_nxt))
            c->snd_una = ack;
        if (ack == c->snd_nxt) {
            if (c->state == TCP_FIN_WAIT_1)
                c->state = TCP_FIN_WAIT_2;
            else if (c->state == TCP_LAST_ACK)
                c->state = TCP_CLOSED;
        }
    }

    bool need_ack = false;
    if (dlen) {
        if (seq == c->rcv_nxt && !c->fin_received) {
            uint32_t space = TCP_RXBUF - (c->rx_head - c->rx_tail);
            size_t take = MIN(dlen, (size_t)space);
            for (size_t i = 0; i < take; i++)
                c->rxbuf[(c->rx_head + i) % TCP_RXBUF] = data[i];
            c->rx_head += (uint32_t)take;
            c->rcv_nxt += (uint32_t)take;
            c->rx_bytes += take;
        }
        need_ack = true;    /* ACK in-order data, re-ACK duplicates / out-of-order */
    }
    if ((flags & TCP_FIN) && seq + (uint32_t)dlen == c->rcv_nxt && !c->fin_received) {
        c->rcv_nxt++;
        c->fin_received = true;
        need_ack = true;
        if (c->state == TCP_ESTABLISHED)
            c->state = TCP_CLOSE_WAIT;
        else if (c->state == TCP_FIN_WAIT_1 || c->state == TCP_FIN_WAIT_2)
            c->state = TCP_TIME_WAIT;
    }
    if (need_ack)
        conn_send(c, c->snd_nxt, TCP_ACK, NULL, 0, false);
    waitq_wake_all(&c->wq);
    irq_restore(f);
}

size_t tcp_snapshot(struct tcp_conn_info *out, size_t max)
{
    size_t n = 0;
    uint64_t f = irq_save();
    for (int i = 0; i < TCP_MAX_CONNS && n < max; i++) {
        if (!conns[i].used)
            continue;
        out[n].remote_ip = conns[i].remote_ip;
        out[n].remote_port = conns[i].remote_port;
        out[n].local_port = conns[i].local_port;
        out[n].state = state_names[conns[i].state];
        out[n].rx_bytes = conns[i].rx_bytes;
        out[n].tx_bytes = conns[i].tx_bytes;
        n++;
    }
    irq_restore(f);
    return n;
}
