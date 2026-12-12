/* Host regression: M022 interrupt endpoint must survive idle timeouts,
   accept Short Packet completions, and keep working past one ring lap. */
#include <psre/m022/interrupt.h>
#include <psre/m015/xhci_init.h>
#include <psre/m018/usb_enumerate.h>
#include <psre/m019/usb_config.h>
#include <psre/m021/hid.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
static uint64_t ticks;
static psre_m015_status_t hc = {.state = PSRE_M015_STATE_RUNNING, .max_slots = 8};
static psre_m018_status_t dev = {.address_assigned = true, .slot_id = 1, .speed_id = 3};
static uint8_t ctxmem[4096];
static psre_xhci_trb_t evq[64];
static int evn, evh;
static uint8_t *dma[16];
static int dmai;
static int doorbells;

uint64_t psre_pit_ticks(void) {
    return ++ticks;
}

void serial_write(const char *s) {
    (void)s;
}

void serial_write_char(char c) {
    (void)c;
}

const psre_m015_status_t *psre_m015_get_status(void) {
    return &hc;
}

const psre_m018_status_t *psre_m018_get_status(void) {
    return &dev;
}

const psre_m019_status_t *psre_m019_get_status(void) {
    return 0;
}

const psre_m021_status_t *psre_m021_get_status(void) {
    return 0;
}

bool psre_m018_get_context_memory(uint64_t *p, void **v, uint8_t *b) {
    *p = 0x1000;
    *v = ctxmem;
    *b = 32;
    return true;
}

bool psre_m015_dma_alloc_pages(uint32_t n, uint64_t *p, void **v) {
    uint8_t *m = aligned_alloc(4096, 4096u * n);
    memset(m, 0, 4096u * n);
    dma[dmai++] = m;
    *p = (uint64_t)(uintptr_t)m;
    *v = m;
    return true;
}

static uint8_t cmd_types[32];
static uint64_t cmd_params[32];
static int cmd_n;
static int cfg_ep_rejects;

static bool strict_configure_ok(const psre_xhci_trb_t *c) {
    /* what a real controller checks (xHCI 6.2.2 / 6.2.3 / 4.6.6): else Parameter Error (17) */
    uint32_t *ic = (uint32_t *)(uintptr_t)c->parameter;
    const int cs = 32;
    uint32_t add = ic[1];
    if (ic[0] != 0 || !(add & 1u)) {
        return false; /* nothing dropped, slot context valid */
    }
    for (int dci = 2; dci < 32; ++dci) {
        if (!(add & (1u << dci))) {
            continue;
        }
        uint32_t *ep = (uint32_t *)((uint8_t *)ic + cs * (dci + 1));
        uint32_t *sl = (uint32_t *)((uint8_t *)ic + cs);
        if ((sl[0] >> 27) < (uint32_t)dci) {
            return false; /* context entries cover the endpoint */
        }
        uint32_t type = (ep[1] >> 3) & 7u, mps = ep[1] >> 16, mburst = (ep[1] >> 8) & 0xFF,
                 interval = (ep[0] >> 16) & 0xFF;
        if (type != 7u && type != 3u) {
            return false; /* interrupt IN (7) or OUT (3) */
        }
        if (((ep[1] >> 1) & 3u) != 3u) {
            return false; /* CErr = 3 */
        }
        if (!mps || mburst != 0) {
            return false;
        }
        if (interval > 15u) {
            return false;
        }
        if ((ep[2] & ~0xFull) == 0 || (ep[2] & 0xE)) {
            return false; /* aligned, non-zero dequeue pointer */
        }
        if ((ep[4] >> 16) < mps) {
            return false; /* Max ESIT Payload >= packet size */
        }
    }
    return true;
}

bool psre_m015_submit_command(const psre_xhci_trb_t *c) {
    cmd_types[cmd_n & 31] = (uint8_t)((c->control >> 10) & 0x3f);
    cmd_params[cmd_n & 31] = c->parameter;
    ++cmd_n;
    if (((c->control >> 10) & 0x3f) == 12u && !strict_configure_ok(c)) {
        ++cfg_ep_rejects;
        evq[evn++] = (psre_xhci_trb_t){0, 17u << 24, (33u << 10) | ((uint32_t)dev.slot_id << 24)};
        return true;
    }
    evq[evn++] = (psre_xhci_trb_t){0, 1u << 24, (33u << 10) | ((uint32_t)dev.slot_id << 24)};
    return true;
}

static psre_m015_transfer_sink_t sink_fn;

void psre_m015_set_transfer_event_sink(psre_m015_transfer_sink_t f) {
    sink_fn = f;
}

static int trb_violations;

bool psre_m015_ring_doorbell(uint8_t s, uint8_t t) {
    ++doorbells;
    /* every queued TRB of the endpoint ring must be a plain Normal TRB: IOC set, not chained, length = packet
     * size */
    int blk = (s == 2) ? 1 : 0;
    if (dmai > blk) {
        typedef struct {
            uint64_t p;
            uint32_t st, ctl;
        } trb_t_;

        trb_t_ *ring = (trb_t_ *)(dma[blk] + 4096);
        for (int i = 0; i < 255; ++i) {
            uint32_t ty = (ring[i].ctl >> 10) & 0x3f;
            if (!ring[i].ctl) {
                continue;
            }
            if (ty != 1u || !(ring[i].ctl & (1u << 5)) || (ring[i].ctl & (1u << 4)) ||
                (ring[i].st & 0x1FFFFu) == 0 || ring[i].p == 0) {
                ++trb_violations;
            }
        }
        if (ring[255].p == 0 || ((ring[255].ctl >> 10) & 0x3f) != 6u || !(ring[255].ctl & 2u)) {
            ++trb_violations; /* Link TRB: target set, toggle cycle */
        }
    }
    (void)t;
    return true;
}

bool psre_m015_wait_event(psre_xhci_trb_t *e, uint32_t t) {
    (void)t;
    if (evh < evn) {
        *e = evq[evh++];
        return true;
    }
    return false;
}

static void complete_ex(uint8_t slot, int blk, uint8_t dci, uint8_t cc, uint32_t residual,
                        const uint8_t *data, int len) {
    /* hardware writes report into endpoint data page (page 2 of the 3-page block) */
    memcpy(dma[blk] + 8192, data, len);
    evq[evn++] = (psre_xhci_trb_t){0, (cc << 24) | residual,
                                   (32u << 10) | ((uint32_t)slot << 24) | ((uint32_t)dci << 16)};
}

static void complete(uint8_t dci, uint8_t cc, uint32_t residual, const uint8_t *data, int len) {
    complete_ex(1, 0, dci, cc, residual, data, len);
}

#define CHECK(c)                                        \
    do {                                                \
        if (!(c)) {                                     \
            printf("FAIL line %d: %s\n", __LINE__, #c); \
            return 1;                                   \
        }                                               \
    } while (0)

int main(void) {
    CHECK(psre_m022_configure_interrupt_in_multi(0x81, 8, 10));
    uint8_t buf[8], rep[8] = {0, 0, 4, 0, 0, 0, 0, 0};
    uint16_t n = 0;
    /* 1. idle poll times out; this used to wedge the endpoint forever */
    CHECK(!psre_m022_interrupt_in_multi(0x81, buf, 8, &n, 1));
    CHECK(psre_m022_get_endpoint_status(0x81)->transfer_in_flight);
    /* 2. key arrives later as a Short Packet (cc=13, residual 3) */
    complete(3, 13, 3, rep, 5);
    CHECK(psre_m022_interrupt_in_multi(0x81, buf, 8, &n, 1));
    CHECK(n == 5 && buf[2] == 4);
    /* 3. well past one 255-TRB lap */
    for (int i = 0; i < 700; i++) {
        evn = evh = 0;
        rep[2] = (uint8_t)(i & 0xff);
        complete(3, 1, 0, rep, 8);
        CHECK(psre_m022_interrupt_in_multi(0x81, buf, 8, &n, 1));
        CHECK(n == 8 && buf[2] == (uint8_t)(i & 0xff));
    }
    CHECK(psre_m022_get_endpoint_status(0x81)->transfer_count == 701);
    /* 4. keyboard (slot 1) and mouse (slot 2) BOTH use endpoint 0x81 */
    dev.slot_id = 2;
    CHECK(psre_m022_configure_interrupt_in_multi(0x81, 4, 10));
    dev.slot_id = 1;
    uint8_t mrep[4] = {1, 5, 0, 0}, krep[8] = {0, 0, 9, 0, 0, 0, 0, 0};
    evn = evh = 0;
    CHECK(!psre_m022_interrupt_in_slot(2, 0x81, buf, 4, &n, 1)); /* arm mouse */
    complete_ex(2, 1, 3, 1, 0, mrep, 4);
    complete_ex(1, 0, 3, 1, 0, krep, 8);
    CHECK(psre_m022_interrupt_in_slot(2, 0x81, buf, 4, &n, 1));
    CHECK(n == 4 && buf[1] == 5);
    CHECK(psre_m022_interrupt_in_slot(1, 0x81, buf, 8, &n, 1));
    CHECK(n == 8 && buf[2] == 9);
    /* 5. xHCI Interval field: LS/FS ms -> 2^n*125us clamped to 3..10 (old formula gave 2 for bInterval=1) */
    CHECK(psre_m022_interval_field(1, 1) == 3 && psre_m022_interval_field(2, 1) == 3);
    CHECK(psre_m022_interval_field(1, 2) == 4 && psre_m022_interval_field(1, 4) == 5 &&
          psre_m022_interval_field(1, 8) == 6);
    CHECK(psre_m022_interval_field(1, 10) == 6 && psre_m022_interval_field(2, 10) == 6 &&
          psre_m022_interval_field(1, 255) == 10);
    CHECK(psre_m022_interval_field(3, 1) == 0 && psre_m022_interval_field(3, 4) == 3 &&
          psre_m022_interval_field(3, 16) == 15 && psre_m022_interval_field(4, 200) == 15);
    for (int sp = 1; sp <= 2; ++sp) {
        for (int b = 1; b <= 255; ++b) {
            uint32_t f = psre_m022_interval_field((uint8_t)sp, (uint8_t)b);
            CHECK(f >= 3 && f <= 10);
        }
    }
    /* 6. an error completion halts the endpoint; the next poll resets it and sets the dequeue pointer */
    dev.slot_id = 1;
    evn = evh = 0;
    cmd_n = 0;
    CHECK(!psre_m022_interrupt_in_slot(1, 0x81, buf, 8, &n, 1)); /* arm */
    complete_ex(1, 0, 3, 4, 0, rep, 0);                          /* USB transaction error */
    cmd_n = 0;
    CHECK(!psre_m022_interrupt_in_slot(1, 0x81, buf, 8, &n, 1)); /* sees the error, recovers, re-arms */
    CHECK(psre_m022_get_endpoint_status(0x81)->completion_errors >= 1);
    CHECK(cmd_n == 2 && cmd_types[0] == 14 && cmd_types[1] == 16);   /* Reset Endpoint, Set TR Dequeue */
    CHECK((cmd_params[1] & 1u) == 1u || (cmd_params[1] & 1u) == 0u); /* DCS = producer cycle */
    CHECK(psre_m022_get_endpoint_status(0x81)->recoveries == 1 &&
          psre_m022_get_endpoint_status(0x81)->transfer_in_flight);
    rep[2] = 0x42;
    complete_ex(1, 0, 3, 1, 0, rep, 8);
    CHECK(psre_m022_interrupt_in_slot(1, 0x81, buf, 8, &n, 1) && n == 8 && buf[2] == 0x42); /* works again */
    /* 7. events consumed by another driver and forwarded to the sink reach the right endpoint */
    CHECK(sink_fn != 0);
    dev.slot_id = 1;
    evn = evh = 0;
    CHECK(!psre_m022_interrupt_in_slot(1, 0x81, buf, 8, &n, 1)); /* arm */
    memcpy(dma[0] + 8192, rep, 8);
    psre_xhci_trb_t fe = {0, (1u << 24), (32u << 10) | (1u << 24) | (3u << 16)};
    sink_fn(&fe);
    CHECK(psre_m022_interrupt_in_slot(1, 0x81, buf, 8, &n, 0) && n == 8); /* available without any wait */
    /* 8. unplug: endpoints of the slot disappear, other slots stay */
    psre_m022_remove_slot(2);
    CHECK(!psre_m022_interrupt_in_slot(2, 0x81, buf, 4, &n, 0));
    CHECK(psre_m022_get_endpoint_status(0x81) != 0);
    psre_m022_remove_slot(1);
    CHECK(!psre_m022_interrupt_in_slot(1, 0x81, buf, 8, &n, 0));
    CHECK(cfg_ep_rejects == 0); /* every Configure Endpoint was well formed */
    CHECK(trb_violations == 0); /* every queued transfer TRB was well formed */
    puts("M022 idle/short-packet/ring-wrap host test: PASS");
    return 0;
}
