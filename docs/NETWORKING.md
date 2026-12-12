# Networking (GALACTIC NETWORK)

## Hardware: RTL8139 (`kernel/drivers/network/rtl8139.c`)

* Found through PCI (`10EC:8139`); I/O BAR 0, legacy IRQ from config space;
  bus mastering is enabled.
* Receive: an 8 KiB ring (plus wrap slack) in physically contiguous memory
  below 4 GiB, WRAP mode, accepts broadcast, multicast and frames for our MAC.
  The IRQ handler copies each frame into the network core's 64-slot receive
  queue and advances `CAPR`; a corrupt ring header resets the receiver.
* Transmit: four descriptors with their own DMA buffers, used round-robin; the
  sender waits (bounded) for the descriptor to be released.
* Link state comes from the media status register.

QEMU provides this card with `-device rtl8139` (all VADOS scripts use it with
user-mode networking: guest `10.0.2.15`, gateway `10.0.2.2`, DNS `10.0.2.3`).

## Stack (`kernel/network/`)

```
 shell: ifconfig ping arp dns dhcp http netstat   GUI: Galactic Network
 ────────────────────────────────────────────────────────────────────
 DHCP client ─ DNS resolver        TCP client (tcp.c)
 UDP sockets (udp.c)                  │
 ICMP echo ─────────────── IPv4 ──────┘
 ARP cache ───── Ethernet ───── netif (RTL8139)
```

* **Threads**: the IRQ handler only copies frames; the `net-rx` kernel thread
  runs `eth_input` → ARP / IPv4 → ICMP / UDP / TCP. Senders build and transmit
  packets in their own thread.
* **Ethernet**: frames for our MAC or broadcast; padding to 60 bytes.
* **ARP**: 32-entry cache with 5-minute expiry; answers requests for our
  address; `arp_resolve` retries every 500 ms until its deadline; addresses of
  on-link senders are learned from incoming IPv4 packets.
* **IPv4**: header checksum verified; no fragmentation or reassembly
  (fragments are dropped, outgoing packets set DF); routing is "on-link or
  default gateway".
* **ICMP**: replies to echo requests; `icmp_ping` sends one request and measures
  the round-trip time with the TSC.
* **UDP**: up to 16 sockets with 8-datagram queues, ephemeral ports from
  49152, checksums generated and verified (zero checksum accepted).
* **DHCP**: DISCOVER → OFFER → REQUEST → ACK with broadcast replies; applies
  address, netmask, router, DNS server and lease time. Runs at boot (three
  attempts) and on demand (`dhcp`, "RENEW"). Leases are not renewed
  automatically.
* **DNS**: A-record queries over UDP to the DHCP-provided server, 3 attempts,
  handles name compression; dotted-quad names are returned directly.
* **TCP** (client side): three-way handshake with MSS option, 32 KiB receive
  ring with window advertisement and window updates, stop-and-wait sending with
  exponential retransmission (up to 6 tries per segment), in-order receive
  (out-of-order segments are dropped and re-acknowledged), FIN in both
  directions, RST handling, and RST replies for segments to closed ports.
  `http <host>` performs an HTTP/1.0 GET over it.

All protocol state is touched with interrupts disabled (single CPU), which also
serialises it against the `net-rx` thread.

## Limitations

* One interface; no loopback device; no IPv6.
* TCP: no listening sockets (no servers), no congestion control, no SACK or
  window scaling, no reassembly of out-of-order data, no TIME_WAIT timer.
* No socket system calls: networking is available to kernel code, shell
  commands and the GUI, not yet to ring-3 programs.
* `ping` to Internet hosts depends on the host: QEMU user networking forwards
  ICMP only when the host allows unprivileged ICMP sockets. The gateway
  `10.0.2.2` always answers.

## Tested

The integration suite (`tests/integration/run_tests.py console`) checks the DHCP
lease (`ifconfig`), `ping 10.0.2.2`, `dns example.com` and `http example.com`
(the last two are reported as skipped, not passed, when the host has no
Internet access). The in-kernel self-test checks ARP, ICMP and DNS.
