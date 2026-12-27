/*
 * M078 - IPv4 network stack: Ethernet, ARP, IPv4, ICMP echo, UDP, DHCP client, DNS resolver, TCP client.
 * HTTP is in http.c, the terminal commands in net_cmd.c. See include/psre/m078/net.h.
 *
 * Addresses are kept in host byte order (0x0A000202 = 10.0.2.2) and converted when packets are built.
 * One transmit frame buffer and one receive frame buffer; frames are handled as they arrive.
 */
#include <psre/m078/net.h>
#include <psre/m003/pit.h>
#include <psre/serial.h>

#define TICKS_PER_SECOND 100u

#define ETH_ARP    0x0806u
#define ETH_IPV4   0x0800u
#define PROTO_ICMP 1u
#define PROTO_TCP  6u
#define PROTO_UDP  17u

#define ARP_ENTRIES 16u
#define UDP_PORTS   4u

/* TCP */
#define TCP_RX_BUF      (64u * 1024u)
#define TCP_TX_BUF      (8u * 1024u)
#define TCP_MSS         1460u
#define TCP_MAX_RETRIES 7u

enum {
    TCP_CLOSED = 0,
    TCP_SYN_SENT,
    TCP_ESTABLISHED,
    TCP_FIN_WAIT_1,
    TCP_FIN_WAIT_2,
    TCP_CLOSE_WAIT,
    TCP_LAST_ACK,
    TCP_CLOSING,
    TCP_DONE
};

#define F_FIN 0x01u
#define F_SYN 0x02u
#define F_RST 0x04u
#define F_PSH 0x08u
#define F_ACK 0x10u

typedef struct {
    uint32_t ip;
    uint8_t mac[6];
    uint64_t ticks;
    bool used;
} arp_entry_t;

typedef void (*udp_handler_t)(uint32_t src_ip, uint16_t src_port, const uint8_t *data, uint32_t length);

typedef struct {
    uint16_t port;
    udp_handler_t handler;
} udp_port_t;

typedef struct {
    int state;
    uint32_t remote_ip;
    uint16_t local_port, remote_port;
    uint32_t iss, snd_una, snd_nxt, rcv_nxt;
    uint32_t snd_wnd, peer_mss;
    uint8_t rx[TCP_RX_BUF];
    uint32_t rx_head, rx_len; /* ring of received, not yet read bytes */
    uint8_t tx[TCP_TX_BUF];
    uint32_t tx_len; /* bytes from snd_una on: sent but not acknowledged, then not yet sent */
    bool fin_wanted, fin_sent, fin_received, reset, timed_out;
    uint64_t rto_at;
    uint32_t rto, retries;
    uint32_t advertised; /* window in the last segment sent */
    char error[64];
} tcp_conn_t;

static psre_net_if_t nic;
static psre_net_status_t st;
static void (*wait_hook)(void);
static uint8_t txf[1536], rxf[1536];
static arp_entry_t arp[ARP_ENTRIES];
static udp_port_t udp_ports[UDP_PORTS];
static tcp_conn_t tcp[PSRE_TCP_MAX];
static uint16_t ip_id = 1;
static uint64_t rng_state;

/* ---- small helpers ------------------------------------------------------------------------------------- */
static uint16_t get16(const uint8_t *p) {
    return (uint16_t)((p[0] << 8) | p[1]);
}

static uint32_t get32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void put16(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void put32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static void copy(void *d, const void *s, uint32_t n) {
    uint8_t *dd = (uint8_t *)d;
    const uint8_t *ss = (const uint8_t *)s;
    for (uint32_t i = 0; i < n; ++i) {
        dd[i] = ss[i];
    }
}

static void fill(void *d, uint8_t v, uint32_t n) {
    uint8_t *dd = (uint8_t *)d;
    for (uint32_t i = 0; i < n; ++i) {
        dd[i] = v;
    }
}

static bool mac_equal(const uint8_t *a, const uint8_t *b) {
    for (int i = 0; i < 6; ++i) {
        if (a[i] != b[i]) {
            return false;
        }
    }
    return true;
}

static void scopy(char *d, uint32_t cap, const char *s) {
    uint32_t i = 0;
    while (s && s[i] && i + 1u < cap) {
        d[i] = s[i];
        ++i;
    }
    d[i] = 0;
}

static uint64_t now(void) {
    return psre_pit_ticks();
}

static uint32_t random32(void) {
    if (!rng_state) {
        uint32_t lo, hi;
        __asm__ volatile("rdtsc" : "=a"(lo), "=d"(hi));
        rng_state = (((uint64_t)hi << 32) | lo) ^ 0x9E3779B97F4A7C15ull ^ (now() << 17);
        for (int i = 0; i < 6; ++i) {
            rng_state ^= (uint64_t)nic.mac[i] << (8 * i);
        }
    }
    rng_state ^= rng_state << 13;
    rng_state ^= rng_state >> 7;
    rng_state ^= rng_state << 17;
    return (uint32_t)(rng_state >> 16);
}

static void idle(void) {
    if (wait_hook) {
        wait_hook();
    }
}

void psre_net_set_wait_hook(void (*hook)(void)) {
    wait_hook = hook;
}

const psre_net_status_t *psre_net_get_status(void) {
    return &st;
}

void psre_net_format_ip(uint32_t ip, char out[16]) {
    uint32_t n = 0;
    for (int k = 3; k >= 0; --k) {
        uint32_t b = (ip >> (8 * k)) & 0xFFu;
        if (b >= 100u) {
            out[n++] = (char)('0' + b / 100u);
        }
        if (b >= 10u) {
            out[n++] = (char)('0' + (b / 10u) % 10u);
        }
        out[n++] = (char)('0' + b % 10u);
        if (k) {
            out[n++] = '.';
        }
    }
    out[n] = 0;
}

bool psre_net_parse_ip(const char *t, uint32_t *ip) {
    uint32_t v = 0;
    for (int part = 0; part < 4; ++part) {
        if (*t < '0' || *t > '9') {
            return false;
        }
        uint32_t b = 0;
        int digits = 0;
        while (*t >= '0' && *t <= '9') {
            b = b * 10u + (uint32_t)(*t++ - '0');
            if (++digits > 3 || b > 255u) {
                return false;
            }
        }
        v = (v << 8) | b;
        if (part < 3) {
            if (*t != '.') {
                return false;
            }
            ++t;
        }
    }
    if (*t) {
        return false;
    }
    *ip = v;
    return true;
}

static uint32_t csum_add(uint32_t sum, const uint8_t *p, uint32_t n) {
    for (uint32_t i = 0; i + 1u < n; i += 2u) {
        sum += get16(p + i);
    }
    if (n & 1u) {
        sum += (uint32_t)p[n - 1u] << 8;
    }
    return sum;
}

static uint16_t csum_fold(uint32_t sum) {
    while (sum >> 16) {
        sum = (sum & 0xFFFFu) + (sum >> 16);
    }
    return (uint16_t)~sum;
}

/* ---- Ethernet / ARP
 * ----------------------------------------------------------------------------------------- */
/* frame: a buffer with the payload at offset 14 (txf, or ARP's own buffer) */
static bool eth_send_buf(uint8_t *frame, const uint8_t dst[6], uint16_t type, uint32_t payload_len) {
    copy(frame, dst, 6);
    copy(frame + 6, nic.mac, 6);
    put16(frame + 12, type);
    if (!nic.send || !nic.send(frame, 14u + payload_len)) {
        return false;
    }
    ++st.tx_frames;
    st.tx_bytes += 14u + payload_len;
    return true;
}

static bool eth_send(const uint8_t dst[6], uint16_t type, uint32_t payload_len) {
    return eth_send_buf(txf, dst, type, payload_len);
}

static const uint8_t broadcast_mac[6] = {0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF};

static void arp_learn(uint32_t ip, const uint8_t mac[6]) {
    if (!ip) {
        return;
    }
    arp_entry_t *slot = &arp[0];
    for (uint32_t i = 0; i < ARP_ENTRIES; ++i) {
        if (arp[i].used && arp[i].ip == ip) {
            slot = &arp[i];
            break;
        }
        if (!arp[i].used || arp[i].ticks < slot->ticks) {
            slot = &arp[i];
        }
    }
    slot->used = true;
    slot->ip = ip;
    copy(slot->mac, mac, 6);
    slot->ticks = now();
}

static const arp_entry_t *arp_find(uint32_t ip) {
    for (uint32_t i = 0; i < ARP_ENTRIES; ++i) {
        if (arp[i].used && arp[i].ip == ip && now() - arp[i].ticks < 600u * TICKS_PER_SECOND) {
            return &arp[i];
        }
    }
    return 0;
}

/* ARP has its own frame buffer: it is sent while a packet waits in txf for the answer */
static uint8_t arpf[64];

static void arp_send(uint16_t op, const uint8_t dst_mac[6], const uint8_t target_mac[6], uint32_t target_ip) {
    uint8_t *a = arpf + 14;
    put16(a, 1); /* Ethernet */
    put16(a + 2, ETH_IPV4);
    a[4] = 6;
    a[5] = 4;
    put16(a + 6, op);
    copy(a + 8, nic.mac, 6);
    put32(a + 14, st.ip);
    copy(a + 18, target_mac, 6);
    put32(a + 24, target_ip);
    (void)eth_send_buf(arpf, dst_mac, ETH_ARP, 28);
}

static void arp_input(const uint8_t *a, uint32_t len) {
    if (len < 28u || get16(a) != 1u || get16(a + 2) != ETH_IPV4 || a[4] != 6u || a[5] != 4u) {
        return;
    }
    uint16_t op = get16(a + 6);
    uint32_t sender_ip = get32(a + 14), target_ip = get32(a + 24);
    if (!st.configured || target_ip != st.ip) {
        if (op == 2u && arp_find(sender_ip)) {
            arp_learn(sender_ip, a + 8); /* refresh known entries only */
        }
        return;
    }
    arp_learn(sender_ip, a + 8);
    if (op == 1u) { /* who has our address: tell them (a host must answer this to be reachable) */
        arp_send(2, a + 8, a + 8, sender_ip);
        ++st.arp_replies_sent;
    }
}

/* MAC for the next hop to ip; asks with ARP and waits up to ~3 s. */
static bool next_hop_mac(uint32_t ip, uint8_t mac[6]) {
    if (ip == 0xFFFFFFFFu || (st.mask && st.mask != 0xFFFFFFFFu && (ip | st.mask) == 0xFFFFFFFFu)) {
        copy(mac, broadcast_mac, 6);
        return true;
    }
    uint32_t hop = ip;
    if (st.mask && (ip & st.mask) != (st.ip & st.mask)) {
        if (!st.gateway) {
            scopy(st.message, sizeof st.message,
                  "no gateway (router) for addresses outside the local network");
            return false;
        }
        hop = st.gateway;
    }
    for (int attempt = 0; attempt < 3; ++attempt) {
        const arp_entry_t *e = arp_find(hop);
        if (e) {
            copy(mac, e->mac, 6);
            return true;
        }
        static const uint8_t zero_mac[6] = {0, 0, 0, 0, 0, 0};
        arp_send(1, broadcast_mac, zero_mac, hop);
        uint64_t deadline = now() + TICKS_PER_SECOND;
        while (now() < deadline) {
            psre_net_poll();
            e = arp_find(hop);
            if (e) {
                copy(mac, e->mac, 6);
                return true;
            }
            idle();
        }
    }
    char ipt[16];
    psre_net_format_ip(hop, ipt);
    scopy(st.message, sizeof st.message, "no answer from ");
    uint32_t n = 0;
    while (st.message[n]) {
        ++n;
    }
    scopy(st.message + n, sizeof st.message - n, ipt);
    return false;
}

/* ---- IPv4 --------------------------------------------------------------------------------------------- */
/* payload is already in txf + 34; builds the IP header and sends. */
static bool ip_send(uint32_t dst, uint8_t proto, uint32_t payload_len) {
    uint8_t mac[6];
    if (!next_hop_mac(dst, mac)) {
        return false;
    }
    uint8_t *h = txf + 14;
    h[0] = 0x45;
    h[1] = 0;
    put16(h + 2, 20u + payload_len);
    put16(h + 4, ip_id++);
    put16(h + 6, 0x4000); /* don't fragment */
    h[8] = 64;
    h[9] = proto;
    put16(h + 10, 0);
    put32(h + 12, st.ip);
    put32(h + 16, dst);
    put16(h + 10, csum_fold(csum_add(0, h, 20)));
    return eth_send(mac, ETH_IPV4, 20u + payload_len);
}

static uint32_t pseudo_sum(uint32_t src, uint32_t dst, uint8_t proto, uint32_t len) {
    uint32_t sum = (src >> 16) + (src & 0xFFFFu) + (dst >> 16) + (dst & 0xFFFFu);
    return sum + proto + len;
}

/* ---- ICMP echo (ping) -----------------------------------------------------------------------------------
 */
static uint16_t ping_id;
static uint16_t ping_seq_wanted;
static bool ping_got;
static uint8_t ping_ttl;
static uint32_t ping_from;

static void icmp_input(uint32_t src, uint8_t ttl, const uint8_t *p, uint32_t len) {
    if (len < 8u || csum_fold(csum_add(0, p, len)) != 0) {
        return;
    }
    if (p[0] == 0u && get16(p + 4) == ping_id && get16(p + 6) == ping_seq_wanted) { /* echo reply */
        ping_got = true;
        ping_ttl = ttl;
        ping_from = src;
    }
    /* echo requests (type 8) are not answered: PSRE offers nothing on the network */
}

bool psre_net_ping(uint32_t ip, uint16_t seq, uint32_t timeout, uint32_t *rtt, uint8_t *ttl) {
    if (!st.configured) {
        scopy(st.message, sizeof st.message, "no IP address yet: run 'net up' (DHCP) or 'net static'");
        return false;
    }
    if (!ping_id) {
        ping_id = (uint16_t)(random32() | 1u);
    }
    uint8_t *p = txf + 34;
    p[0] = 8;
    p[1] = 0;
    put16(p + 2, 0);
    put16(p + 4, ping_id);
    put16(p + 6, seq);
    for (uint32_t i = 0; i < 32u; ++i) {
        p[8 + i] = (uint8_t)('a' + i % 23u);
    }
    put16(p + 2, csum_fold(csum_add(0, p, 40)));
    ping_seq_wanted = seq;
    ping_got = false;
    uint64_t start = now();
    if (!ip_send(ip, PROTO_ICMP, 40)) {
        return false;
    }
    while (now() - start < timeout) {
        psre_net_poll();
        if (ping_got && ping_from == ip) {
            if (rtt) {
                *rtt = (uint32_t)(now() - start);
            }
            if (ttl) {
                *ttl = ping_ttl;
            }
            return true;
        }
        idle();
    }
    scopy(st.message, sizeof st.message, "no reply (timed out)");
    return false;
}

/* ---- UDP
 * ---------------------------------------------------------------------------------------------------- */
static bool udp_bind(uint16_t port, udp_handler_t h) {
    for (uint32_t i = 0; i < UDP_PORTS; ++i) {
        if (!udp_ports[i].port || udp_ports[i].port == port) {
            udp_ports[i].port = port;
            udp_ports[i].handler = h;
            return true;
        }
    }
    return false;
}

static void udp_unbind(uint16_t port) {
    for (uint32_t i = 0; i < UDP_PORTS; ++i) {
        if (udp_ports[i].port == port) {
            udp_ports[i].port = 0;
            udp_ports[i].handler = 0;
        }
    }
}

/* data already at txf + 42 */
static bool udp_send(uint32_t dst, uint16_t sport, uint16_t dport, uint32_t len) {
    uint8_t *u = txf + 34;
    put16(u, sport);
    put16(u + 2, dport);
    put16(u + 4, 8u + len);
    put16(u + 6, 0);
    uint16_t c = csum_fold(csum_add(pseudo_sum(st.ip, dst, PROTO_UDP, 8u + len), u, 8u + len));
    put16(u + 6, c ? c : 0xFFFFu);
    return ip_send(dst, PROTO_UDP, 8u + len);
}

static void udp_input(uint32_t src, uint32_t dst, const uint8_t *u, uint32_t len) {
    if (len < 8u || get16(u + 4) < 8u || get16(u + 4) > len) {
        return;
    }
    uint32_t ulen = get16(u + 4);
    if (get16(u + 6) && csum_fold(csum_add(pseudo_sum(src, dst, PROTO_UDP, ulen), u, ulen)) != 0) {
        ++st.rx_dropped;
        return;
    }
    uint16_t dport = get16(u + 2);
    for (uint32_t i = 0; i < UDP_PORTS; ++i) {
        if (udp_ports[i].port == dport && udp_ports[i].handler) {
            udp_ports[i].handler(src, get16(u), u + 8, ulen - 8u);
            return;
        }
    }
}

/* ---- TCP input (the rest of TCP is further down) --------------------------------------------------------
 */
static void tcp_input(uint32_t src, uint32_t dst, const uint8_t *t, uint32_t len);

/* ---- receive path
 * ------------------------------------------------------------------------------------------ */
static void ip_input(const uint8_t *h, uint32_t len) {
    if (len < 20u || (h[0] >> 4) != 4u) {
        return;
    }
    uint32_t ihl = (uint32_t)(h[0] & 15u) * 4u;
    uint32_t total = get16(h + 2);
    if (ihl < 20u || total < ihl || total > len || csum_fold(csum_add(0, h, ihl)) != 0) {
        ++st.rx_dropped;
        return;
    }
    if (get16(h + 6) & 0x3FFFu) { /* a fragment: not supported */
        ++st.rx_dropped;
        return;
    }
    uint32_t src = get32(h + 12), dst = get32(h + 16);
    bool ours = (st.configured && dst == st.ip) || dst == 0xFFFFFFFFu ||
                (st.mask && st.mask != 0xFFFFFFFFu && (dst | st.mask) == 0xFFFFFFFFu) || !st.configured;
    if (!ours) {
        return;
    }
    const uint8_t *p = h + ihl;
    uint32_t plen = total - ihl;
    if (h[9] == PROTO_ICMP) {
        icmp_input(src, h[8], p, plen);
    } else if (h[9] == PROTO_UDP) {
        udp_input(src, dst, p, plen);
    } else if (h[9] == PROTO_TCP && st.configured && dst == st.ip) {
        tcp_input(src, dst, p, plen);
    }
}

static void tcp_timers(void);
static void dhcp_timers(void);

/* poll_depth > 1: polled from inside ip_send while it waits for an ARP answer. Then only ARP is handled:
   anything else would build a reply in txf, where the waiting packet is (TCP sends dropped data again). */
static int poll_depth;

void psre_net_poll(void) {
    if (!st.up || !nic.receive) {
        return;
    }
    ++poll_depth;
    for (int budget = 0; budget < 64; ++budget) {
        uint32_t n = nic.receive(rxf, sizeof rxf);
        if (!n) {
            break;
        }
        ++st.rx_frames;
        st.rx_bytes += n;
        if (n < 14u) {
            continue;
        }
        bool to_us = mac_equal(rxf, nic.mac) || mac_equal(rxf, broadcast_mac);
        if (!to_us) {
            continue;
        }
        uint16_t type = get16(rxf + 12);
        if (type == ETH_ARP) {
            arp_input(rxf + 14, n - 14u);
        } else if (type == ETH_IPV4 && poll_depth == 1) {
            ip_input(rxf + 14, n - 14u);
        } else if (type == ETH_IPV4) {
            ++st.rx_dropped;
        }
    }
    if (poll_depth == 1) {
        tcp_timers();
        dhcp_timers();
    }
    --poll_depth;
}

void psre_net_sleep(uint32_t ticks) {
    uint64_t until = now() + ticks;
    while (now() < until) {
        psre_net_poll();
        idle();
    }
}

void psre_net_attach(const psre_net_if_t *n) {
    copy(&nic, n, sizeof nic);
    st.attached = n && n->send && n->receive;
    copy(st.mac, nic.mac, 6);
}

bool psre_net_up(void) {
    if (!st.attached) {
        scopy(st.message, sizeof st.message, "no network card (supported: Realtek RTL8111/8168)");
        return false;
    }
    st.up = true;
    return true;
}

void psre_net_down(void) {
    for (int i = 0; i < PSRE_TCP_MAX; ++i) {
        tcp[i].state = TCP_CLOSED;
    }
    st.up = st.configured = st.dhcp = false;
    st.ip = st.mask = st.gateway = st.dns[0] = st.dns[1] = 0;
    fill(arp, 0, sizeof arp);
}

void psre_net_set_static(uint32_t ip, uint32_t mask, uint32_t gateway, uint32_t dns) {
    st.ip = ip;
    st.mask = mask;
    st.gateway = gateway;
    st.dns[0] = dns;
    st.dns[1] = 0;
    st.dhcp = false;
    st.configured = ip != 0;
    fill(arp, 0, sizeof arp);
}

/* ---- DHCP client -----------------------------------------------------------------------------------------
 */
enum {
    DHCP_IDLE,
    DHCP_DISCOVER,
    DHCP_REQUEST,
    DHCP_BOUND
};

static int dhcp_state;
static uint32_t dhcp_xid, dhcp_offer_ip, dhcp_offer_server;
static bool dhcp_nak;
static uint64_t dhcp_renew_at, dhcp_next_try, dhcp_expire_at;

static void dhcp_send(uint8_t type, uint32_t requested, uint32_t server, uint32_t ciaddr) {
    uint8_t *d = txf + 42;
    fill(d, 0, 240 + 64);
    d[0] = 1; /* request */
    d[1] = 1; /* Ethernet */
    d[2] = 6;
    put32(d + 4, dhcp_xid);
    put16(d + 10, ciaddr ? 0 : 0x8000); /* broadcast the answer: we have no address yet */
    put32(d + 12, ciaddr);
    copy(d + 28, nic.mac, 6);
    put32(d + 236, 0x63825363u); /* magic cookie */
    uint32_t o = 240;
    d[o++] = 53;
    d[o++] = 1;
    d[o++] = type;
    d[o++] = 61; /* client id */
    d[o++] = 7;
    d[o++] = 1;
    copy(d + o, nic.mac, 6);
    o += 6;
    d[o++] = 12; /* host name */
    d[o++] = 4;
    copy(d + o, "PSRE", 4);
    o += 4;
    if (requested) {
        d[o++] = 50;
        d[o++] = 4;
        put32(d + o, requested);
        o += 4;
    }
    if (server) {
        d[o++] = 54;
        d[o++] = 4;
        put32(d + o, server);
        o += 4;
    }
    d[o++] = 55; /* parameters wanted: mask, router, DNS, lease, server id */
    d[o++] = 5;
    d[o++] = 1;
    d[o++] = 3;
    d[o++] = 6;
    d[o++] = 51;
    d[o++] = 54;
    d[o++] = 255;
    uint32_t saved_ip = st.ip;
    if (!ciaddr) {
        st.ip = 0; /* from 0.0.0.0 */
    }
    (void)udp_send(ciaddr && server ? server : 0xFFFFFFFFu, 68, 67, o);
    st.ip = saved_ip;
}

static void dhcp_handler(uint32_t src, uint16_t sport, const uint8_t *d, uint32_t len) {
    (void)src;
    if (sport != 67u || len < 240u || d[0] != 2u || get32(d + 4) != dhcp_xid ||
        get32(d + 236) != 0x63825363u || !mac_equal(d + 28, nic.mac)) {
        return;
    }
    uint32_t yiaddr = get32(d + 16);
    uint8_t type = 0;
    uint32_t mask = 0, router = 0, dns1 = 0, dns2 = 0, lease = 0, server = 0;
    for (uint32_t o = 240; o < len;) {
        uint8_t code = d[o];
        if (code == 255u) {
            break;
        }
        if (code == 0u) {
            ++o;
            continue;
        }
        if (o + 1u >= len) {
            break;
        }
        uint32_t l = d[o + 1];
        const uint8_t *v = d + o + 2;
        if (o + 2u + l > len) {
            break;
        }
        if (code == 53u && l >= 1u) {
            type = v[0];
        } else if (code == 1u && l >= 4u) {
            mask = get32(v);
        } else if (code == 3u && l >= 4u) {
            router = get32(v);
        } else if (code == 6u && l >= 4u) {
            dns1 = get32(v);
            if (l >= 8u) {
                dns2 = get32(v + 4);
            }
        } else if (code == 51u && l >= 4u) {
            lease = get32(v);
        } else if (code == 54u && l >= 4u) {
            server = get32(v);
        }
        o += 2u + l;
    }
    if (type == 2u && dhcp_state == DHCP_DISCOVER && yiaddr) { /* OFFER */
        dhcp_offer_ip = yiaddr;
        dhcp_offer_server = server;
        dhcp_state = DHCP_REQUEST;
        dhcp_send(3, yiaddr, server, 0);
        dhcp_next_try = now() + 3u * TICKS_PER_SECOND;
    } else if (type == 5u && (dhcp_state == DHCP_REQUEST || dhcp_state == DHCP_BOUND)) { /* ACK */
        bool renewal = dhcp_state == DHCP_BOUND;
        st.ip = yiaddr;
        st.mask = mask ? mask : 0xFFFFFF00u;
        st.gateway = router;
        st.dns[0] = dns1;
        st.dns[1] = dns2;
        st.dhcp_server = server ? server : dhcp_offer_server;
        st.lease_seconds = lease ? lease : 3600u;
        st.lease_start_ticks = now();
        st.configured = st.dhcp = true;
        uint64_t l = (uint64_t)st.lease_seconds * TICKS_PER_SECOND;
        dhcp_renew_at = now() + l / 2u;
        dhcp_expire_at = now() + l;
        dhcp_state = DHCP_BOUND;
        if (renewal) {
            ++st.dhcp_renewals;
        }
    } else if (type == 6u) { /* NAK */
        dhcp_nak = true;
        if (dhcp_state == DHCP_BOUND) {
            st.configured = false;
            dhcp_state = DHCP_IDLE;
        } else {
            dhcp_state = DHCP_DISCOVER;
        }
    }
}

bool psre_net_dhcp(uint32_t timeout) {
    if (!st.up && !psre_net_up()) {
        return false;
    }
    if (!nic.link_up || !nic.link_up()) {
        scopy(st.message, sizeof st.message, "no link: is the network cable plugged in?");
        /* go on anyway: the link may come up during the wait */
    }
    st.configured = st.dhcp = false;
    st.ip = 0;
    dhcp_xid = random32();
    dhcp_nak = false;
    (void)udp_bind(68, dhcp_handler);
    dhcp_state = DHCP_DISCOVER;
    uint64_t start = now();
    uint64_t next = 0;
    uint32_t interval = 2u * TICKS_PER_SECOND;
    while (now() - start < timeout) {
        if (dhcp_state == DHCP_DISCOVER && now() >= next) {
            dhcp_send(1, 0, 0, 0);
            next = now() + interval;
            interval = interval < 8u * TICKS_PER_SECOND ? interval * 2u : interval;
        }
        if (dhcp_state == DHCP_REQUEST && now() >= dhcp_next_try) { /* no ACK: start again */
            dhcp_state = DHCP_DISCOVER;
            next = 0;
        }
        psre_net_poll();
        if (dhcp_state == DHCP_BOUND) {
            scopy(st.message, sizeof st.message, "address received from DHCP");
            return true;
        }
        idle();
    }
    dhcp_state = DHCP_IDLE;
    scopy(st.message, sizeof st.message,
          dhcp_nak ? "the DHCP server refused the address" : "no answer from a DHCP server (router)");
    return false;
}

/* renew at half the lease, give the address up when it runs out */
static void dhcp_timers(void) {
    if (dhcp_state != DHCP_BOUND || !st.dhcp) {
        return;
    }
    uint64_t t = now();
    if (t >= dhcp_expire_at) {
        st.configured = false;
        dhcp_state = DHCP_IDLE;
        scopy(st.message, sizeof st.message, "the DHCP lease ran out; run 'net up' again");
        return;
    }
    if (t >= dhcp_renew_at) {
        dhcp_renew_at = t + 60u * TICKS_PER_SECOND; /* again in a minute if no answer */
        dhcp_send(3, 0, st.dhcp_server, st.ip);
    }
}

/* ---- DNS -------------------------------------------------------------------------------------------------
 */
static uint16_t dns_id, dns_port;
static bool dns_done, dns_failed;
static uint32_t dns_answer;
static uint8_t dns_rcode;

/* skips a (possibly compressed) name; returns the offset after it or 0 */
static uint32_t dns_skip_name(const uint8_t *m, uint32_t len, uint32_t o) {
    for (int guard = 0; guard < 128 && o < len; ++guard) {
        uint8_t l = m[o];
        if (l == 0u) {
            return o + 1u;
        }
        if ((l & 0xC0u) == 0xC0u) {
            return o + 2u <= len ? o + 2u : 0u;
        }
        o += 1u + l;
    }
    return 0;
}

static void dns_handler(uint32_t src, uint16_t sport, const uint8_t *m, uint32_t len) {
    (void)src;
    if (sport != 53u || len < 12u || get16(m) != dns_id || !(m[2] & 0x80u)) {
        return;
    }
    dns_rcode = m[3] & 15u;
    uint32_t qd = get16(m + 4), an = get16(m + 6);
    uint32_t o = 12;
    for (uint32_t i = 0; i < qd && o; ++i) {
        o = dns_skip_name(m, len, o);
        o = o ? o + 4u : 0u;
    }
    for (uint32_t i = 0; i < an && o && o < len; ++i) {
        o = dns_skip_name(m, len, o);
        if (!o || o + 10u > len) {
            break;
        }
        uint16_t type = get16(m + o), cls = get16(m + o + 2);
        uint16_t rdlen = get16(m + o + 8);
        o += 10u;
        if (o + rdlen > len) {
            break;
        }
        if (type == 1u && cls == 1u && rdlen == 4u) { /* A record (after any CNAMEs) */
            dns_answer = get32(m + o);
            dns_done = true;
            return;
        }
        o += rdlen;
    }
    dns_failed = true;
}

bool psre_net_resolve(const char *name, uint32_t *ip, uint32_t timeout) {
    if (psre_net_parse_ip(name, ip)) {
        return true;
    }
    if (!st.configured) {
        scopy(st.message, sizeof st.message, "no IP address yet: run 'net up'");
        return false;
    }
    if (!st.dns[0]) {
        scopy(st.message, sizeof st.message, "no DNS server known (set one with 'net static')");
        return false;
    }
    uint32_t nlen = 0;
    while (name[nlen]) {
        ++nlen;
    }
    if (!nlen || nlen > 250u) {
        scopy(st.message, sizeof st.message, "bad host name");
        return false;
    }
    dns_port = (uint16_t)(49152u + random32() % 16000u);
    (void)udp_bind(dns_port, dns_handler);
    bool ok = false;
    uint32_t per_try = timeout / 4u > TICKS_PER_SECOND ? timeout / 4u : TICKS_PER_SECOND;
    for (int attempt = 0; attempt < 4 && !ok; ++attempt) {
        uint32_t server = st.dns[(attempt & 1) && st.dns[1] ? 1 : 0];
        dns_id = (uint16_t)random32();
        dns_done = dns_failed = false;
        uint8_t *q = txf + 42;
        put16(q, dns_id);
        put16(q + 2, 0x0100); /* recursion desired */
        put16(q + 4, 1);
        put16(q + 6, 0);
        put16(q + 8, 0);
        put16(q + 10, 0);
        uint32_t o = 12;
        uint32_t label = o++;
        for (uint32_t i = 0; i <= nlen; ++i) {
            if (i == nlen || name[i] == '.') {
                uint32_t l = o - label - 1u;
                if (l == 0u || l > 63u) {
                    if (i == nlen && l == 0u && i > 0u) { /* trailing dot */
                        break;
                    }
                    udp_unbind(dns_port);
                    scopy(st.message, sizeof st.message, "bad host name");
                    return false;
                }
                q[label] = (uint8_t)l;
                label = o++;
            } else {
                q[o++] = (uint8_t)name[i];
            }
        }
        q[label] = 0;
        o = label + 1u;
        put16(q + o, 1); /* A */
        put16(q + o + 2, 1);
        o += 4u;
        if (!udp_send(server, dns_port, 53, o)) {
            continue;
        }
        uint64_t deadline = now() + per_try;
        while (now() < deadline && !dns_done && !dns_failed) {
            psre_net_poll();
            idle();
        }
        if (dns_done) {
            *ip = dns_answer;
            ok = true;
        } else if (dns_failed) {
            break; /* a real answer without an address: no point asking again */
        }
    }
    udp_unbind(dns_port);
    if (!ok) {
        scopy(st.message, sizeof st.message,
              dns_failed ? (dns_rcode == 3u ? "name not found" : "the name has no IPv4 address")
                         : "no answer from the DNS server");
    }
    return ok;
}

/* ---- TCP
 * ----------------------------------------------------------------------------------------------------- */
static bool seq_lt(uint32_t a, uint32_t b) {
    return (int32_t)(a - b) < 0;
}

static bool seq_le(uint32_t a, uint32_t b) {
    return (int32_t)(a - b) <= 0;
}

static uint32_t rx_free(const tcp_conn_t *c) {
    return TCP_RX_BUF - c->rx_len;
}

/* builds and sends one TCP segment; data may be 0 */
static bool tcp_raw(uint32_t rip, uint16_t lport, uint16_t rport, uint32_t seq, uint32_t ack, uint8_t flags,
                    uint32_t wnd, const uint8_t *data, uint32_t len) {
    uint8_t *t = txf + 34;
    uint32_t hlen = (flags & F_SYN) ? 24u : 20u;
    put16(t, lport);
    put16(t + 2, rport);
    put32(t + 4, seq);
    put32(t + 8, (flags & F_ACK) ? ack : 0u);
    t[12] = (uint8_t)((hlen / 4u) << 4);
    t[13] = flags;
    put16(t + 14, wnd > 0xFFFFu ? 0xFFFFu : wnd);
    put16(t + 16, 0);
    put16(t + 18, 0);
    if (flags & F_SYN) {
        t[20] = 2; /* MSS */
        t[21] = 4;
        put16(t + 22, TCP_MSS);
    }
    for (uint32_t i = 0; i < len; ++i) {
        t[hlen + i] = data[i];
    }
    put16(t + 16, csum_fold(csum_add(pseudo_sum(st.ip, rip, PROTO_TCP, hlen + len), t, hlen + len)));
    return ip_send(rip, PROTO_TCP, hlen + len);
}

/* one segment of connection c: data[0..len) from the transmit buffer at offset off */
static bool tcp_segment(tcp_conn_t *c, uint8_t flags, uint32_t seq, uint32_t off, uint32_t len) {
    uint32_t wnd = rx_free(c) > 0xFFFFu ? 0xFFFFu : rx_free(c);
    c->advertised = wnd;
    return tcp_raw(c->remote_ip, c->local_port, c->remote_port, seq, c->rcv_nxt, flags, wnd, c->tx + off,
                   len);
}

static void tcp_ack_now(tcp_conn_t *c) {
    (void)tcp_segment(c, F_ACK, c->snd_nxt, 0, 0);
}

/* sends data not yet sent (as far as the window allows), then our FIN if wanted */
static void tcp_output(tcp_conn_t *c) {
    if (c->state != TCP_ESTABLISHED && c->state != TCP_CLOSE_WAIT && c->state != TCP_FIN_WAIT_1 &&
        c->state != TCP_LAST_ACK) {
        return;
    }
    uint32_t in_flight = c->snd_nxt - c->snd_una - (c->fin_sent ? 1u : 0u);
    uint32_t window = c->snd_wnd ? c->snd_wnd : 1u;
    while (in_flight < c->tx_len && in_flight < window) {
        uint32_t n = c->tx_len - in_flight;
        uint32_t mss = c->peer_mss ? c->peer_mss : 536u;
        if (n > mss) {
            n = mss;
        }
        if (n > window - in_flight) {
            n = window - in_flight;
        }
        if (!tcp_segment(c, F_ACK | F_PSH, c->snd_nxt, in_flight, n)) {
            return;
        }
        c->snd_nxt += n;
        in_flight += n;
        if (!c->rto_at) {
            c->rto_at = now() + c->rto;
        }
    }
    if (c->fin_wanted && !c->fin_sent && in_flight == c->tx_len) {
        if (tcp_segment(c, F_FIN | F_ACK, c->snd_nxt, 0, 0)) {
            c->fin_sent = true;
            ++c->snd_nxt;
            c->state = c->state == TCP_CLOSE_WAIT ? TCP_LAST_ACK : TCP_FIN_WAIT_1;
            if (!c->rto_at) {
                c->rto_at = now() + c->rto;
            }
        }
    }
}

static void tcp_fail(tcp_conn_t *c, const char *why) {
    scopy(c->error, sizeof c->error, why);
    c->state = TCP_DONE;
}

static void tcp_send_reset(uint32_t src, const uint8_t *t, uint32_t datalen) {
    uint8_t flags = t[13];
    if (flags & F_RST) {
        return;
    }
    if (flags & F_ACK) {
        (void)tcp_raw(src, get16(t + 2), get16(t), get32(t + 8), 0, F_RST, 0, 0, 0);
    } else {
        uint32_t ack = get32(t + 4) + datalen + ((flags & F_SYN) ? 1u : 0u) + ((flags & F_FIN) ? 1u : 0u);
        (void)tcp_raw(src, get16(t + 2), get16(t), 0, ack, F_RST | F_ACK, 0, 0, 0);
    }
    ++st.tcp_resets_sent;
}

static void tcp_input(uint32_t src, uint32_t dst, const uint8_t *t, uint32_t len) {
    if (len < 20u || csum_fold(csum_add(pseudo_sum(src, dst, PROTO_TCP, len), t, len)) != 0) {
        ++st.rx_dropped;
        return;
    }
    uint32_t hlen = (uint32_t)(t[12] >> 4) * 4u;
    if (hlen < 20u || hlen > len) {
        return;
    }
    uint16_t sport = get16(t), dport = get16(t + 2);
    uint32_t seq = get32(t + 4), ack = get32(t + 8);
    uint8_t flags = t[13];
    uint32_t wnd = get16(t + 14);
    const uint8_t *data = t + hlen;
    uint32_t dlen = len - hlen;
    tcp_conn_t *c = 0;
    for (int i = 0; i < PSRE_TCP_MAX; ++i) {
        if (tcp[i].state != TCP_CLOSED && tcp[i].state != TCP_DONE && tcp[i].remote_ip == src &&
            tcp[i].remote_port == sport && tcp[i].local_port == dport) {
            c = &tcp[i];
        }
    }
    if (!c) {
        tcp_send_reset(src, t, dlen); /* nothing listens here */
        return;
    }
    if (c->state == TCP_SYN_SENT) {
        if ((flags & F_ACK) && ack != c->iss + 1u) {
            if (!(flags & F_RST)) {
                tcp_send_reset(src, t, dlen);
            }
            return;
        }
        if (flags & F_RST) {
            if (flags & F_ACK) {
                c->reset = true;
                tcp_fail(c, "connection refused");
            }
            return;
        }
        if ((flags & F_SYN) && (flags & F_ACK)) {
            c->rcv_nxt = seq + 1u;
            c->snd_una = ack;
            c->snd_wnd = wnd;
            c->peer_mss = 536u;
            for (uint32_t o = 20; o + 1u < hlen;) { /* options: MSS */
                uint8_t kind = t[o];
                if (kind == 0u) {
                    break;
                }
                if (kind == 1u) {
                    ++o;
                    continue;
                }
                uint8_t l = t[o + 1];
                if (l < 2u || o + l > hlen) {
                    break;
                }
                if (kind == 2u && l == 4u) {
                    c->peer_mss = get16(t + o + 2);
                }
                o += l;
            }
            if (c->peer_mss > TCP_MSS) {
                c->peer_mss = TCP_MSS;
            }
            c->state = TCP_ESTABLISHED;
            c->rto_at = 0;
            c->retries = 0;
            tcp_ack_now(c);
        }
        return;
    }
    /* synchronized states */
    if (flags & F_RST) {
        if (seq_le(c->rcv_nxt, seq) && seq_lt(seq, c->rcv_nxt + (c->advertised ? c->advertised : 1u))) {
            c->reset = true;
            tcp_fail(c, "the connection was reset by the server");
        }
        return;
    }
    if (flags & F_SYN) { /* a SYN now is a retransmitted SYN-ACK: answer with an ACK */
        tcp_ack_now(c);
        return;
    }
    if (flags & F_ACK) {
        if (seq_lt(c->snd_una, ack) && seq_le(ack, c->snd_nxt)) {
            uint32_t acked = ack - c->snd_una;
            bool fin_acked = c->fin_sent && ack == c->snd_nxt;
            uint32_t data_acked = acked - (fin_acked ? 1u : 0u);
            if (data_acked > c->tx_len) {
                data_acked = c->tx_len;
            }
            for (uint32_t i = data_acked; i < c->tx_len; ++i) {
                c->tx[i - data_acked] = c->tx[i];
            }
            c->tx_len -= data_acked;
            c->snd_una = ack;
            c->retries = 0;
            c->rto = c->rto > 100u ? c->rto : 100u;
            c->rto_at = c->snd_una == c->snd_nxt ? 0 : now() + c->rto;
            if (fin_acked) {
                if (c->state == TCP_FIN_WAIT_1) {
                    c->state = TCP_FIN_WAIT_2;
                } else if (c->state == TCP_CLOSING || c->state == TCP_LAST_ACK) {
                    c->state = TCP_DONE;
                }
            }
        }
        c->snd_wnd = wnd;
    }
    bool need_ack = false;
    if (dlen) {
        if (seq == c->rcv_nxt &&
            (c->state == TCP_ESTABLISHED || c->state == TCP_FIN_WAIT_1 || c->state == TCP_FIN_WAIT_2)) {
            uint32_t take = dlen < rx_free(c) ? dlen : rx_free(c);
            for (uint32_t i = 0; i < take; ++i) {
                c->rx[(c->rx_head + c->rx_len + i) % TCP_RX_BUF] = data[i];
            }
            c->rx_len += take;
            c->rcv_nxt += take;
            if (take < dlen) {
                flags &= (uint8_t)~F_FIN; /* the FIN comes after data we could not take */
            }
        } else if (seq_lt(seq, c->rcv_nxt) && seq_lt(c->rcv_nxt, seq + dlen) &&
                   (c->state == TCP_ESTABLISHED || c->state == TCP_FIN_WAIT_1 ||
                    c->state == TCP_FIN_WAIT_2)) {
            /* partly old data: take the new part */
            uint32_t skip = c->rcv_nxt - seq;
            uint32_t rest = dlen - skip;
            uint32_t take = rest < rx_free(c) ? rest : rx_free(c);
            for (uint32_t i = 0; i < take; ++i) {
                c->rx[(c->rx_head + c->rx_len + i) % TCP_RX_BUF] = data[skip + i];
            }
            c->rx_len += take;
            c->rcv_nxt += take;
            if (take < rest) {
                flags &= (uint8_t)~F_FIN;
            }
        } else {
            flags &= (uint8_t)~F_FIN; /* out of order: dropped; the duplicate ACK asks again */
        }
        need_ack = true;
    }
    if ((flags & F_FIN) && seq + dlen == c->rcv_nxt) {
        ++c->rcv_nxt;
        c->fin_received = true;
        need_ack = true;
        if (c->state == TCP_ESTABLISHED) {
            c->state = TCP_CLOSE_WAIT;
        } else if (c->state == TCP_FIN_WAIT_1) {
            c->state = TCP_CLOSING;
        } else if (c->state == TCP_FIN_WAIT_2) {
            c->state = TCP_DONE; /* no TIME-WAIT: the next connection uses another port */
        }
    }
    if (need_ack) {
        tcp_ack_now(c);
    }
    tcp_output(c);
}

static void tcp_timers(void) {
    uint64_t t = now();
    for (int i = 0; i < PSRE_TCP_MAX; ++i) {
        tcp_conn_t *c = &tcp[i];
        if (c->state == TCP_CLOSED || c->state == TCP_DONE || !c->rto_at || t < c->rto_at) {
            continue;
        }
        if (++c->retries > TCP_MAX_RETRIES) {
            c->timed_out = true;
            tcp_fail(c,
                     c->state == TCP_SYN_SENT ? "no answer from the server" : "the server stopped answering");
            continue;
        }
        c->rto = c->rto * 2u > 6000u ? 6000u : c->rto * 2u;
        c->rto_at = t + c->rto;
        if (c->state == TCP_SYN_SENT) {
            (void)tcp_segment(c, F_SYN, c->iss, 0, 0);
            continue;
        }
        /* go back to the oldest unacknowledged byte and send again */
        bool fin_was_sent = c->fin_sent && c->snd_nxt - c->snd_una == c->tx_len + 1u;
        c->snd_nxt = c->snd_una;
        if (fin_was_sent) {
            c->fin_sent = false;
            if (c->state == TCP_FIN_WAIT_1) {
                c->state = TCP_ESTABLISHED;
            } else if (c->state == TCP_LAST_ACK) {
                c->state = TCP_CLOSE_WAIT;
            } else if (c->state == TCP_CLOSING) {
                c->state = TCP_CLOSE_WAIT; /* FIN received, ours to send again */
            }
        }
        uint32_t saved_wnd = c->snd_wnd;
        if (!c->snd_wnd) {
            c->snd_wnd = 1; /* window probe */
        }
        tcp_output(c);
        c->snd_wnd = saved_wnd;
    }
}

static tcp_conn_t *conn(int h) {
    return (h >= 0 && h < PSRE_TCP_MAX) ? &tcp[h] : 0;
}

int psre_tcp_connect(uint32_t ip, uint16_t port, uint32_t timeout) {
    if (!st.configured) {
        scopy(st.message, sizeof st.message, "no IP address yet: run 'net up'");
        return -1;
    }
    int h = -1;
    for (int i = 0; i < PSRE_TCP_MAX; ++i) {
        if (tcp[i].state == TCP_CLOSED || tcp[i].state == TCP_DONE) {
            h = i;
            break;
        }
    }
    if (h < 0) {
        scopy(st.message, sizeof st.message, "too many connections open");
        return -1;
    }
    tcp_conn_t *c = &tcp[h];
    c->state = TCP_CLOSED;
    c->remote_ip = ip;
    c->remote_port = port;
    c->local_port = (uint16_t)(49152u + random32() % 16000u);
    c->iss = random32();
    c->snd_una = c->iss;
    c->snd_nxt = c->iss + 1u;
    c->rcv_nxt = 0;
    c->snd_wnd = 0;
    c->peer_mss = 536u;
    c->rx_head = c->rx_len = c->tx_len = 0;
    c->fin_wanted = c->fin_sent = c->fin_received = c->reset = c->timed_out = false;
    c->rto = TICKS_PER_SECOND;
    c->retries = 0;
    c->error[0] = 0;
    c->state = TCP_SYN_SENT;
    if (!tcp_segment(c, F_SYN, c->iss, 0, 0)) {
        c->state = TCP_CLOSED;
        return -1; /* st.message says why (no ARP answer, no gateway) */
    }
    c->rto_at = now() + c->rto;
    uint64_t start = now();
    while (now() - start < timeout) {
        psre_net_poll();
        if (c->state == TCP_ESTABLISHED) {
            return h;
        }
        if (c->state == TCP_DONE) {
            scopy(st.message, sizeof st.message, c->error);
            c->state = TCP_CLOSED;
            return -1;
        }
        idle();
    }
    c->state = TCP_CLOSED;
    scopy(st.message, sizeof st.message, "no answer from the server (timed out)");
    return -1;
}

bool psre_tcp_send(int h, const void *data, uint32_t len, uint32_t timeout) {
    tcp_conn_t *c = conn(h);
    if (!c || (c->state != TCP_ESTABLISHED && c->state != TCP_CLOSE_WAIT) || c->fin_wanted) {
        return false;
    }
    const uint8_t *p = (const uint8_t *)data;
    uint64_t start = now();
    while (len) {
        uint32_t room = TCP_TX_BUF - c->tx_len;
        uint32_t n = len < room ? len : room;
        for (uint32_t i = 0; i < n; ++i) {
            c->tx[c->tx_len + i] = p[i];
        }
        c->tx_len += n;
        p += n;
        len -= n;
        tcp_output(c);
        while (len && TCP_TX_BUF - c->tx_len == 0u) { /* wait for acknowledgements */
            if (now() - start >= timeout || c->state == TCP_DONE) {
                return false;
            }
            psre_net_poll();
            idle();
        }
    }
    return true;
}

int32_t psre_tcp_recv(int h, void *buffer, uint32_t cap, uint32_t timeout) {
    tcp_conn_t *c = conn(h);
    if (!c || c->state == TCP_CLOSED) {
        return -1;
    }
    uint64_t start = now();
    for (;;) {
        psre_net_poll();
        if (c->rx_len) {
            uint32_t n = c->rx_len < cap ? c->rx_len : cap;
            uint8_t *d = (uint8_t *)buffer;
            for (uint32_t i = 0; i < n; ++i) {
                d[i] = c->rx[(c->rx_head + i) % TCP_RX_BUF];
            }
            c->rx_head = (c->rx_head + n) % TCP_RX_BUF;
            c->rx_len -= n;
            /* the window opened again after being small: tell the server */
            if (c->advertised < 2u * TCP_MSS && rx_free(c) >= TCP_RX_BUF / 2u && c->state != TCP_DONE) {
                tcp_ack_now(c);
            }
            return (int32_t)n;
        }
        if (c->fin_received) {
            return 0;
        }
        if (c->state == TCP_DONE) {
            return c->reset || c->timed_out ? -1 : 0;
        }
        if (now() - start >= timeout) {
            return -2;
        }
        idle();
    }
}

const char *psre_tcp_error(int h) {
    tcp_conn_t *c = conn(h);
    return c && c->error[0] ? c->error : "";
}

void psre_tcp_close(int h) {
    tcp_conn_t *c = conn(h);
    if (!c || c->state == TCP_CLOSED) {
        return;
    }
    if (c->state == TCP_ESTABLISHED || c->state == TCP_CLOSE_WAIT) {
        c->fin_wanted = true;
        tcp_output(c);
        uint64_t start = now();
        while (now() - start < 2u * TICKS_PER_SECOND && c->state != TCP_DONE && c->state != TCP_FIN_WAIT_2) {
            psre_net_poll();
            idle();
        }
    }
    if (c->state != TCP_DONE && c->state != TCP_FIN_WAIT_2) {
        (void)tcp_segment(c, F_RST | F_ACK, c->snd_nxt, 0, 0); /* did not close in time: reset */
    }
    c->state = TCP_CLOSED;
}
