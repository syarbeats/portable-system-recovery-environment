/*
 * M078 - terminal commands for the network:
 *   net [status]            card, link and address
 *   net up                  start networking and get an address by DHCP
 *   net static IP/BITS GATEWAY [DNS]   or   net static IP MASK GATEWAY [DNS]
 *   net down
 *   ping HOST [COUNT]
 *   nslookup NAME
 *   http URL                show the answer (status, type, the first 1 KB)
 *   wget URL [PATH]         save the file onto the USB stick (FAT32)
 */
#include <psre/m078/net.h>
#include <psre/m006/fs.h>
#include <psre/m071/volumes.h>
#include <psre/m076/copy.h>
#include <psre/m077/nic.h>
#include <psre/serial.h>

#define TICKS_PER_SECOND 100u

void psre_net_schedule(void); /* net_boot.c: keeps the stack polled from the event loop */

static bool equal(const char *a, const char *b) {
    while (*a && *a == *b) {
        ++a;
        ++b;
    }
    return *a == *b;
}

static void put_u64(uint64_t v) {
    char b[24];
    int n = 0;
    do {
        b[n++] = (char)('0' + v % 10u);
        v /= 10u;
    } while (v);
    while (n) {
        serial_write_char(b[--n]);
    }
}

static void put_ip(uint32_t ip) {
    char t[16];
    psre_net_format_ip(ip, t);
    serial_write(t);
}

static void put_size(uint64_t bytes) {
    if (bytes < 10240u) {
        put_u64(bytes);
        serial_write(" bytes");
    } else if (bytes < 10u * 1024u * 1024u) {
        put_u64(bytes / 1024u);
        serial_write(" KB");
    } else {
        put_u64(bytes / (1024u * 1024u));
        serial_write(".");
        put_u64((bytes % (1024u * 1024u)) * 10u / (1024u * 1024u));
        serial_write(" MB");
    }
}

/* splits the next word off *p (quotes allowed); returns false if none */
static bool next_word(const char **p, char *out, uint32_t cap) {
    const char *s = *p;
    while (*s == ' ') {
        ++s;
    }
    if (!*s) {
        return false;
    }
    uint32_t n = 0;
    if (*s == '"') {
        ++s;
        while (*s && *s != '"') {
            if (n + 1u < cap) {
                out[n++] = *s;
            }
            ++s;
        }
        if (*s == '"') {
            ++s;
        }
    } else {
        while (*s && *s != ' ') {
            if (n + 1u < cap) {
                out[n++] = *s;
            }
            ++s;
        }
    }
    out[n] = 0;
    *p = s;
    return true;
}

static void print_config(void) {
    const psre_nic_status_t *n = psre_nic_get_status();
    const psre_net_status_t *s = psre_net_get_status();
    psre_nic_report();
    if (!n->present) {
        return;
    }
    serial_write("[M078] Network: ");
    if (!s->up) {
        serial_write("off. Start it with 'net up' (DHCP) or 'net static'.\n");
        return;
    }
    if (!s->configured) {
        serial_write("on, no address");
        if (s->message[0]) {
            serial_write(" (");
            serial_write(s->message);
            serial_write(")");
        }
        serial_write("\n");
        return;
    }
    serial_write("on");
    serial_write(s->dhcp ? " (DHCP)\n" : " (static)\n");
    serial_write("[M078]   address  ");
    put_ip(s->ip);
    serial_write("   mask ");
    put_ip(s->mask);
    serial_write("\n[M078]   gateway  ");
    put_ip(s->gateway);
    serial_write("   DNS ");
    put_ip(s->dns[0]);
    if (s->dns[1]) {
        serial_write(", ");
        put_ip(s->dns[1]);
    }
    if (s->dhcp) {
        serial_write("\n[M078]   lease    ");
        put_u64(s->lease_seconds / 60u);
        serial_write(" min from ");
        put_ip(s->dhcp_server);
    }
    serial_write("\n[M078]   frames   sent ");
    put_u64(s->tx_frames);
    serial_write(", received ");
    put_u64(s->rx_frames);
    serial_write("\n");
}

static bool net_up(void) {
    if (!psre_net_up()) {
        serial_write("[M078] ");
        serial_write(psre_net_get_status()->message);
        serial_write("\n");
        return false;
    }
    psre_net_schedule();
    if (!psre_nic_link_up()) {
        serial_write("[M078] No link yet: is the network cable plugged in? Waiting...\n");
    }
    serial_write("[M078] Asking for an address (DHCP)...\n");
    if (!psre_net_dhcp(15u * TICKS_PER_SECOND)) {
        serial_write("[M078] DHCP failed: ");
        serial_write(psre_net_get_status()->message);
        serial_write(".\n[M078] Set an address by hand: net static 192.168.1.50/24 192.168.1.1 8.8.8.8\n");
        return false;
    }
    print_config();
    return true;
}

static uint32_t prefix_mask(uint32_t bits) {
    return bits == 0u ? 0u : 0xFFFFFFFFu << (32u - bits);
}

static void net_static(const char *args) {
    char a[32], b[32], c[32], d[32];
    const char *p = args;
    bool ha = next_word(&p, a, sizeof a), hb = next_word(&p, b, sizeof b);
    bool hc = next_word(&p, c, sizeof c), hd = next_word(&p, d, sizeof d);
    uint32_t ip = 0, mask = 0, gw = 0, dns = 0;
    bool ok = ha && hb;
    /* "IP/BITS GW [DNS]" */
    char *slash = 0;
    for (char *q = a; *q; ++q) {
        if (*q == '/') {
            slash = q;
        }
    }
    if (ok && slash) {
        *slash = 0;
        uint32_t bits = 0;
        for (const char *q = slash + 1; *q >= '0' && *q <= '9'; ++q) {
            bits = bits * 10u + (uint32_t)(*q - '0');
        }
        ok = psre_net_parse_ip(a, &ip) && bits >= 1u && bits <= 30u && psre_net_parse_ip(b, &gw) &&
             (!hc || psre_net_parse_ip(c, &dns));
        mask = prefix_mask(bits);
    } else if (ok) { /* "IP MASK GW [DNS]" */
        ok = hc && psre_net_parse_ip(a, &ip) && psre_net_parse_ip(b, &mask) && psre_net_parse_ip(c, &gw) &&
             (!hd || psre_net_parse_ip(d, &dns));
    }
    if (!ok) {
        serial_write(
            "Usage: net static IP/BITS GATEWAY [DNS]   e.g. net static 192.168.1.50/24 192.168.1.1 8.8.8.8\n"
            "       net static IP MASK GATEWAY [DNS]\n");
        return;
    }
    if (!psre_net_up()) {
        serial_write("[M078] ");
        serial_write(psre_net_get_status()->message);
        serial_write("\n");
        return;
    }
    psre_net_schedule();
    psre_net_set_static(ip, mask, gw, dns);
    print_config();
}

static void ping(const char *args) {
    char host[128], count_text[16];
    const char *p = args;
    if (!next_word(&p, host, sizeof host)) {
        serial_write("Usage: ping HOST [COUNT]   e.g. ping 8.8.8.8\n");
        return;
    }
    uint32_t count = 4;
    if (next_word(&p, count_text, sizeof count_text)) {
        count = 0;
        for (const char *q = count_text; *q >= '0' && *q <= '9'; ++q) {
            count = count * 10u + (uint32_t)(*q - '0');
        }
        count = count < 1u ? 1u : count > 100u ? 100u : count;
    }
    uint32_t ip;
    if (!psre_net_resolve(host, &ip, 8u * TICKS_PER_SECOND)) {
        serial_write("ping: ");
        serial_write(host);
        serial_write(": ");
        serial_write(psre_net_get_status()->message);
        serial_write("\n");
        return;
    }
    serial_write("Pinging ");
    serial_write(host);
    char ipt[16];
    psre_net_format_ip(ip, ipt);
    if (!equal(ipt, host)) {
        serial_write(" [");
        serial_write(ipt);
        serial_write("]");
    }
    serial_write(":\n");
    uint32_t received = 0, best = 0xFFFFFFFFu, worst = 0, total = 0;
    for (uint32_t i = 0; i < count; ++i) {
        uint32_t rtt = 0;
        uint8_t ttl = 0;
        if (psre_net_ping(ip, (uint16_t)(i + 1u), 2u * TICKS_PER_SECOND, &rtt, &ttl)) {
            uint32_t ms = rtt * 10u;
            serial_write("Reply from ");
            serial_write(ipt);
            serial_write(": time");
            serial_write(ms < 10u ? "<10" : "=");
            if (ms >= 10u) {
                put_u64(ms);
            }
            serial_write(" ms TTL=");
            put_u64(ttl);
            serial_write("\n");
            ++received;
            best = ms < best ? ms : best;
            worst = ms > worst ? ms : worst;
            total += ms;
            if (i + 1u < count && rtt < TICKS_PER_SECOND) {
                psre_net_sleep(TICKS_PER_SECOND - rtt); /* about one ping per second */
            }
        } else {
            serial_write("Request timed out (");
            serial_write(psre_net_get_status()->message);
            serial_write(").\n");
        }
    }
    serial_write("Sent ");
    put_u64(count);
    serial_write(", received ");
    put_u64(received);
    serial_write(" (");
    put_u64((count - received) * 100u / count);
    serial_write("% lost)");
    if (received && worst < 10u) {
        serial_write(", all under 10 ms");
    } else if (received) {
        serial_write(", times ");
        put_u64(best);
        serial_write("/");
        put_u64(total / received);
        serial_write("/");
        put_u64(worst);
        serial_write(" ms (min/avg/max, 10 ms steps)");
    }
    serial_write("\n");
}

static void nslookup(const char *args) {
    char host[128];
    const char *p = args;
    if (!next_word(&p, host, sizeof host)) {
        serial_write("Usage: nslookup NAME   e.g. nslookup example.com\n");
        return;
    }
    const psre_net_status_t *s = psre_net_get_status();
    uint32_t ip;
    if (s->configured && s->dns[0]) {
        serial_write("Server: ");
        put_ip(s->dns[0]);
        serial_write("\n");
    }
    if (!psre_net_resolve(host, &ip, 8u * TICKS_PER_SECOND)) {
        serial_write(host);
        serial_write(": ");
        serial_write(s->message);
        serial_write("\n");
        return;
    }
    serial_write("Name:    ");
    serial_write(host);
    serial_write("\nAddress: ");
    put_ip(ip);
    serial_write("\n");
}

/* ---- http / wget
 * ------------------------------------------------------------------------------------------- */
typedef struct {
    uint32_t shown;
    bool saving;
    uint64_t saved, last_report;
} sink_ctx_t;

static bool show_sink(void *ctx, const uint8_t *d, uint32_t n) {
    sink_ctx_t *c = (sink_ctx_t *)ctx;
    for (uint32_t i = 0; i < n && c->shown < 1024u; ++i, ++c->shown) {
        char ch = (char)d[i];
        if (ch == '\r') {
            continue;
        }
        serial_write_char((ch == '\n' || ch == '\t' || (ch >= 0x20 && ch < 0x7F)) ? ch : '.');
    }
    return true;
}

static bool save_sink(void *ctx, const uint8_t *d, uint32_t n) {
    sink_ctx_t *c = (sink_ctx_t *)ctx;
    if (!psre_copy_save_write(d, n)) {
        return false;
    }
    c->saved += n;
    if (c->saved - c->last_report >= 1024u * 1024u) {
        c->last_report = c->saved;
        serial_write("  ");
        put_size(c->saved);
        serial_write("...\n");
    }
    return true;
}

static void print_result(const psre_http_result_t *r, bool ok) {
    if (r->status) {
        serial_write("HTTP ");
        put_u64((uint64_t)r->status);
        if (r->content_type[0]) {
            serial_write("  ");
            serial_write(r->content_type);
        }
        serial_write("  ");
        put_size(r->received);
        if (r->redirects && ok) {
            serial_write("  (redirected to ");
            serial_write(r->final_url);
            serial_write(")");
        }
        serial_write("\n");
    }
    if (!ok && r->error[0]) {
        serial_write("http: ");
        serial_write(r->error);
        serial_write("\n");
    } else if (!ok && r->status) {
        serial_write("http: the server answered with an error (HTTP ");
        put_u64((uint64_t)r->status);
        serial_write(")\n");
    }
}

static bool require_up(void) {
    const psre_net_status_t *s = psre_net_get_status();
    if (s->configured) {
        return true;
    }
    serial_write(s->up ? "The network has no address yet: run 'net up' again or 'net static'.\n"
                       : "The network is off: run 'net up' first.\n");
    return false;
}

static void http_show(const char *args) {
    char url[256];
    const char *p = args;
    if (!next_word(&p, url, sizeof url)) {
        serial_write("Usage: http URL   e.g. http http://example.com/\n");
        return;
    }
    if (!require_up()) {
        return;
    }
    sink_ctx_t c = {0, false, 0, 0};
    psre_http_result_t r;
    serial_write("Connecting...\n");
    bool ok = psre_http_get(url, show_sink, &c, 120u * TICKS_PER_SECOND, &r);
    if (c.shown) {
        serial_write(c.shown >= 1024u ? "\n[... first 1 KB shown]\n" : "\n");
    }
    print_result(&r, ok);
}

/* opens a USB stick (FAT32) if the open drive is not one */
static bool open_usb_stick(void) {
    char reason[96];
    if (psre_copy_target_ok(reason)) {
        return true;
    }
    psre_fs_volume_info_t v[PSRE_FS_MAX_VOLUMES];
    uint32_t n = psre_fs_scan_volumes(v, PSRE_FS_MAX_VOLUMES);
    for (uint32_t i = 0; i < n; ++i) {
        if (v[i].usb && v[i].fs == PSRE_VOLUME_FAT32 && !psre_fs_claimed_by() && psre_fs_mount_scanned(i) &&
            psre_copy_target_ok(reason)) {
            return true;
        }
    }
    serial_write("wget: ");
    serial_write(reason[0] ? reason : "no USB stick (FAT32) found");
    serial_write(".\nwget saves onto a USB stick formatted FAT32: plug one in.\n");
    return false;
}

static void name_from_url(const char *url, char *out, uint32_t cap) {
    const char *s = url;
    for (const char *p = url; *p; ++p) {
        if (p[0] == '/' && p[1] == '/') {
            s = p + 2;
            ++p;
        }
    }
    const char *last = 0;
    for (const char *p = s; *p && *p != '?' && *p != '#'; ++p) {
        if (*p == '/') {
            last = p + 1;
        }
    }
    uint32_t n = 0;
    if (last) {
        for (const char *p = last; *p && *p != '?' && *p != '#' && n + 1u < cap; ++p) {
            out[n++] = *p;
        }
    }
    out[n] = 0;
    if (!n) {
        const char *def = "index.html";
        for (n = 0; def[n] && n + 1u < cap; ++n) {
            out[n] = def[n];
        }
        out[n] = 0;
    }
}

static void wget(const char *args) {
    char url[256], path[PSRE_COPY_PATH_MAX];
    const char *p = args;
    if (!next_word(&p, url, sizeof url)) {
        serial_write("Usage: wget URL [PATH]   e.g. wget http://example.com/ /example.html\n"
                     "Saves the file onto the USB stick (FAT32).\n");
        return;
    }
    if (!require_up() || !open_usb_stick()) {
        return;
    }
    char name[128];
    name_from_url(url, name, sizeof name);
    if (!next_word(&p, path, sizeof path)) {
        path[0] = '/';
        path[1] = 0;
    }
    uint32_t pl = 0;
    while (path[pl]) {
        ++pl;
    }
    if (path[pl - 1u] == '/') { /* a folder: add the name from the address */
        for (uint32_t i = 0; name[i] && pl + 1u < sizeof path; ++i) {
            path[pl++] = name[i];
        }
        path[pl] = 0;
    } else if (path[0] != '/') {
        for (uint32_t i = pl + 1u; i > 0u; --i) {
            path[i] = path[i - 1u];
        }
        path[0] = '/';
    }
    char saved_as[PSRE_COPY_PATH_MAX];
    if (!psre_copy_save_begin(path, saved_as)) {
        serial_write("wget: ");
        serial_write(psre_copy_get_status()->message);
        serial_write("\n");
        return;
    }
    serial_write("Downloading to ");
    serial_write(saved_as);
    serial_write(" ...\n");
    sink_ctx_t c = {0, true, 0, 0};
    psre_http_result_t r;
    bool ok = psre_http_get(url, save_sink, &c, 600u * TICKS_PER_SECOND, &r);
    bool kept = psre_copy_save_end(ok);
    print_result(&r, ok);
    if (ok && kept) {
        serial_write("Saved ");
        put_size(c.saved);
        serial_write(" as ");
        serial_write(saved_as);
        serial_write(" on the USB stick.\n");
    } else {
        serial_write("Nothing was saved");
        if (ok && !kept) {
            serial_write(": ");
            serial_write(psre_copy_get_status()->message);
        }
        serial_write(".\n");
    }
}

bool psre_net_command(const char *cmd, const char *args) {
    const char *a = args ? args : "";
    if (equal(cmd, "net") || equal(cmd, "ifconfig")) {
        char sub[16];
        const char *p = a;
        if (!next_word(&p, sub, sizeof sub) || equal(sub, "status")) {
            print_config();
        } else if (equal(sub, "up") || equal(sub, "dhcp")) {
            (void)net_up();
        } else if (equal(sub, "down")) {
            psre_net_down();
            serial_write("[M078] Network off.\n");
        } else if (equal(sub, "static")) {
            net_static(p);
        } else {
            serial_write("Usage: net [status|up|down|static IP/BITS GATEWAY [DNS]]\n");
        }
        return true;
    }
    if (equal(cmd, "ping")) {
        if (require_up()) {
            ping(a);
        }
        return true;
    }
    if (equal(cmd, "nslookup")) {
        if (require_up()) {
            nslookup(a);
        }
        return true;
    }
    if (equal(cmd, "http")) {
        http_show(a);
        return true;
    }
    if (equal(cmd, "wget")) {
        wget(a);
        return true;
    }
    return false;
}
