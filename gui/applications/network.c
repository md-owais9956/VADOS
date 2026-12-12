/*
 * GALACTIC NETWORK: interface status, ARP cache, and ping / DNS / DHCP
 * tools. Blocking network operations run in a worker kernel thread so the
 * desktop never stalls; the worker appends lines to a shared log.
 */
#include "../core/gui_internal.h"
#include "cpu.h"
#include "heap.h"
#include "kprintf.h"
#include "kstring.h"
#include "net.h"
#include "process.h"
#include "sched.h"
#include "timer.h"
#include "vfs.h"

#define LOG_LINES 12

enum net_job { JOB_PING, JOB_DNS, JOB_DHCP };

struct netapp {
    struct ui_edit host;
    char log[LOG_LINES][96];
    int nlog;
    uint64_t log_version, seen_version;
    volatile bool busy;
    bool orphaned;          /* window closed while the worker runs */
    enum net_job job;
    struct ui_rect b_ping, b_dns, b_dhcp, field;
    uint64_t last;
};

static void log_line(struct netapp *n, const char *s)
{
    uint64_t f = irq_save();
    if (n->nlog == LOG_LINES) {
        memmove(n->log[0], n->log[1], sizeof(n->log[0]) * (LOG_LINES - 1));
        n->nlog--;
    }
    strlcpy(n->log[n->nlog++], s, sizeof(n->log[0]));
    n->log_version++;
    irq_restore(f);
}

static int worker(void *arg)
{
    struct netapp *n = arg;
    char line[96], ip[16];
    char host[200];
    strlcpy(host, n->host.buf, sizeof(host));
    if (n->job == JOB_DHCP) {
        struct netif *nif = net_default();
        log_line(n, "Requesting DHCP lease...");
        int r = nif ? net_dhcp(nif, 6000) : -ENODEV;
        if (r == 0)
            snprintf(line, sizeof(line), "Lease acquired: %s", ip_to_str(nif->ip, ip));
        else
            snprintf(line, sizeof(line), "DHCP failed: %s", vfs_strerror(r));
        log_line(n, line);
    } else {
        uint32_t addr;
        int r = dns_resolve(host, &addr, 4000);
        if (r < 0) {
            snprintf(line, sizeof(line), "Cannot resolve '%s': %s", host, vfs_strerror(r));
            log_line(n, line);
        } else if (n->job == JOB_DNS) {
            snprintf(line, sizeof(line), "%s has address %s", host, ip_to_str(addr, ip));
            log_line(n, line);
        } else {
            snprintf(line, sizeof(line), "PING %s (%s)", host, ip_to_str(addr, ip));
            log_line(n, line);
            int ok = 0;
            for (int i = 1; i <= 4 && !n->orphaned; i++) {
                uint32_t rtt;
                uint64_t t0 = timer_ms();
                r = icmp_ping(addr, (uint16_t)i, &rtt, 2000);
                if (r == 0) {
                    ok++;
                    snprintf(line, sizeof(line), "  reply seq=%d time=%u.%03u ms", i, rtt / 1000, rtt % 1000);
                } else {
                    snprintf(line, sizeof(line), "  seq=%d %s", i, r == -ETIMEDOUT ? "timed out" : vfs_strerror(r));
                }
                log_line(n, line);
                uint64_t spent = timer_ms() - t0;
                if (i < 4 && spent < 1000)
                    sched_sleep_ms(1000 - spent);
            }
            snprintf(line, sizeof(line), "  4 sent, %d received, %d%% loss", ok, (4 - ok) * 25);
            log_line(n, line);
        }
    }
    uint64_t f = irq_save();
    n->busy = false;
    bool free_it = n->orphaned;
    irq_restore(f);
    if (free_it)
        kfree(n);
    return 0;
}

static void start_job(struct window *w, enum net_job job)
{
    struct netapp *n = w->state;
    if (n->busy)
        return;
    if (job != JOB_DHCP && n->host.len == 0) {
        log_line(n, "Enter a host name or IPv4 address first.");
        return;
    }
    n->job = job;
    n->busy = true;
    if (!process_create_kernel("net-tool", worker, n, PROC_FLAG_KILLABLE)) {
        n->busy = false;
        log_line(n, "Could not start network worker (out of memory).");
    }
    wm_invalidate(w);
}

static void na_paint(struct window *w, struct canvas *c)
{
    struct netapp *n = w->state;
    const struct theme *th = theme_get();
    ui_clear(c);
    char buf[128], ip[16];
    struct netif *nif = net_default();
    int half = (c->w - 30) / 2;
    ui_panel(c, 10, 10, half, 196, "INTERFACE");
    if (!nif) {
        gfx_text(c, 22, 40, "No supported network adapter.", ui_font, th->critical);
        gfx_text(c, 22, 60, "Supported: Realtek RTL8139", ui_font, th->steel);
    } else {
        char mac[18];
        snprintf(buf, sizeof(buf), "%s (%s)", nif->name, nif->driver);
        ui_kv(c, 22, 36, 90, "Device", buf);
        ui_kv(c, 22, 56, 90, "MAC", mac_to_str(nif->mac, mac));
        ui_kv(c, 22, 76, 90, "Link", nif->link_up ? "up" : "down");
        ui_kv(c, 22, 96, 90, "IPv4", nif->configured ? ip_to_str(nif->ip, ip) : "unconfigured");
        if (nif->configured) {
            ui_kv(c, 22, 116, 90, "Netmask", ip_to_str(nif->netmask, ip));
            ui_kv(c, 22, 136, 90, "Gateway", ip_to_str(nif->gateway, ip));
            ui_kv(c, 22, 156, 90, "DNS", ip_to_str(nif->dns, ip));
        }
        snprintf(buf, sizeof(buf), "RX %lu pkts / %lu B   TX %lu pkts / %lu B", nif->rx_packets, nif->rx_bytes, nif->tx_packets, nif->tx_bytes);
        ui_text_clipped(c, 22, 180, half - 24, buf, ui_font, th->steel);
    }
    int rx = 20 + half;
    ui_panel(c, rx, 10, half, 196, "ARP CACHE");
    struct arp_entry_info e[8];
    size_t na = arp_snapshot(e, 8);
    for (size_t i = 0; i < na; i++) {
        char mac[18];
        snprintf(buf, sizeof(buf), "%-15s %s", ip_to_str(e[i].ip, ip), mac_to_str(e[i].mac, mac));
        gfx_text(c, rx + 12, 36 + (int)i * 20, buf, ui_font, th->text2);
    }
    if (!na)
        gfx_text(c, rx + 12, 36, "(empty)", ui_font, th->steel);

    ui_panel(c, 10, 216, c->w - 20, c->h - 226, "TOOLS");
    n->field = (struct ui_rect){ 22, 246, c->w - 330, 26 };
    ui_edit_draw(c, n->field, &n->host, wm_focused() == w, "host or IPv4 address (e.g. 10.0.2.2, example.com)");
    n->b_ping = (struct ui_rect){ c->w - 300, 246, 80, 26 };
    n->b_dns = (struct ui_rect){ c->w - 212, 246, 90, 26 };
    n->b_dhcp = (struct ui_rect){ c->w - 114, 246, 92, 26 };
    bool ready = nif && !n->busy;
    ui_button(c, n->b_ping, "PING", true, ready && nif->configured);
    ui_button(c, n->b_dns, "RESOLVE", false, ready && nif->configured);
    ui_button(c, n->b_dhcp, "RENEW", false, ready);
    uint64_t f = irq_save();
    n->seen_version = n->log_version;
    for (int i = 0; i < n->nlog; i++)
        ui_text_clipped(c, 22, 282 + i * 18, c->w - 44, n->log[i], ui_font, th->text);
    irq_restore(f);
    if (n->busy)
        gfx_text(c, c->w - 120, c->h - 30, "working...", ui_font, th->amber);
}

static void na_key(struct window *w, const struct key_event *ev)
{
    struct netapp *n = w->state;
    if (!ev->pressed)
        return;
    if (ev->key == KEY_ENTER)
        start_job(w, (ev->mods & MOD_SHIFT) ? JOB_DNS : JOB_PING);
    else
        ui_edit_key(&n->host, ev);
    wm_invalidate(w);
}

static void na_mouse(struct window *w, int x, int y, int kind, uint8_t b, int wheel)
{
    UNUSED(b); UNUSED(wheel);
    struct netapp *n = w->state;
    if (kind != M_DOWN)
        return;
    if (ui_hit(n->b_ping, x, y)) start_job(w, JOB_PING);
    else if (ui_hit(n->b_dns, x, y)) start_job(w, JOB_DNS);
    else if (ui_hit(n->b_dhcp, x, y)) start_job(w, JOB_DHCP);
    wm_invalidate(w);
}

static void na_tick(struct window *w, uint64_t now)
{
    struct netapp *n = w->state;
    if (n->log_version != n->seen_version || now - n->last >= 2000) {
        n->last = now;
        wm_invalidate(w);
    }
}

static void na_destroy(struct window *w)
{
    struct netapp *n = w->state;
    uint64_t f = irq_save();
    bool busy = n->busy;
    n->orphaned = busy;
    irq_restore(f);
    if (!busy)
        kfree(n);
}

static struct window *na_open(const char *arg)
{
    UNUSED(arg);
    struct netapp *n = kzalloc(sizeof(*n));
    struct window *w = n ? wm_create(&app_network, "GALACTIC NETWORK", 720, 520) : NULL;
    if (!w) {
        kfree(n);
        return NULL;
    }
    struct netif *nif = net_default();
    char ip[16];
    ui_edit_set(&n->host, nif && nif->configured ? ip_to_str(nif->gateway, ip) : "");
    log_line(n, "Enter: ping   Shift+Enter: resolve");
    w->state = n;
    w->paint = na_paint;
    w->key = na_key;
    w->mouse = na_mouse;
    w->tick = na_tick;
    w->destroy = na_destroy;
    return w;
}

const struct app_def app_network = {
    "Galactic Network", "Interface status, ping, DNS and DHCP", ICON_NETWORK, true, na_open, "Network",
};
