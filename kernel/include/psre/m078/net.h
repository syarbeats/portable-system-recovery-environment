#ifndef PSRE_M078_NET_H
#define PSRE_M078_NET_H
/*
 * M078 - small IPv4 network stack for PSRE: Ethernet, ARP, IPv4, ICMP echo (ping), UDP, a DHCP client,
 * a DNS resolver, TCP (client connections only) and HTTP/1.0 downloads.
 *
 * Polled and single-threaded like the rest of PSRE: psre_net_poll() takes frames from the network card
 * (M077) and runs the timers; the blocking calls below (DHCP, ping, DNS, TCP, HTTP) poll while they wait
 * and give up after a timeout. Nothing listens: PSRE answers ARP (needed to be reachable at all) and
 * resets unknown TCP segments, but it runs no server and does not answer pings. Networking is off until
 * "net up" (or the Network window) starts it.
 *
 * Not (yet) supported: HTTPS/TLS, IPv6, IP fragments, Wi-Fi.
 */
#include <stdbool.h>
#include <stdint.h>

/* the card the stack talks to (M077 in the kernel, a model in tests) */
typedef struct {
    bool (*send)(const void *frame, uint32_t length);
    uint32_t (*receive)(void *buffer, uint32_t capacity);
    bool (*link_up)(void);
    uint8_t mac[6];
} psre_net_if_t;

typedef struct {
    bool attached;   /* a network card is there */
    bool up;         /* "net up" was given */
    bool configured; /* has an IP address */
    bool dhcp;       /* the address came from DHCP */
    uint8_t mac[6];
    uint32_t ip, mask, gateway, dns[2], dhcp_server; /* host byte order: 0x0A000002 = 10.0.0.2 */
    uint32_t lease_seconds;
    uint64_t lease_start_ticks;
    uint64_t rx_frames, tx_frames, rx_bytes, tx_bytes;
    uint32_t rx_dropped, arp_replies_sent, dhcp_renewals, tcp_resets_sent;
    char message[128];
} psre_net_status_t;

/* HTTP download result */
typedef struct {
    int status;        /* 200, 404, ...; 0 if no answer */
    uint64_t length;   /* Content-Length, or 0 if not given */
    uint64_t received; /* body bytes */
    uint32_t redirects;
    char content_type[64];
    char final_url[256];
    char error[128];
} psre_http_result_t;

/* body data as it arrives; return false to stop */
typedef bool (*psre_http_sink_t)(void *ctx, const uint8_t *data, uint32_t length);

void psre_net_attach(const psre_net_if_t *nif);
void psre_net_set_wait_hook(void (*hook)(void)); /* called while waiting (kernel: hlt + redraw) */
bool psre_net_up(void);                          /* starts the stack (does not configure) */
void psre_net_down(void);
void psre_net_poll(void);
void psre_net_sleep(uint32_t ticks); /* waits, keeping the stack polled */
const psre_net_status_t *psre_net_get_status(void);

bool psre_net_dhcp(uint32_t timeout_ticks);
void psre_net_set_static(uint32_t ip, uint32_t mask, uint32_t gateway, uint32_t dns);

bool psre_net_ping(uint32_t ip, uint16_t sequence, uint32_t timeout_ticks, uint32_t *rtt_ticks, uint8_t *ttl);
bool psre_net_resolve(const char *name, uint32_t *ip, uint32_t timeout_ticks);

/* TCP (client). Handles are small integers; at most PSRE_TCP_MAX connections at a time. */
#define PSRE_TCP_MAX 2
int psre_tcp_connect(uint32_t ip, uint16_t port, uint32_t timeout_ticks);
bool psre_tcp_send(int handle, const void *data, uint32_t length, uint32_t timeout_ticks);
/* >0 bytes read, 0 = the other side closed (all data read), -1 = error/reset, -2 = timeout */
int32_t psre_tcp_recv(int handle, void *buffer, uint32_t capacity, uint32_t timeout_ticks);
void psre_tcp_close(int handle);
const char *psre_tcp_error(int handle);

bool psre_http_get(const char *url, psre_http_sink_t sink, void *ctx, uint32_t timeout_ticks,
                   psre_http_result_t *result);

/* helpers */
bool psre_net_parse_ip(const char *text, uint32_t *ip);
void psre_net_format_ip(uint32_t ip, char out[16]);

/* terminal: net, ping, nslookup, http, wget */
bool psre_net_command(const char *cmd, const char *args);
#endif
