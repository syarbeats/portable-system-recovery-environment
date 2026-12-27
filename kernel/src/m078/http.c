/*
 * M078 - HTTP/1.0 client over the TCP client in net.c: GET, follows up to 5 redirects (http:// only),
 * Content-Length or read-until-close bodies, and chunked bodies (some servers send them even to 1.0
 * clients). https:// is refused with a clear message: TLS is not implemented.
 */
#include <psre/m078/net.h>
#include <psre/m003/pit.h>
#include <psre/version.h>

#define TICKS_PER_SECOND 100u
#define HEADER_MAX       8192u

static void scopy(char *d, uint32_t cap, const char *s) {
    uint32_t i = 0;
    while (s && s[i] && i + 1u < cap) {
        d[i] = s[i];
        ++i;
    }
    d[i] = 0;
}

static void sappend(char *d, uint32_t cap, const char *s) {
    uint32_t n = 0;
    while (d[n]) {
        ++n;
    }
    scopy(d + n, cap > n ? cap - n : 0u, s);
}

static uint32_t slen(const char *s) {
    uint32_t n = 0;
    while (s[n]) {
        ++n;
    }
    return n;
}

static char lower(char c) {
    return (c >= 'A' && c <= 'Z') ? (char)(c + 32) : c;
}

static bool prefix_ci(const char *s, const char *p) {
    while (*p) {
        if (lower(*s++) != lower(*p++)) {
            return false;
        }
    }
    return true;
}

typedef struct {
    char host[128];
    uint16_t port;
    char path[256];
} url_t;

/* "http://host[:port][/path]" or "host/path" */
static bool parse_url(const char *u, url_t *out, char *error, uint32_t cap) {
    if (prefix_ci(u, "https://")) {
        scopy(error, cap, "HTTPS is not supported yet (PSRE has no TLS); try the http:// address");
        return false;
    }
    if (prefix_ci(u, "http://")) {
        u += 7;
    } else {
        for (const char *p = u; *p && *p != '/'; ++p) {
            if (p[0] == ':' && p[1] == '/' && p[2] == '/') {
                scopy(error, cap, "only http:// addresses are supported");
                return false;
            }
        }
    }
    uint32_t n = 0;
    while (*u && *u != '/' && *u != ':' && *u != '?' && *u != '#') {
        if (n + 1u >= sizeof out->host) {
            scopy(error, cap, "host name too long");
            return false;
        }
        out->host[n++] = *u++;
    }
    out->host[n] = 0;
    if (!n) {
        scopy(error, cap, "no host name in the address");
        return false;
    }
    out->port = 80;
    if (*u == ':') {
        ++u;
        uint32_t port = 0;
        int digits = 0;
        while (*u >= '0' && *u <= '9') {
            port = port * 10u + (uint32_t)(*u++ - '0');
            ++digits;
        }
        if (!digits || !port || port > 65535u) {
            scopy(error, cap, "bad port number");
            return false;
        }
        out->port = (uint16_t)port;
    }
    out->path[0] = '/';
    out->path[1] = 0;
    if (*u == '/' || *u == '?') {
        uint32_t p = 0;
        if (*u == '?') {
            out->path[p++] = '/';
        }
        while (*u && *u != '#' && p + 1u < sizeof out->path) {
            char c = *u++;
            if (c == ' ') { /* a space in a typed address */
                if (p + 3u >= sizeof out->path) {
                    break;
                }
                out->path[p++] = '%';
                out->path[p++] = '2';
                c = '0';
            }
            out->path[p++] = c;
        }
        out->path[p] = 0;
    }
    return true;
}

typedef struct {
    psre_http_sink_t sink;
    void *ctx;
    bool chunked;
    int chunk_state; /* 0 size line, 1 data, 2 CRLF after data, 3 trailers/done */
    uint64_t chunk_left;
    bool chunk_ext; /* after the size: ";extension" up to the end of the line */
    uint64_t received;
    bool stopped;
} body_t;

static bool deliver(body_t *b, const uint8_t *d, uint32_t n) {
    if (!n || b->stopped) {
        return !b->stopped;
    }
    b->received += n;
    if (b->sink && !b->sink(b->ctx, d, n)) {
        b->stopped = true;
        return false;
    }
    return true;
}

static int hex_value(char c) {
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    c = lower(c);
    return (c >= 'a' && c <= 'f') ? c - 'a' + 10 : -1;
}

/* body bytes as they arrive; decodes chunked transfer coding */
static bool body_bytes(body_t *b, const uint8_t *d, uint32_t n) {
    if (!b->chunked) {
        return deliver(b, d, n);
    }
    uint32_t i = 0;
    while (i < n && b->chunk_state != 3) {
        if (b->chunk_state == 0) { /* hex size, maybe ";ext", then CRLF */
            char c = (char)d[i++];
            int v = hex_value(c);
            if (c == '\n') {
                b->chunk_state = b->chunk_left ? 1 : 3;
                b->chunk_ext = false;
            } else if (v >= 0 && !b->chunk_ext && b->chunk_left < (1ull << 56)) {
                b->chunk_left = b->chunk_left * 16u + (uint64_t)v;
            } else if (c != '\r') {
                b->chunk_ext = true;
            }
        } else if (b->chunk_state == 1) {
            uint32_t take = n - i;
            if (take > b->chunk_left) {
                take = (uint32_t)b->chunk_left;
            }
            if (!deliver(b, d + i, take)) {
                return false;
            }
            i += take;
            b->chunk_left -= take;
            if (!b->chunk_left) {
                b->chunk_state = 2;
            }
        } else { /* CRLF after the data */
            if (d[i++] == '\n') {
                b->chunk_state = 0;
                b->chunk_left = 0;
            }
        }
    }
    return true;
}

static uint8_t header[HEADER_MAX];
static uint8_t buf[4096];

/* one request; *location gets a redirect target */
static bool get_once(const url_t *u, body_t *body, uint32_t timeout, psre_http_result_t *r, char *location,
                     uint32_t location_cap) {
    location[0] = 0;
    uint32_t ip;
    if (!psre_net_resolve(u->host, &ip, 8u * TICKS_PER_SECOND)) {
        scopy(r->error, sizeof r->error, "cannot find ");
        sappend(r->error, sizeof r->error, u->host);
        sappend(r->error, sizeof r->error, ": ");
        sappend(r->error, sizeof r->error, psre_net_get_status()->message);
        return false;
    }
    int h = psre_tcp_connect(ip, u->port, 10u * TICKS_PER_SECOND);
    if (h < 0) {
        scopy(r->error, sizeof r->error, "cannot connect: ");
        sappend(r->error, sizeof r->error, psre_net_get_status()->message);
        return false;
    }
    char req[640];
    scopy(req, sizeof req, "GET ");
    sappend(req, sizeof req, u->path);
    sappend(req, sizeof req, " HTTP/1.0\r\nHost: ");
    sappend(req, sizeof req, u->host);
    if (u->port != 80u) {
        char p[8];
        uint32_t v = u->port, n = 0;
        char t[6];
        do {
            t[n++] = (char)('0' + v % 10u);
            v /= 10u;
        } while (v);
        p[0] = ':';
        for (uint32_t i = 0; i < n; ++i) {
            p[1 + i] = t[n - 1u - i];
        }
        p[1 + n] = 0;
        sappend(req, sizeof req, p);
    }
    sappend(req, sizeof req,
            "\r\nUser-Agent: PSRE/" PSRE_VERSION_STRING "\r\nAccept: */*\r\nConnection: close\r\n\r\n");
    if (!psre_tcp_send(h, req, slen(req), 10u * TICKS_PER_SECOND)) {
        scopy(r->error, sizeof r->error, "sending the request failed");
        psre_tcp_close(h);
        return false;
    }
    /* headers */
    uint32_t hl = 0;
    uint32_t body_start = 0;
    uint64_t t0 = psre_pit_ticks();
    while (!body_start) {
        int32_t n = psre_tcp_recv(h, buf, sizeof buf, 10u * TICKS_PER_SECOND);
        if (n <= 0) {
            scopy(r->error, sizeof r->error,
                  n == -2  ? "the server did not answer in time"
                  : n == 0 ? "the server closed the connection without an answer"
                           : psre_tcp_error(h));
            psre_tcp_close(h);
            return false;
        }
        for (int32_t i = 0; i < n; ++i) {
            if (hl >= HEADER_MAX) {
                scopy(r->error, sizeof r->error, "the answer's headers are too long");
                psre_tcp_close(h);
                return false;
            }
            header[hl++] = buf[i];
            if (hl >= 4u && header[hl - 4] == '\r' && header[hl - 3] == '\n' && header[hl - 2] == '\r' &&
                header[hl - 1] == '\n') {
                body_start = hl;
                /* the rest of this read is body */
                header[hl - 2] = 0;
                uint32_t rest = (uint32_t)(n - i - 1);
                if (rest) {
                    for (uint32_t k = 0; k < rest; ++k) {
                        buf[k] = buf[i + 1 + k];
                    }
                }
                n = (int32_t)rest;
                break;
            }
        }
        if (body_start) {
            /* parse status and headers */
            const char *hp = (const char *)header;
            if (!prefix_ci(hp, "HTTP/")) {
                scopy(r->error, sizeof r->error, "the answer is not HTTP");
                psre_tcp_close(h);
                return false;
            }
            while (*hp && *hp != ' ') {
                ++hp;
            }
            r->status = 0;
            while (*hp == ' ') {
                ++hp;
            }
            while (*hp >= '0' && *hp <= '9') {
                r->status = r->status * 10 + (*hp++ - '0');
            }
            r->length = 0;
            r->content_type[0] = 0;
            body->chunked = false;
            for (const char *line = (const char *)header; *line;) {
                const char *end = line;
                while (*end && *end != '\r') {
                    ++end;
                }
                if (prefix_ci(line, "Content-Length:")) {
                    const char *v = line + 15;
                    while (*v == ' ') {
                        ++v;
                    }
                    while (*v >= '0' && *v <= '9') {
                        r->length = r->length * 10u + (uint64_t)(*v++ - '0');
                    }
                } else if (prefix_ci(line, "Content-Type:")) {
                    const char *v = line + 13;
                    while (*v == ' ') {
                        ++v;
                    }
                    uint32_t k = 0;
                    while (v < end && k + 1u < sizeof r->content_type) {
                        r->content_type[k++] = *v++;
                    }
                    r->content_type[k] = 0;
                } else if (prefix_ci(line, "Transfer-Encoding:")) {
                    for (const char *v = line; v < end; ++v) {
                        if (prefix_ci(v, "chunked")) {
                            body->chunked = true;
                        }
                    }
                } else if (prefix_ci(line, "Location:")) {
                    const char *v = line + 9;
                    while (*v == ' ') {
                        ++v;
                    }
                    uint32_t k = 0;
                    while (v < end && k + 1u < location_cap) {
                        location[k++] = *v++;
                    }
                    location[k] = 0;
                }
                line = *end ? end + 2 : end;
            }
            if (r->status >= 300 && r->status < 400 && location[0]) {
                psre_tcp_close(h);
                return true; /* the caller follows it */
            }
            location[0] = 0;
            if (n > 0 && !body_bytes(body, buf, (uint32_t)n)) {
                psre_tcp_close(h);
                return true;
            }
        }
        if (psre_pit_ticks() - t0 > timeout) {
            scopy(r->error, sizeof r->error, "timed out");
            psre_tcp_close(h);
            return false;
        }
    }
    /* body */
    bool ok = true;
    while (!body->stopped) {
        if (!body->chunked && r->length && body->received >= r->length) {
            break;
        }
        if (body->chunked && body->chunk_state == 3) {
            break;
        }
        if (psre_pit_ticks() - t0 > timeout) {
            scopy(r->error, sizeof r->error, "the download took too long and was stopped");
            ok = false;
            break;
        }
        int32_t n = psre_tcp_recv(h, buf, sizeof buf, 15u * TICKS_PER_SECOND);
        if (n == 0) {
            if (r->length && body->received < r->length) {
                scopy(r->error, sizeof r->error, "the connection closed before the whole file arrived");
                ok = false;
            }
            break;
        }
        if (n < 0) {
            scopy(r->error, sizeof r->error, n == -2 ? "the server stopped sending" : psre_tcp_error(h));
            ok = false;
            break;
        }
        uint32_t take = (uint32_t)n;
        if (!body->chunked && r->length && body->received + take > r->length) {
            take = (uint32_t)(r->length - body->received);
        }
        (void)body_bytes(body, buf, take);
    }
    psre_tcp_close(h);
    r->received = body->received;
    if (body->stopped && !r->error[0]) {
        scopy(r->error, sizeof r->error, "stopped (saving failed)");
        ok = false;
    }
    return ok;
}

bool psre_http_get(const char *url, psre_http_sink_t sink, void *ctx, uint32_t timeout,
                   psre_http_result_t *r) {
    for (uint32_t i = 0; i < sizeof *r; ++i) {
        ((uint8_t *)r)[i] = 0;
    }
    char current[256];
    scopy(current, sizeof current, url);
    for (uint32_t hop = 0; hop <= 5u; ++hop) {
        url_t u;
        if (!parse_url(current, &u, r->error, sizeof r->error)) {
            if (hop) {
                char e[128];
                scopy(e, sizeof e, r->error);
                scopy(r->error, sizeof r->error, "redirected to ");
                sappend(r->error, sizeof r->error, current);
                sappend(r->error, sizeof r->error, " - ");
                sappend(r->error, sizeof r->error, e);
            }
            return false;
        }
        scopy(r->final_url, sizeof r->final_url, current);
        body_t body = {sink, ctx, false, 0, 0, false, 0, false};
        char location[256];
        if (!get_once(&u, &body, timeout, r, location, sizeof location)) {
            r->received = body.received;
            return false;
        }
        if (!location[0]) {
            r->received = body.received;
            return r->status >= 200 && r->status < 300;
        }
        ++r->redirects;
        if (location[0] == '/') { /* same server */
            char next[256] = "http://";
            sappend(next, sizeof next, u.host);
            if (u.port != 80u) {
                char p[8] = ":";
                uint32_t v = u.port, n = 0;
                char t[6];
                do {
                    t[n++] = (char)('0' + v % 10u);
                    v /= 10u;
                } while (v);
                for (uint32_t i = 0; i < n; ++i) {
                    p[1 + i] = t[n - 1u - i];
                }
                p[1 + n] = 0;
                sappend(next, sizeof next, p);
            }
            sappend(next, sizeof next, location);
            scopy(current, sizeof current, next);
        } else {
            scopy(current, sizeof current, location);
        }
    }
    scopy(r->error, sizeof r->error, "too many redirects");
    return false;
}
