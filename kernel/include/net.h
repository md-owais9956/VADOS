/*
 * GALACTIC NETWORK - the VADOS TCP/IP stack.
 *
 * IPv4 addresses are kept in host byte order (10.0.2.15 == 0x0A00020F);
 * conversion happens only when headers are built or parsed.
 *
 * Layers: netif (driver) -> Ethernet -> ARP / IPv4 -> ICMP / UDP / TCP.
 * Received frames are queued by the driver's IRQ handler and processed by
 * the "net-rx" kernel thread; senders run in the caller's thread.
 */
#ifndef VADOS_NET_H
#define VADOS_NET_H

#include "types.h"
#include "abi/vados_abi.h"

#define ETH_ALEN      6
#define ETH_MTU       1500
#define ETH_FRAME_MAX 1514

struct netif {
    char name[8];
    const char *driver;
    uint8_t mac[ETH_ALEN];
    uint32_t ip, netmask, gateway, dns;
    bool configured;            /* has an IPv4 address (DHCP lease) */
    bool link_up;
    uint32_t lease_seconds;
    int (*transmit)(struct netif *nif, const void *frame, size_t len);
    void *priv;
    uint64_t rx_packets, tx_packets, rx_bytes, tx_bytes, rx_dropped, tx_errors;
};

/* ---- core ------------------------------------------------------------------ */
void net_init(void);                        /* probe NICs, start rx thread, DHCP */
bool net_available(void);                   /* NIC present and configured */
struct netif *net_default(void);            /* NULL when no NIC */
uint32_t net_gateway(void);
/* Called by drivers (IRQ context): copy a received frame into the rx queue. */
void net_rx_enqueue(struct netif *nif, const void *frame, size_t len);
void netif_register(struct netif *nif);
int net_dhcp(struct netif *nif, uint64_t timeout_ms);
uint32_t net_random(void);

/* helpers */
uint16_t net_checksum(const void *data, size_t len, uint32_t initial);
static inline uint16_t htons(uint16_t v) { return (uint16_t)((v << 8) | (v >> 8)); }
static inline uint16_t ntohs(uint16_t v) { return htons(v); }
static inline uint32_t htonl(uint32_t v) { return __builtin_bswap32(v); }
static inline uint32_t ntohl(uint32_t v) { return __builtin_bswap32(v); }
#define IPV4(a, b, c, d) (((uint32_t)(a) << 24) | ((uint32_t)(b) << 16) | ((uint32_t)(c) << 8) | (uint32_t)(d))
/* Format "a.b.c.d" into buf (>= 16 bytes); returns buf. */
char *ip_to_str(uint32_t ip, char *buf);
int ip_parse(const char *s, uint32_t *out);
char *mac_to_str(const uint8_t *mac, char *buf);  /* buf >= 18 */

/* ---- ethernet / ARP ---------------------------------------------------------- */
#define ETHERTYPE_IPV4 0x0800
#define ETHERTYPE_ARP  0x0806
int eth_send(struct netif *nif, const uint8_t *dst, uint16_t type, const void *payload, size_t len);
void eth_input(struct netif *nif, const uint8_t *frame, size_t len);

void arp_input(struct netif *nif, const uint8_t *pkt, size_t len);
/* Resolve an on-link IPv4 address (blocking, sends requests). */
int arp_resolve(uint32_t ip, uint8_t *mac_out, uint64_t timeout_ms);
bool arp_lookup(uint32_t ip, uint8_t *mac_out);      /* cache only */
void arp_learn(uint32_t ip, const uint8_t *mac);
struct arp_entry_info { uint32_t ip; uint8_t mac[ETH_ALEN]; uint64_t age_ms; };
size_t arp_snapshot(struct arp_entry_info *out, size_t max);

/* ---- IPv4 ---------------------------------------------------------------------- */
#define IPPROTO_ICMP 1
#define IPPROTO_TCP  6
#define IPPROTO_UDP  17
/* blocking: may wait for ARP. Non-blocking sends fail with -EHOSTUNREACH when
 * the next hop is not yet in the ARP cache (used from the rx thread). */
int ipv4_send(uint32_t dst, uint8_t proto, const void *payload, size_t len, bool blocking);
int net_resolve_next_hop(uint32_t dst);
void ipv4_input(struct netif *nif, const uint8_t *src_mac, const uint8_t *pkt, size_t len);

/* ---- ICMP ---------------------------------------------------------------------- */
void icmp_input(uint32_t src, const uint8_t *pkt, size_t len, uint8_t ttl);
/* Send one echo request and wait for the reply. Returns 0 and the RTT in
 * microseconds, -ETIMEDOUT, or another negative errno. */
int icmp_ping(uint32_t dst, uint16_t seq, uint32_t *rtt_us, uint64_t timeout_ms);

/* ---- UDP ----------------------------------------------------------------------- */
struct udp_socket;
struct udp_socket *udp_open(uint16_t local_port);   /* 0 = ephemeral */
void udp_close(struct udp_socket *s);
uint16_t udp_local_port(struct udp_socket *s);
int udp_sendto(struct udp_socket *s, uint32_t dst, uint16_t dport, const void *buf, size_t len);
/* Returns bytes received, -ETIMEDOUT, or -errno. */
int udp_recvfrom(struct udp_socket *s, void *buf, size_t max, uint32_t *src, uint16_t *sport, uint64_t timeout_ms);
void udp_input(uint32_t src, uint32_t dst, const uint8_t *pkt, size_t len);

/* ---- DNS ----------------------------------------------------------------------- */
int dns_resolve(const char *name, uint32_t *ip_out, uint64_t timeout_ms);

/* ---- TCP (client side) ---------------------------------------------------------- */
struct tcp_conn;
int tcp_connect(uint32_t dst, uint16_t port, struct tcp_conn **out, uint64_t timeout_ms);
int tcp_send(struct tcp_conn *c, const void *buf, size_t len);
/* Returns bytes read, 0 at end of stream, -ETIMEDOUT or -errno. */
int tcp_recv(struct tcp_conn *c, void *buf, size_t max, uint64_t timeout_ms);
void tcp_close(struct tcp_conn *c);
void tcp_input(uint32_t src, uint32_t dst, const uint8_t *pkt, size_t len);
struct tcp_conn_info { uint32_t remote_ip; uint16_t remote_port, local_port; const char *state; uint64_t rx_bytes, tx_bytes; };
size_t tcp_snapshot(struct tcp_conn_info *out, size_t max);

/* ---- drivers -------------------------------------------------------------------- */
int rtl8139_probe(void);

#endif
