# M077/M078 — Wired network: Realtek RTL8111/8168 driver and IPv4 stack

PSRE 4.9.36 can use the PC's wired Ethernet port to reach the local network and the internet: get an
address by DHCP, ping, look up names (DNS), show web pages and download files (plain HTTP) onto the USB
stick. HTTPS is not supported yet.

## Supported cards

| Card | PCI ID | Notes |
|---|---|---|
| Realtek RTL8111/8168 (all versions: b … h, ep, fp) | 10EC:8168, 10EC:8161 | "Realtek PCIe GbE Family Controller" in Windows |
| Realtek RTL8169 | 10EC:8169 | older PCI Gigabit cards |
| Realtek RTL8139C+ | 10EC:8139 | what QEMU emulates (`-device rtl8139`), for testing |

To check which card a PC has: Windows Device Manager → Network adapters → the adapter → Properties →
Details → Hardware Ids (`PCI\VEN_10EC&DEV_8168…`), or `net` in PSRE. Intel cards, Realtek RTL8125
(2.5 GbE) and Wi-Fi are not supported.

## Using it

In the Terminal (desktop) or the serial console:

```
net                 card, link, address
net up              switch the network on and get an address from the router (DHCP)
ping 8.8.8.8        4 pings (ping HOST COUNT for more)
nslookup example.com
http http://example.com/              status, type, size and the first 1 KB of the page
wget http://example.com/file.zip      save the file onto the USB stick (FAT32), in its top folder
wget http://example.com/file.zip /Downloads/   or into a folder / under a name
net static 192.168.1.50/24 192.168.1.1 8.8.8.8 address by hand (no DHCP)
net down
```

`wget` opens the USB stick by itself if another drive is open. A file whose name exists gets " (2)". If
the download fails, the partial file is removed.

Networking stays off until `net up` or `net static`. PSRE runs no server: it answers ARP (needed to be
reachable at all), sends a reset for TCP segments nobody asked for, and does not answer pings.

In QEMU: `make run` now includes an RTL8139 on QEMU's user network (`QEMU_NET=` turns it off). The host
is 10.0.2.2: `python3 -m http.server 8000` on the host, then `http http://10.0.2.2:8000/` in PSRE.

## How it is built

* **M077 driver** (`kernel/src/m077/rtl8168.c`): finds the card on PCI, wakes it from a power-saving
  state (PCI PM D3 → D0, as Windows may leave it), maps the registers (MMIO BAR), resets the chip, reads the
  MAC, sets up 32 transmit and 64 receive descriptors (2 KiB buffers, below 4 GiB), switches receiver and
  transmitter on (own MAC, broadcast, multicast), masks all interrupts (polled). The chip version is read
  from TxConfig (e.g. 0x541 = RTL8168h); from the RTL8168g on, the PHY is reached through OCP instead of
  PHYAR. A PHY left powered down is powered up and auto-negotiation restarted. Link speed and duplex come
  from PHYstatus. The same code drives the RTL8139 in C+ mode (same descriptor format; other poll
  register).
* **M078 stack** (`kernel/src/m078/net.c`, `http.c`, `net_cmd.c`, `net_boot.c`):
  * Ethernet, ARP (16-entry cache, answers for our address), IPv4 (header checksum, no fragments, routing
    to the gateway for other networks), ICMP echo, UDP (checksums both ways);
  * DHCP client (discover/offer/request/ack with retries, broadcast replies, subnet mask, router, two DNS
    servers, lease; renews at half the lease, gives the address up when it runs out);
  * DNS resolver (A records, CNAME chains, compressed names, NXDOMAIN, asks the second server too);
  * TCP client: 3-way handshake with MSS option, sliding receive window (64 KiB), in-order delivery (out of
    order data is dropped and asked for again with a duplicate ACK), retransmission with doubling timeout,
    window probes, FIN/RST handling; at most 2 connections;
  * HTTP/1.0 GET with Host header; Content-Length, read-until-close and chunked bodies; up to 5 redirects;
    a redirect to https:// is reported as such.
  * Everything is polled: the commands poll while they wait (redrawing the screen 4 times a second so the
    Terminal shows progress), and once networking is on an event-loop task polls every 50 ms.
* Downloads are written through the FAT32 writer of 4.9.35 (`psre_copy_save_begin/write/end` in M076).

## Tests

* `tests/m077`: the driver against a model of the chip (RTL8168h and RTL8139C+): reset, MAC, PHY power-up via
  OCP, ring set-up, 100 frames sent across three ring wraps (padding to 60 bytes), 200 received (CRC cut
  off), a full receive ring, receive errors, link down, a chip that does not answer or never finishes its
  reset.
* `tests/m078`: the stack on a simulated network — a router with DHCP and DNS and a web server whose TCP
  drops every 7th segment, reorders and duplicates segments; PSRE's own frames are lost too. DHCP with loss,
  ping through the router, CNAME/NXDOMAIN/no-answer DNS, 300 KB and 100 KB downloads checked byte by byte,
  chunked bodies with extensions and trailers, redirects, 404, HTTPS refusal, connection refused, a server
  that never answers, a reset in the middle, an unknown gateway, DHCP renewal, ARP answers, resets for stray
  segments. This test found two bugs that are fixed: an ARP request overwrote the packet waiting for it,
  and chunk extensions were read as part of the chunk size.
* QEMU (RTL8139, user network, local web and DNS servers): DHCP, ping, DNS with CNAME and NXDOMAIN, HTTP
  pages, redirects, chunked bodies, a 3 MB download in the desktop Terminal saved onto a USB stick
  (identical to the original, fsck.fat clean).

**Not tested on real hardware yet.** The RTL8168 code follows Linux' r8169 driver, and the test model
checks it against the RTL8168 register layout, but no real RTL8168 was available. If `net` shows the card
but `net up` gets no address, the serial log (`[M077]` lines: chip version, link) shows how far it got.

## Limits

* No HTTPS (needs TLS), no IPv6, no IP fragments, no Wi-Fi, one card.
* No proxy support; captive portals (hotel Wi-Fi style logins) cannot be passed.
* While a command waits for the network, the keyboard is not read (commands give up after their timeout:
  DHCP 15 s, ping 2 s per reply, DNS 8 s, connect 10 s, downloads 10 min).
