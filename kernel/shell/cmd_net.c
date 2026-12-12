/* NETWORK commands (GALACTIC NETWORK). */
#include "shell.h"
#include "heap.h"
#include "kprintf.h"
#include "kstring.h"
#include "net.h"
#include "process.h"
#include "sched.h"
#include "timer.h"
#include "vfs.h"

static int need_net(struct shell *sh, const char *cmd)
{
    if (!net_default()) {
        sh_printf(sh, "%s: no network adapter (supported: RTL8139; QEMU: -nic user,model=rtl8139)\n", cmd);
        return 1;
    }
    if (!net_available()) {
        sh_printf(sh, "%s: interface not configured (no DHCP lease yet). Try 'dhcp'.\n", cmd);
        return 1;
    }
    return 0;
}

static int cmd_ifconfig(struct shell *sh, int argc, char **argv)
{
    struct netif *n = net_default();
    if (!n) {
        sh_printf(sh, "No network interfaces. Supported adapter: Realtek RTL8139.\n");
        return 1;
    }
    char mac[18], ip[16], mask[16], gw[16], dns[16];
    sh_heading(sh, "GALACTIC NETWORK");
    sh_printf(sh, "  \x1b[97m%s\x1b[0m  driver %s  link %s\n", n->name, n->driver, n->link_up ? "\x1b[32mUP\x1b[0m" : "\x1b[91mDOWN\x1b[0m");
    sh_printf(sh, "    hwaddr  %s\n", mac_to_str(n->mac, mac));
    if (n->configured) {
        sh_printf(sh, "    inet    %s  netmask %s\n", ip_to_str(n->ip, ip), ip_to_str(n->netmask, mask));
        sh_printf(sh, "    gateway %s  dns %s  lease %us (DHCP)\n", ip_to_str(n->gateway, gw), ip_to_str(n->dns, dns), n->lease_seconds);
    } else {
        sh_printf(sh, "    inet    (unconfigured)\n");
    }
    sh_printf(sh, "    RX %lu packets, %lu bytes, %lu dropped\n", n->rx_packets, n->rx_bytes, n->rx_dropped);
    sh_printf(sh, "    TX %lu packets, %lu bytes, %lu errors\n", n->tx_packets, n->tx_bytes, n->tx_errors);
    return 0;
}

static int resolve_host(struct shell *sh, const char *cmd, const char *host, uint32_t *ip)
{
    int r = dns_resolve(host, ip, 4000);
    if (r < 0) {
        sh_printf(sh, "%s: cannot resolve '%s': %s\n", cmd, host, vfs_strerror(r));
        return r;
    }
    return 0;
}

static int cmd_ping(struct shell *sh, int argc, char **argv)
{
    if (argc < 2)
        return sh_error(sh, "ping", "usage: ping <host|ip> [count]", -EINVAL);
    if (need_net(sh, "ping"))
        return 1;
    int64_t count = 4;
    if (argc > 2 && (!parse_i64(argv[2], &count) || count < 1 || count > 1000))
        return sh_error(sh, "ping", "invalid count", -EINVAL);
    uint32_t ip;
    if (resolve_host(sh, "ping", argv[1], &ip) < 0)
        return 1;
    char s[16];
    sh_printf(sh, "PING %s (%s): 32 data bytes\n", argv[1], ip_to_str(ip, s));
    int ok = 0;
    uint32_t min = ~0u, max = 0;
    uint64_t total = 0;
    for (int64_t i = 0; i < count; i++) {
        uint32_t rtt;
        uint64_t t0 = timer_ms();
        int r = icmp_ping(ip, (uint16_t)(i + 1), &rtt, 2000);
        if (r == 0) {
            ok++;
            total += rtt;
            min = MIN(min, rtt);
            max = MAX(max, rtt);
            sh_printf(sh, "reply from %s: seq=%ld time=%u.%03u ms\n", s, i + 1, rtt / 1000, rtt % 1000);
        } else if (r == -EINTR) {
            break;
        } else {
            sh_printf(sh, "seq=%ld: %s\n", i + 1, r == -ETIMEDOUT ? "request timed out" : vfs_strerror(r));
        }
        if (process_should_exit())
            break;
        uint64_t spent = timer_ms() - t0;
        if (i + 1 < count && spent < 1000)
            sched_sleep_ms(1000 - spent);
    }
    sh_printf(sh, "--- %s: %ld transmitted, %d received, %ld%% loss", argv[1], count, ok, (count - ok) * 100 / count);
    if (ok)
        sh_printf(sh, ", rtt min/avg/max %u.%03u/%lu.%03lu/%u.%03u ms", min / 1000, min % 1000,
                  total / ok / 1000, total / ok % 1000, max / 1000, max % 1000);
    sh_printf(sh, "\n");
    return ok ? 0 : 1;
}

static int cmd_arp(struct shell *sh, int argc, char **argv)
{
    struct arp_entry_info e[32];
    size_t n = arp_snapshot(e, 32);
    sh_printf(sh, "  \x1b[90m%-16s %-18s %s\x1b[0m\n", "ADDRESS", "HWADDR", "AGE");
    for (size_t i = 0; i < n; i++) {
        char ip[16], mac[18];
        sh_printf(sh, "  %-16s %-18s %lus\n", ip_to_str(e[i].ip, ip), mac_to_str(e[i].mac, mac), e[i].age_ms / 1000);
    }
    if (!n)
        sh_printf(sh, "  (ARP cache empty)\n");
    return 0;
}

static int cmd_dns(struct shell *sh, int argc, char **argv)
{
    if (argc < 2)
        return sh_error(sh, "dns", "usage: dns <hostname>", -EINVAL);
    if (need_net(sh, "dns"))
        return 1;
    uint32_t ip;
    if (resolve_host(sh, "dns", argv[1], &ip) < 0)
        return 1;
    char s[16];
    sh_printf(sh, "%s has address %s\n", argv[1], ip_to_str(ip, s));
    return 0;
}

static int cmd_dhcp(struct shell *sh, int argc, char **argv)
{
    struct netif *n = net_default();
    if (!n)
        return sh_error(sh, "dhcp", "no network adapter", -ENODEV);
    sh_printf(sh, "Requesting DHCP lease on %s...\n", n->name);
    int r = net_dhcp(n, 6000);
    if (r < 0)
        return sh_error(sh, "dhcp", "no lease", r);
    return cmd_ifconfig(sh, 0, NULL);
}

/* http <host> [path] [port]: minimal HTTP/1.0 GET over the TCP client. */
static int cmd_http(struct shell *sh, int argc, char **argv)
{
    if (argc < 2)
        return sh_error(sh, "http", "usage: http <host> [path] [port]", -EINVAL);
    if (need_net(sh, "http"))
        return 1;
    const char *path = argc > 2 ? argv[2] : "/";
    int64_t port = 80;
    if (argc > 3 && (!parse_i64(argv[3], &port) || port < 1 || port > 65535))
        return sh_error(sh, "http", "invalid port", -EINVAL);
    uint32_t ip;
    if (resolve_host(sh, "http", argv[1], &ip) < 0)
        return 1;
    char s[16];
    sh_printf(sh, "Connecting to %s (%s) port %ld...\n", argv[1], ip_to_str(ip, s), port);
    struct tcp_conn *c;
    int r = tcp_connect(ip, (uint16_t)port, &c, 6000);
    if (r < 0)
        return sh_error(sh, "http", "connect", r);
    char req[384];
    int len = snprintf(req, sizeof(req), "GET %s HTTP/1.0\r\nHost: %s\r\nUser-Agent: VADOS/0.9\r\nConnection: close\r\n\r\n", path, argv[1]);
    r = tcp_send(c, req, (size_t)len);
    if (r < 0) {
        tcp_close(c);
        return sh_error(sh, "http", "send", r);
    }
    char *buf = kmalloc(1025);
    size_t total = 0;
    for (;;) {
        r = tcp_recv(c, buf, 1024, 8000);
        if (r <= 0)
            break;
        buf[r] = 0;
        sh_write(sh, buf, (size_t)r);
        total += (size_t)r;
    }
    kfree(buf);
    tcp_close(c);
    sh_printf(sh, "\n--- %zu bytes received%s\n", total, r < 0 ? " (connection ended with error)" : "");
    return r < 0 ? 1 : 0;
}

static int cmd_netstat(struct shell *sh, int argc, char **argv)
{
    struct tcp_conn_info ci[16];
    size_t n = tcp_snapshot(ci, 16);
    sh_printf(sh, "  \x1b[90m%-6s %-22s %-12s %10s %10s\x1b[0m\n", "LOCAL", "REMOTE", "STATE", "RX", "TX");
    for (size_t i = 0; i < n; i++) {
        char ip[16], rem[24];
        snprintf(rem, sizeof(rem), "%s:%u", ip_to_str(ci[i].remote_ip, ip), ci[i].remote_port);
        sh_printf(sh, "  %-6u %-22s %-12s %10lu %10lu\n", ci[i].local_port, rem, ci[i].state, ci[i].rx_bytes, ci[i].tx_bytes);
    }
    if (!n)
        sh_printf(sh, "  (no TCP connections)\n");
    return 0;
}

const struct shell_cmd shell_cmds_net[] = {
    { "ifconfig", "NETWORK", "ifconfig",               "network interface status", cmd_ifconfig },
    { "ping",     "NETWORK", "ping <host> [count]",    "ICMP echo to a host", cmd_ping },
    { "arp",      "NETWORK", "arp",                    "show the ARP cache", cmd_arp },
    { "dns",      "NETWORK", "dns <hostname>",         "resolve a name via DNS", cmd_dns },
    { "dhcp",     "NETWORK", "dhcp",                   "request a new DHCP lease", cmd_dhcp },
    { "http",     "NETWORK", "http <host> [path] [port]", "HTTP GET over TCP", cmd_http },
    { "netstat",  "NETWORK", "netstat",                "TCP connections", cmd_netstat },
    { NULL, NULL, NULL, NULL, NULL },
};
