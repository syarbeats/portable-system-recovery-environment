/*
 * M078 network stack on a simulated network. The "network" is a C model of:
 *   a router 10.0.0.1 (ARP, DHCP server, DNS server, answers pings)
 *   a web server 93.184.216.34 behind it (TCP port 80) whose sender drops, reorders and duplicates
 *   segments on purpose, retransmits after a timeout, and honours PSRE's advertised window
 * PSRE's frames can be dropped too. Time is simulated: every wait advances the clock by one tick.
 */
#include <psre/m078/net.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stddef.h>

static int failures;
#define CHECK(c)                                                                  \
    do {                                                                          \
        if (!(c)) {                                                               \
            fprintf(stderr, "CHECK failed line %d: %s (net: %s)\n", __LINE__, #c, \
                    psre_net_get_status()->message);                              \
            ++failures;                                                           \
        }                                                                         \
    } while (0)

/* ---- kernel stubs ---- */
static uint64_t ticks;

uint64_t psre_pit_ticks(void) {
    return ticks;
}

void serial_write(const char *s) {
    (void)s;
}

void serial_write_char(char c) {
    (void)c;
}

/* ---- the network model ---- */
#define ROUTER   0x0A000001u
#define LEASE_IP 0x0A000032u /* 10.0.0.50 */
#define SERVER   0x5DB8D822u /* 93.184.216.34 */
static const uint8_t router_mac[6] = {0x02, 0, 0, 0, 0, 1};
static const uint8_t psre_mac[6] = {0x52, 0x54, 0, 0x12, 0x34, 0x56};

typedef struct {
    uint8_t data[1600];
    uint32_t len;
    uint64_t due;
} frame_t;

static frame_t queue[4096];
static uint32_t q_head, q_count;
static uint32_t drop_psre_every; /* drop every Nth frame PSRE sends (0 = none) */
static uint32_t psre_sent;
static uint32_t dhcp_requests, dhcp_discovers, dns_queries, pings_seen, arp_requests_seen;
static uint32_t dhcp_last_ciaddr;

static uint16_t g16(const uint8_t *p) {
    return (uint16_t)((p[0] << 8) | p[1]);
}

static uint32_t g32(const uint8_t *p) {
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) | ((uint32_t)p[2] << 8) | p[3];
}

static void p16(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 8);
    p[1] = (uint8_t)v;
}

static void p32(uint8_t *p, uint32_t v) {
    p[0] = (uint8_t)(v >> 24);
    p[1] = (uint8_t)(v >> 16);
    p[2] = (uint8_t)(v >> 8);
    p[3] = (uint8_t)v;
}

static uint16_t csum(uint32_t sum, const uint8_t *p, uint32_t n) {
    for (uint32_t i = 0; i + 1 < n; i += 2) {
        sum += g16(p + i);
    }
    if (n & 1) {
        sum += (uint32_t)p[n - 1] << 8;
    }
    while (sum >> 16) {
        sum = (sum & 0xFFFF) + (sum >> 16);
    }
    return (uint16_t)~sum;
}

static void deliver(const uint8_t *f, uint32_t len, uint32_t delay) {
    if (q_count >= 4096) {
        return;
    }
    frame_t *slot = &queue[(q_head + q_count++) % 4096];
    memcpy(slot->data, f, len);
    slot->len = len;
    slot->due = ticks + delay;
}

/* builds Ethernet + IPv4 from the router side and queues it */
static void send_ip(uint32_t src, uint32_t dst, uint8_t proto, const uint8_t *payload, uint32_t plen,
                    uint8_t ttl, uint32_t delay, bool bcast) {
    uint8_t f[1600];
    memcpy(f, bcast ? (const uint8_t *)"\xff\xff\xff\xff\xff\xff" : psre_mac, 6);
    memcpy(f + 6, router_mac, 6);
    p16(f + 12, 0x0800);
    uint8_t *h = f + 14;
    memset(h, 0, 20);
    h[0] = 0x45;
    p16(h + 2, 20 + plen);
    h[8] = ttl;
    h[9] = proto;
    p32(h + 12, src);
    p32(h + 16, dst);
    p16(h + 10, csum(0, h, 20));
    memcpy(h + 20, payload, plen);
    if (proto == 17 || proto == 6) { /* transport checksum */
        uint8_t *t = h + 20;
        uint32_t off = proto == 17 ? 6 : 16;
        p16(t + off, 0);
        uint32_t ps = (src >> 16) + (src & 0xFFFF) + (dst >> 16) + (dst & 0xFFFF) + proto + plen;
        p16(t + off, csum(ps, t, plen));
    }
    deliver(f, 34 + plen, delay);
}

/* ---- DHCP / DNS / ICMP in the router ---- */
static void dhcp_reply(const uint8_t *req, uint8_t type) {
    uint8_t d[300];
    memset(d, 0, sizeof d);
    d[0] = 2;
    d[1] = 1;
    d[2] = 6;
    memcpy(d + 4, req + 4, 4);
    p32(d + 16, LEASE_IP);
    memcpy(d + 28, req + 28, 6);
    p32(d + 236, 0x63825363u);
    uint32_t o = 240;
    d[o++] = 53, d[o++] = 1, d[o++] = type;
    d[o++] = 1, d[o++] = 4, p32(d + o, 0xFFFFFF00u), o += 4;
    d[o++] = 3, d[o++] = 4, p32(d + o, ROUTER), o += 4;
    d[o++] = 6, d[o++] = 8, p32(d + o, ROUTER), p32(d + o + 4, 0x08080808u), o += 8;
    d[o++] = 51, d[o++] = 4, p32(d + o, 120), o += 4; /* 2-minute lease: renewal is tested */
    d[o++] = 54, d[o++] = 4, p32(d + o, ROUTER), o += 4;
    d[o++] = 255;
    uint8_t u[8 + 300];
    p16(u, 67);
    p16(u + 2, 68);
    p16(u + 4, 8 + o);
    memcpy(u + 8, d, o);
    send_ip(ROUTER, 0xFFFFFFFFu, 17, u, 8 + o, 64, 2, true);
}

static void handle_dhcp(const uint8_t *d, uint32_t len) {
    uint8_t type = 0;
    for (uint32_t o = 240; o + 2 < len && d[o] != 255;) {
        if (d[o] == 53) {
            type = d[o + 2];
        }
        o += 2 + d[o + 1];
    }
    if (type == 1) {
        ++dhcp_discovers;
        dhcp_reply(d, 2);
    } else if (type == 3) {
        ++dhcp_requests;
        dhcp_last_ciaddr = g32(d + 12);
        dhcp_reply(d, 5);
    }
}

static void handle_dns(uint32_t src_port, const uint8_t *m, uint32_t len) {
    ++dns_queries;
    char name[256];
    uint32_t o = 12, n = 0;
    while (m[o] && o < len) {
        uint32_t l = m[o];
        if (n) {
            name[n++] = '.';
        }
        memcpy(name + n, m + o + 1, l);
        n += l;
        o += 1 + l;
    }
    name[n] = 0;
    uint32_t qend = o + 5;
    uint8_t r[512];
    memcpy(r, m, qend);
    r[2] = 0x81;
    r[3] = 0x80;
    uint32_t rl = qend;
    if (strcmp(name, "missing.test") == 0) {
        r[3] = 0x83; /* NXDOMAIN */
        p16(r + 6, 0);
    } else if (strcmp(name, "slow.test") == 0) {
        return; /* never answers */
    } else {
        /* example.test: CNAME web.cdn.test, then A for it */
        p16(r + 6, 2);
        uint8_t target[] = "\x03"
                           "web"
                           "\x03"
                           "cdn"
                           "\x04"
                           "test";
        uint32_t tl = sizeof target; /* includes the final 0 */
        r[rl++] = 0xC0, r[rl++] = 12;
        p16(r + rl, 5), p16(r + rl + 2, 1), p32(r + rl + 4, 60), p16(r + rl + 8, tl);
        rl += 10;
        uint32_t target_off = rl;
        memcpy(r + rl, target, tl);
        rl += tl;
        r[rl++] = (uint8_t)(0xC0 | (target_off >> 8)), r[rl++] = (uint8_t)target_off;
        p16(r + rl, 1), p16(r + rl + 2, 1), p32(r + rl + 4, 60), p16(r + rl + 8, 4);
        rl += 10;
        p32(r + rl, SERVER);
        rl += 4;
    }
    uint8_t u[8 + 512];
    p16(u, 53);
    p16(u + 2, src_port);
    p16(u + 4, 8 + rl);
    memcpy(u + 8, r, rl);
    send_ip(ROUTER, LEASE_IP, 17, u, 8 + rl, 64, 3, false);
}

/* ---- the web server's TCP ---- */
typedef struct {
    bool open;
    uint16_t port, client_port;
    uint32_t iss, rcv_nxt, snd_base, snd_next, client_wnd;
    char request[2048];
    uint32_t req_len;
    bool responding, fin_sent, fin_acked, closed_by_client, got_rst;
    uint8_t response[600000];
    uint32_t resp_len;
    uint64_t last_progress;
    uint32_t segs_sent, drops, dup_acks;
    uint32_t last_ack;
    int mode; /* 0 normal, 1 refuse (RST), 2 silent, 3 reset in the middle */
    uint32_t syn_seen;
} server_t;

static server_t srv;
static uint32_t body_len_wanted = 300000;
static bool chunked_response;

static uint8_t body_byte(uint32_t i) {
    return (uint8_t)((i * 2654435761u) >> 13);
}

static void tcp_out(uint32_t seq, uint8_t flags, const uint8_t *data, uint32_t dlen, uint32_t delay) {
    uint8_t t[1600];
    uint32_t hl = (flags & 0x02) ? 24 : 20;
    memset(t, 0, hl);
    p16(t, srv.port);
    p16(t + 2, srv.client_port);
    p32(t + 4, seq);
    p32(t + 8, srv.rcv_nxt);
    t[12] = (uint8_t)((hl / 4) << 4);
    t[13] = flags;
    p16(t + 14, 8192);
    if (flags & 0x02) {
        t[20] = 2, t[21] = 4, p16(t + 22, 1000); /* MSS 1000 */
    }
    if (dlen) {
        memcpy(t + hl, data, dlen);
    }
    send_ip(SERVER, LEASE_IP, 6, t, hl + dlen, 55, delay, false);
}

static void build_response(void) {
    const char *path = strchr(srv.request, ' ') + 1;
    char head[512];
    uint32_t n;
    if (strncmp(path, "/moved ", 7) == 0) {
        n = (uint32_t)sprintf(head, "HTTP/1.0 301 Moved\r\nLocation: /file\r\nContent-Length: 0\r\n\r\n");
        memcpy(srv.response, head, n);
        srv.resp_len = n;
        return;
    }
    if (strncmp(path, "/secure ", 8) == 0) {
        n = (uint32_t)sprintf(head, "HTTP/1.0 302 Found\r\nLocation: https://example.test/\r\n\r\n");
        memcpy(srv.response, head, n);
        srv.resp_len = n;
        return;
    }
    if (strncmp(path, "/missing ", 9) == 0) {
        n = (uint32_t)sprintf(
            head, "HTTP/1.0 404 Not Found\r\nContent-Type: text/html\r\nContent-Length: 9\r\n\r\nnot here\n");
        memcpy(srv.response, head, n);
        srv.resp_len = n;
        return;
    }
    if (chunked_response) {
        n = (uint32_t)sprintf(head, "HTTP/1.1 200 OK\r\nTransfer-Encoding: chunked\r\nContent-Type: "
                                    "application/octet-stream\r\n\r\n");
        memcpy(srv.response, head, n);
        uint32_t o = n, i = 0, sz = 1;
        while (i < body_len_wanted) {
            uint32_t c = sz < body_len_wanted - i ? sz : body_len_wanted - i;
            o += (uint32_t)sprintf((char *)srv.response + o, "%x;ext=1\r\n", c);
            for (uint32_t k = 0; k < c; ++k) {
                srv.response[o++] = body_byte(i + k);
            }
            srv.response[o++] = '\r', srv.response[o++] = '\n';
            i += c;
            sz = sz * 3 + 7;
        }
        o += (uint32_t)sprintf((char *)srv.response + o, "0\r\nX-Trailer: 1\r\n\r\n");
        srv.resp_len = o;
        return;
    }
    n = (uint32_t)sprintf(
        head, "HTTP/1.0 200 OK\r\nContent-Type: application/octet-stream\r\nContent-Length: %u\r\n\r\n",
        body_len_wanted);
    memcpy(srv.response, head, n);
    for (uint32_t i = 0; i < body_len_wanted; ++i) {
        srv.response[n + i] = body_byte(i);
    }
    srv.resp_len = n + body_len_wanted;
}

/* sends what the window allows; drops every 7th new segment and reorders some on purpose */
static void server_push(bool retransmit) {
    if (!srv.responding) {
        return;
    }
    if (retransmit) {
        srv.snd_next = srv.snd_base;
    }
    uint32_t sent_now = 0;
    while (srv.snd_next - srv.iss - 1 < srv.resp_len && srv.snd_next - srv.snd_base < srv.client_wnd &&
           sent_now < 16) {
        uint32_t off = srv.snd_next - srv.iss - 1;
        uint32_t n = srv.resp_len - off < 1000 ? srv.resp_len - off : 1000;
        if (n > srv.client_wnd - (srv.snd_next - srv.snd_base)) {
            n = srv.client_wnd - (srv.snd_next - srv.snd_base);
        }
        if (srv.mode == 3 && off > 50000) { /* the server crashes */
            tcp_out(srv.snd_next, 0x04, 0, 0, 1);
            srv.responding = false;
            srv.open = false;
            return;
        }
        ++srv.segs_sent;
        bool drop = !retransmit && srv.segs_sent % 7 == 0;
        uint32_t delay = 1 + (srv.segs_sent % 5 == 0 ? 2 : 0); /* some arrive late: reordered */
        if (!drop) {
            tcp_out(srv.snd_next, 0x18, srv.response + off, n, delay);
            if (srv.segs_sent % 11 == 0) {
                tcp_out(srv.snd_next, 0x18, srv.response + off, n, delay + 1); /* duplicate */
            }
        } else {
            ++srv.drops;
        }
        srv.snd_next += n;
        ++sent_now;
    }
    if (srv.snd_next - srv.iss - 1 >= srv.resp_len && !srv.fin_sent && srv.snd_base == srv.snd_next) {
        tcp_out(srv.snd_next, 0x11, 0, 0, 1);
        srv.fin_sent = true;
    }
}

static void handle_tcp(const uint8_t *t, uint32_t len) {
    uint16_t sport = g16(t), dport = g16(t + 2);
    uint32_t seq = g32(t + 4), ack = g32(t + 8);
    uint8_t flags = t[13];
    uint32_t hl = (uint32_t)(t[12] >> 4) * 4;
    uint32_t dlen = len - hl;
    if (flags & 0x02) { /* SYN */
        ++srv.syn_seen;
        if (srv.syn_seen == 1) {
            return; /* the first SYN is lost */
        }
        memset(&srv, 0, offsetof(server_t, response));
        srv.syn_seen = 2;
        srv.mode = dport == 81 ? 1 : dport == 82 ? 2 : dport == 83 ? 3 : 0;
        if (srv.mode == 1) {
            srv.port = dport;
            srv.client_port = sport;
            srv.rcv_nxt = seq + 1;
            tcp_out(0, 0x14, 0, 0, 1); /* RST+ACK: refused */
            return;
        }
        if (srv.mode == 2) {
            return;
        }
        srv.open = true;
        srv.port = dport;
        srv.client_port = sport;
        srv.iss = 1000000;
        srv.rcv_nxt = seq + 1;
        srv.snd_base = srv.snd_next = srv.iss + 1;
        srv.client_wnd = g16(t + 14);
        srv.last_progress = ticks;
        tcp_out(srv.iss, 0x12, 0, 0, 1);
        return;
    }
    if (!srv.open || sport != srv.client_port) {
        return;
    }
    if (flags & 0x04) {
        srv.got_rst = true;
        srv.open = false;
        return;
    }
    srv.client_wnd = g16(t + 14);
    if (flags & 0x10) {
        if ((int32_t)(ack - srv.snd_base) > 0 && (int32_t)(ack - srv.snd_next) <= 0) {
            srv.snd_base = ack;
            srv.last_progress = ticks;
            srv.dup_acks = 0;
        } else if (ack == srv.snd_base && srv.responding && !dlen) {
            if (++srv.dup_acks == 3) { /* fast retransmit */
                server_push(true);
            }
        }
        if (srv.fin_sent && ack == srv.snd_next + 1) {
            srv.fin_acked = true;
        }
    }
    if (dlen && seq == srv.rcv_nxt && !srv.responding) {
        memcpy(srv.request + srv.req_len, t + hl, dlen);
        srv.req_len += dlen;
        srv.request[srv.req_len] = 0;
        srv.rcv_nxt += dlen;
        tcp_out(srv.snd_next, 0x10, 0, 0, 1);
        if (strstr(srv.request, "\r\n\r\n")) {
            build_response();
            srv.responding = true;
        }
    }
    if (flags & 0x01) {
        srv.closed_by_client = true;
        srv.rcv_nxt = seq + dlen + 1;
        tcp_out(srv.snd_next + (srv.fin_sent ? 1 : 0), 0x10, 0, 0, 1);
    }
    server_push(false);
}

static void server_timer(void) {
    if (srv.open && srv.responding && srv.snd_base != srv.snd_next && ticks - srv.last_progress > 30) {
        srv.last_progress = ticks;
        server_push(true);
    }
    if (srv.open && srv.fin_sent && !srv.fin_acked && ticks - srv.last_progress > 30) {
        srv.last_progress = ticks;
        tcp_out(srv.snd_next, 0x11, 0, 0, 1);
    }
}

/* ---- the NIC as PSRE sees it ---- */
static bool fake_send(const void *frame, uint32_t len) {
    const uint8_t *f = (const uint8_t *)frame;
    (void)len;
    ++psre_sent;
    if (drop_psre_every && psre_sent % drop_psre_every == 0) {
        return true; /* lost on the wire */
    }
    if (g16(f + 12) == 0x0806) {
        const uint8_t *a = f + 14;
        if (g16(a + 6) == 1) {
            ++arp_requests_seen;
            if (g32(a + 24) == ROUTER) {
                uint8_t r[42];
                memcpy(r, psre_mac, 6);
                memcpy(r + 6, router_mac, 6);
                p16(r + 12, 0x0806);
                uint8_t *ra = r + 14;
                p16(ra, 1), p16(ra + 2, 0x0800), ra[4] = 6, ra[5] = 4, p16(ra + 6, 2);
                memcpy(ra + 8, router_mac, 6);
                p32(ra + 14, ROUTER);
                memcpy(ra + 18, psre_mac, 6);
                memcpy(ra + 24, a + 14, 4);
                deliver(r, 42, 1);
            }
        }
        return true;
    }
    if (g16(f + 12) != 0x0800) {
        return true;
    }
    const uint8_t *h = f + 14;
    uint32_t tot = g16(h + 2);
    CHECK(csum(0, h, 20) == 0);
    uint32_t src = g32(h + 12), dst = g32(h + 16);
    const uint8_t *p = h + 20;
    uint32_t plen = tot - 20;
    if (h[9] == 17 || h[9] == 6) { /* PSRE's checksums must be right */
        uint32_t ps = (src >> 16) + (src & 0xFFFF) + (dst >> 16) + (dst & 0xFFFF) + h[9] + plen;
        CHECK(csum(ps, p, plen) == 0);
    }
    if (h[9] == 1 && p[0] == 8) {
        ++pings_seen;
        uint8_t r[1500];
        memcpy(r, p, plen);
        r[0] = 0;
        p16(r + 2, 0);
        p16(r + 2, csum(0, r, plen));
        send_ip(dst, src, 1, r, plen, 57, 4, false); /* 40 ms round trip */
    } else if (h[9] == 17 && g16(p + 2) == 67) {
        handle_dhcp(p + 8, plen - 8);
    } else if (h[9] == 17 && g16(p + 2) == 53 && (dst == ROUTER || dst == 0x08080808u)) {
        handle_dns(g16(p), p + 8, plen - 8);
    } else if (h[9] == 6 && dst == SERVER) {
        handle_tcp(p, plen);
    }
    return true;
}

static uint32_t fake_receive(void *buf, uint32_t cap) {
    if (!q_count || queue[q_head].due > ticks) {
        /* frames are due in order of arrival, except "late" ones: look for any due frame */
        for (uint32_t i = 0; i < q_count; ++i) {
            frame_t *f = &queue[(q_head + i) % 4096];
            if (f->due <= ticks) {
                uint32_t n = f->len < cap ? f->len : cap;
                memcpy(buf, f->data, n);
                /* remove it: move the head frame into its place */
                *f = queue[q_head];
                q_head = (q_head + 1) % 4096;
                --q_count;
                return n;
            }
        }
        return 0;
    }
    frame_t *f = &queue[q_head];
    uint32_t n = f->len < cap ? f->len : cap;
    memcpy(buf, f->data, n);
    q_head = (q_head + 1) % 4096;
    --q_count;
    return n;
}

static bool fake_link(void) {
    return true;
}

static void hook(void) {
    ++ticks;
    server_timer();
}

/* ---- HTTP sink ---- */
static uint32_t got_len, got_bad;

static bool sink(void *ctx, const uint8_t *d, uint32_t n) {
    (void)ctx;
    for (uint32_t i = 0; i < n; ++i) {
        if (d[i] != body_byte(got_len + i)) {
            ++got_bad;
        }
    }
    got_len += n;
    return true;
}

int main(void) {
    psre_net_if_t nif = {fake_send, fake_receive, fake_link, {0}};
    memcpy(nif.mac, psre_mac, 6);
    psre_net_attach(&nif);
    psre_net_set_wait_hook(hook);

    /* not up yet */
    uint32_t ip;
    CHECK(!psre_net_resolve("example.test", &ip, 100));
    CHECK(psre_net_up());

    /* DHCP: offer, request, ack; some of PSRE's frames get lost */
    drop_psre_every = 3;
    CHECK(psre_net_dhcp(30 * 100));
    drop_psre_every = 0;
    const psre_net_status_t *s = psre_net_get_status();
    CHECK(s->configured && s->dhcp && s->ip == LEASE_IP && s->mask == 0xFFFFFF00u && s->gateway == ROUTER);
    CHECK(s->dns[0] == ROUTER && s->dns[1] == 0x08080808u && s->lease_seconds == 120);
    char t[16];
    psre_net_format_ip(s->ip, t);
    CHECK(strcmp(t, "10.0.0.50") == 0);
    CHECK(psre_net_parse_ip("192.168.1.254", &ip) && ip == 0xC0A801FEu);
    CHECK(!psre_net_parse_ip("192.168.1", &ip) && !psre_net_parse_ip("1.2.3.256", &ip) &&
          !psre_net_parse_ip("1.2.3.4x", &ip));

    /* ping through the router (ARP first) */
    uint32_t rtt = 0;
    uint8_t ttl = 0;
    CHECK(psre_net_ping(SERVER, 1, 200, &rtt, &ttl) && ttl == 57 && rtt >= 4 && rtt < 20);
    CHECK(arp_requests_seen >= 1 && pings_seen == 1);
    uint32_t arp_before = arp_requests_seen;
    CHECK(psre_net_ping(SERVER, 2, 200, &rtt, &ttl));
    CHECK(arp_requests_seen == arp_before); /* the router's MAC is remembered */

    /* DNS: CNAME then A; NXDOMAIN; no answer */
    CHECK(psre_net_resolve("example.test", &ip, 500) && ip == SERVER);
    CHECK(!psre_net_resolve("missing.test", &ip, 500) && strstr(s->message, "not found"));
    uint32_t q0 = dns_queries;
    CHECK(!psre_net_resolve("slow.test", &ip, 800) && strstr(s->message, "no answer"));
    CHECK(dns_queries - q0 == 4); /* asked again, also the second DNS server */
    CHECK(!psre_net_resolve("bad..name", &ip, 100));
    CHECK(psre_net_resolve("10.1.2.3", &ip, 1) && ip == 0x0A010203u);

    /* HTTP: 300 KB with loss, reordering, duplicates, and the first SYN lost */
    psre_http_result_t r;
    got_len = got_bad = 0;
    uint64_t t0 = ticks;
    CHECK(psre_http_get("http://example.test/file", sink, 0, 60000, &r));
    CHECK(r.status == 200 && r.length == 300000 && r.received == 300000 && got_len == 300000 && got_bad == 0);
    CHECK(srv.drops > 10 && srv.syn_seen == 2);
    CHECK(strstr(srv.request, "GET /file HTTP/1.0\r\nHost: example.test\r\n") == srv.request);
    printf("300 KB over a lossy link: %llu ticks, %u segments dropped by the server, %u resends\n",
           (unsigned long long)(ticks - t0), srv.drops, srv.segs_sent);
    CHECK(srv.closed_by_client || srv.got_rst || srv.fin_acked);

    /* the same with PSRE's own frames being lost (ACKs, the request) */
    drop_psre_every = 9;
    srv.syn_seen = 1; /* no SYN loss this time */
    got_len = got_bad = 0;
    body_len_wanted = 100000;
    CHECK(psre_http_get("http://example.test:80/file?x=1", sink, 0, 60000, &r));
    CHECK(r.status == 200 && got_len == 100000 && got_bad == 0);
    drop_psre_every = 0;

    /* chunked body, chunk extensions and trailers */
    chunked_response = true;
    srv.syn_seen = 1;
    got_len = got_bad = 0;
    body_len_wanted = 70000;
    CHECK(psre_http_get("example.test/chunked", sink, 0, 60000, &r));
    CHECK(r.status == 200 && got_len == 70000 && got_bad == 0 && r.received == 70000);
    if (got_len != 70000) {
        fprintf(stderr, "chunked: status %d got %u bad %u error '%s'\n", r.status, got_len, got_bad, r.error);
    }
    chunked_response = false;

    /* redirect (relative), 404, https redirect, https URL */
    srv.syn_seen = 1;
    got_len = got_bad = 0;
    body_len_wanted = 5000;
    CHECK(psre_http_get("http://example.test/moved", sink, 0, 60000, &r));
    CHECK(r.status == 200 && r.redirects == 1 && got_len == 5000 &&
          strcmp(r.final_url, "http://example.test/file") == 0);
    srv.syn_seen = 1;
    CHECK(!psre_http_get("http://example.test/missing", 0, 0, 60000, &r) && r.status == 404 &&
          r.received == 9);
    srv.syn_seen = 1;
    CHECK(!psre_http_get("http://example.test/secure", 0, 0, 60000, &r) &&
          strstr(r.error, "HTTPS is not supported"));
    CHECK(!psre_http_get("https://example.test/", 0, 0, 100, &r) && strstr(r.error, "HTTPS"));
    CHECK(!psre_http_get("ftp://example.test/", 0, 0, 100, &r) && strstr(r.error, "only http"));
    CHECK(!psre_http_get("http://example.test:99999/", 0, 0, 100, &r) && strstr(r.error, "port"));

    /* refused, no answer, reset in the middle */
    srv.syn_seen = 1;
    CHECK(!psre_http_get("http://example.test:81/", 0, 0, 60000, &r) && strstr(r.error, "refused"));
    srv.syn_seen = 1;
    uint64_t t1 = ticks;
    CHECK(!psre_http_get("http://example.test:82/", 0, 0, 60000, &r) && strstr(r.error, "connect"));
    CHECK(ticks - t1 <= 1100);
    srv.syn_seen = 1;
    got_len = 0;
    body_len_wanted = 200000;
    CHECK(!psre_http_get("http://example.test:83/file", sink, 0, 60000, &r) && strstr(r.error, "reset"));
    CHECK(got_len < 200000);

    /* a host that is not there (no ARP answer) */
    psre_net_set_static(LEASE_IP, 0xFFFFFF00u, 0x0A000063u, ROUTER); /* gateway .99 does not exist */
    CHECK(!psre_net_ping(SERVER, 9, 100, &rtt, &ttl) && strstr(s->message, "no answer from 10.0.0.99"));
    psre_net_set_static(LEASE_IP, 0xFFFFFF00u, 0, ROUTER);
    CHECK(!psre_net_ping(SERVER, 10, 100, &rtt, &ttl) && strstr(s->message, "no gateway"));

    /* DHCP again, then the lease is renewed at half time (60 s) */
    CHECK(psre_net_dhcp(3000));
    uint32_t req_before = dhcp_requests;
    psre_net_sleep(62 * 100);
    CHECK(dhcp_requests == req_before + 1 && dhcp_last_ciaddr == LEASE_IP && s->dhcp_renewals == 1 &&
          s->configured);

    /* an unexpected TCP segment gets a reset */
    uint32_t resets = s->tcp_resets_sent;
    uint8_t stray[20] = {0};
    p16(stray, 80), p16(stray + 2, 50000), p32(stray + 4, 1234), stray[12] = 0x50, stray[13] = 0x10;
    send_ip(SERVER, LEASE_IP, 6, stray, 20, 50, 0, false);
    psre_net_poll();
    CHECK(s->tcp_resets_sent == resets + 1);

    /* ARP: PSRE answers who-has for its own address */
    uint8_t who[42];
    memset(who, 0xFF, 6);
    memcpy(who + 6, router_mac, 6);
    p16(who + 12, 0x0806);
    uint8_t *wa = who + 14;
    p16(wa, 1), p16(wa + 2, 0x0800), wa[4] = 6, wa[5] = 4, p16(wa + 6, 1);
    memcpy(wa + 8, router_mac, 6), p32(wa + 14, ROUTER), memset(wa + 18, 0, 6), p32(wa + 24, LEASE_IP);
    deliver(who, 42, 0);
    uint32_t replies = s->arp_replies_sent;
    psre_net_poll();
    CHECK(s->arp_replies_sent == replies + 1);

    psre_net_down();
    CHECK(!s->configured && !psre_net_ping(SERVER, 11, 10, &rtt, &ttl));

    printf("M078 network stack: %s\n", failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
