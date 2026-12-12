/* Host regression: M018 must enumerate Low/Full/High-speed devices whatever their EP0 max packet
   size is (wireless mouse dongles are Full/Low speed). The simulated xHC reproduces the real
   failure: a data stage larger than the configured EP0 MPS gives a Babble error. */
#include <psre/m018/usb_enumerate.h>
#include <psre/m017/usb_enum.h>
#include <psre/m015/xhci_init.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint64_t parameter;
    uint32_t status;
    uint32_t control;
} trb_t;

static psre_xhci_trb_t evq[64];
static int evn, evh;
static uint8_t speed_id = 3, dev_mps = 64;
static uint16_t xhc_mps;
static int evaluate_calls, address_calls, reset_calls, deq_calls;
static bool halted, dcs_ok = true;
static uint64_t ctx_base;
static uint32_t ring_deq;
static psre_m015_status_t hc = {.state = PSRE_M015_STATE_RUNNING, .max_slots = 8};
static psre_m017_status_t m17;
static uint64_t ticks;
static int ctxsz = 32;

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

const psre_m017_status_t *psre_m017_get_status(void) {
    return &m17;
}

uint8_t psre_m015_context_size(void) {
    return (uint8_t)ctxsz;
}

bool psre_m015_dma_alloc_pages(uint32_t n, uint64_t *p, void **v) {
    uint8_t *m = aligned_alloc(4096, 4096u * n);
    memset(m, 0, 4096u * n);
    *p = (uint64_t)(uintptr_t)m;
    *v = m;
    ctx_base = *p;
    return true;
}

static uint64_t dcbaa[16];

bool psre_m015_set_dcbaa_entry(uint8_t s, uint64_t p) {
    dcbaa[s & 15] = p;
    return true;
}

static void cmd_done(uint8_t cc, uint8_t slot) {
    evq[evn++] = (psre_xhci_trb_t){0, (uint32_t)cc << 24, (33u << 10) | ((uint32_t)slot << 24)};
}

bool psre_m015_submit_command(const psre_xhci_trb_t *c) {
    uint8_t type = (uint8_t)((c->control >> 10) & 0x3f), slot = (uint8_t)(c->control >> 24);
    uint32_t *ic = (uint32_t *)(uintptr_t)c->parameter;
    uint32_t *ep0 = (uint32_t *)((uint8_t *)ic + 2 * ctxsz);
    if (type == 11) {
        /* like a real controller: reject malformed contexts with Parameter Error */
        uint32_t *sl = (uint32_t *)((uint8_t *)ic + ctxsz);
        bool ok = ic[0] == 0 && ic[1] == 3u && ((sl[1] >> 16) & 0xFF) != 0 && ((sl[0] >> 20) & 0xF) != 0 &&
                  (sl[0] >> 27) >= 1 && ((ep0[1] >> 3) & 7) == 4 && (ep0[1] >> 16) != 0 &&
                  (ep0[2] & ~0xFu) != 0 && (ep0[2] & 0xE) == 0 && dcbaa[slot & 15] != 0 &&
                  (dcbaa[slot & 15] & 63) == 0 && slot != 0;
        if (!ok) {
            cmd_done(17, slot);
            return true;
        }
        ++address_calls;
        xhc_mps = (uint16_t)(ep0[1] >> 16);
        cmd_done(1, slot);
    } else if (type == 13) {
        if (ic[0] != 0 || ic[1] != 2u) {
            cmd_done(17, slot);
            return true;
        }
        ++evaluate_calls;
        xhc_mps = (uint16_t)(ep0[1] >> 16);
        cmd_done(1, slot);
    } else if (type == 14) {
        ++reset_calls;
        cmd_done(halted ? 1 : 19, slot);
        halted = false;
    } else if (type == 16) {
        ++deq_calls;
        uint64_t p = c->parameter;
        dcs_ok = (p & 1u) == 1u;
        ring_deq = (uint32_t)(((p & ~0xfULL) - (ctx_base + 2 * 4096)) / 16);
        cmd_done(1, slot);
    } else {
        cmd_done(1, slot);
    }
    return true;
}

static int forwarded;

void psre_m015_forward_transfer_event(const psre_xhci_trb_t *e) {
    if (((e->control >> 10) & 0x3f) == 32) {
        ++forwarded;
    }
}

bool psre_m015_wait_event(psre_xhci_trb_t *e, uint32_t t) {
    (void)t;
    if (evh < evn) {
        *e = evq[evh++];
        return true;
    }
    return false;
}

bool psre_m015_ring_doorbell(uint8_t slot, uint8_t target) {
    if (target != 1) {
        return false;
    }
    if (halted) {
        return true; /* a halted endpoint ignores the doorbell */
    }
    trb_t *ring = (trb_t *)(uintptr_t)(ctx_base + 2 * 4096);
    uint8_t *buf = (uint8_t *)(uintptr_t)(ctx_base + 3 * 4096);
    while ((ring[ring_deq].control & 1u) == 1u && ((ring[ring_deq].control >> 10) & 0x3f) == 2) {
        uint64_t setup = ring[ring_deq].parameter;
        uint16_t wlen = (uint16_t)(setup >> 48);
        uint32_t c0 = ring[ring_deq].control;
        uint32_t trt = (c0 >> 16) & 3u;
        bool in = trt == 3u;
        uint32_t status_idx = ring_deq + ((trt == 0) ? 1 : 2);
        uint8_t cc = 1;
        uint16_t sent = 0;
        /* xHCI 6.4.1.2: Setup TRB bit 4 is reserved, IDT must be set, length 8; the (last) Data TRB must not
           be chained; the Status TRB has the opposite direction, IOC set and no chain. A real controller
           answers TRB Error (5). */
        bool bad = (c0 & (1u << 4)) || !(c0 & (1u << 6)) || ring[ring_deq].status != 8u;
        if (trt != 0) {
            uint32_t d = ring[ring_deq + 1].control;
            bad = bad || ((d >> 10) & 0x3f) != 3 || (d & (1u << 4)) || (((d >> 16) & 1u) != (in ? 1u : 0u));
        }
        {
            uint32_t st2 = ring[status_idx].control;
            bad = bad || ((st2 >> 10) & 0x3f) != 4 || (st2 & (1u << 4)) || !(st2 & (1u << 5)) ||
                  (((st2 >> 16) & 1u) != ((trt == 3u) ? 0u : 1u));
        }
        if (bad) {
            cc = 5;
            halted = true;
        }
        if (bad) { /* TRB Error: nothing is transferred */
        } else if (in && (uint8_t)setup == 0x81 && (uint16_t)(setup >> 16) == 0x2200) {
            cc = 6;
            halted = true;
        } /* STALL */
        else if (in) {
            uint8_t d[18] = {18,   1,    0x00, 0x02, 0,    0, 0, dev_mps, 0x6d,
                             0x04, 0x2b, 0xc5, 0x00, 0x24, 1, 2, 0,       1};
            uint16_t len = wlen < 18 ? wlen : 18;
            uint16_t n = len;
            /* packets are dev_mps bytes; xHC expects <= xhc_mps */
            if (dev_mps != xhc_mps && (n > dev_mps || n > xhc_mps)) {
                cc = (dev_mps > xhc_mps) ? 3 : 4; /* babble / split */
            } else {
                memcpy(buf, d, n);
                sent = n;
            }
        }
        (void)sent;
        evq[evn++] =
            (psre_xhci_trb_t){0, ((uint32_t)cc << 24), (32u << 10) | ((uint32_t)slot << 24) | (1u << 16)};
        if (halted) {
            return true; /* stays at the failed TD until Set TR Dequeue */
        }
        ring_deq = status_idx + 1;
    }
    return true;
}

#define CHECK(c)                                                                             \
    do {                                                                                     \
        if (!(c)) {                                                                          \
            printf("FAIL line %d (speed=%d mps=%d): %s\n", __LINE__, speed_id, dev_mps, #c); \
            return 1;                                                                        \
        }                                                                                    \
    } while (0)

static int run(uint8_t speed, uint8_t mps, int expect_eval) {
    evn = evh = 0;
    evaluate_calls = address_calls = reset_calls = deq_calls = 0;
    halted = false;
    ring_deq = 0;
    xhc_mps = 0;
    speed_id = speed;
    dev_mps = mps;
    m17 =
        (psre_m017_status_t){.attempted = true, .success = true, .port = 5, .slot_id = 1, .speed_id = speed};
    /* a report event of ANOTHER (already running) HID device is pending: it must be forwarded, not eaten */
    evq[evn++] = (psre_xhci_trb_t){0, 1u << 24, (32u << 10) | (7u << 24) | (3u << 16)};
    forwarded = 0;
    CHECK(psre_m018_enumerate(5));
    CHECK(forwarded == 1);
    CHECK(psre_m018_get_status()->descriptor_read);
    CHECK(psre_m018_get_status()->vendor_id == 0x046d && psre_m018_get_status()->product_id == 0xc52b);
    CHECK(psre_m018_get_status()->max_packet_size0 == mps);
    CHECK(evaluate_calls == expect_eval);
    CHECK(xhc_mps == mps || speed >= 3); /* xHC context matches the device for LS/FS */
    /* later control transfers (config/report descriptors) work too */
    uint8_t out[18];
    CHECK(psre_m018_control_in(0x80, 6, 0x0100, 0, 18, out, sizeof out));
    CHECK(out[7] == mps && out[8] == 0x6d);
    /* a STALLed request (e.g. HID report descriptor of a vendor interface) must not kill EP0 */
    uint8_t big[64];
    CHECK(!psre_m018_control_in(0x81, 6, 0x2200, 1, 16, big, sizeof big));
    CHECK(reset_calls == 1 && deq_calls == 1 && dcs_ok && !halted);
    CHECK(psre_m018_control_in(0x80, 6, 0x0100, 0, 18, out, sizeof out) && out[8] == 0x6d);
    CHECK(!psre_m018_control_in(0x81, 6, 0x2200, 2, 16, big, sizeof big)); /* and again */
    CHECK(reset_calls == 2 && deq_calls == 2);
    CHECK(psre_m018_control_in(0x80, 6, 0x0100, 0, 18, out, sizeof out) && out[8] == 0x6d);
    return 0;
}

int main(void) {
    for (ctxsz = 32; ctxsz <= 64; ctxsz += 32) {
        if (run(3, 64, 0)) {
            return 1; /* high speed */
        }
        if (run(2, 8, 0)) {
            return 1; /* low speed, EP0 always 8 */
        }
        if (run(1, 64, 0)) {
            return 1; /* full speed, 64 = initial guess */
        }
        if (run(1, 8, 1)) {
            return 1; /* full speed, 8: needs Evaluate Context */
        }
        if (run(1, 16, 1)) {
            return 1;
        }
        if (run(1, 32, 1)) {
            return 1;
        }
    }
    puts("M018 LS/FS/HS enumeration host test: PASS");
    return 0;
}
