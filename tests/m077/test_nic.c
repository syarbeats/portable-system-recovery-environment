/*
 * M077 Realtek driver against a model of the chip: registers, the reset bit, the MAC, the PHY (powered
 * down, as Windows leaves it), and the transmit/receive descriptor rings processed the way the chip does.
 * DMA addresses are host pointers (PMM stub, HHDM offset 0).
 */
#include <psre/m077/nic.h>
#include <psre/m004/pci.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;
#define CHECK(c)                                                             \
    do {                                                                     \
        if (!(c)) {                                                          \
            fprintf(stderr, "CHECK failed line %d: %s (%s)\n", __LINE__, #c, \
                    psre_nic_get_status()->message);                         \
            ++failures;                                                      \
        }                                                                    \
    } while (0)

/* ---- kernel stubs ---- */
static uint64_t ticks;

uint64_t psre_pit_ticks(void) {
    return ++ticks;
}

void serial_write(const char *s) {
    (void)s;
}

void serial_write_char(char c) {
    (void)c;
}

uint64_t memory_map_hhdm_offset(void) {
    return 0;
}

uint64_t pmm_alloc_contiguous_pages(uint64_t count, uint64_t max) {
    (void)max;
    void *p = aligned_alloc(4096, count * 4096);
    return (uint64_t)(uintptr_t)p;
}

void *vmm_map_mmio(uint64_t phys, uint64_t size) {
    (void)phys;
    (void)size;
    return 0;
}

static psre_pci_stats_t pci_stats;

const psre_pci_device_t *psre_pci_get_devices(void) {
    return 0;
}

const psre_pci_stats_t *psre_pci_get_stats(void) {
    return &pci_stats;
}

bool psre_pci_enable_mmio_busmaster(uint8_t b, uint8_t d, uint8_t f) {
    (void)b, (void)d, (void)f;
    return false;
}

bool psre_pci_config_read8(uint8_t b, uint8_t d, uint8_t f, uint8_t o, uint8_t *v) {
    (void)b, (void)d, (void)f, (void)o, (void)v;
    return false;
}

bool psre_pci_config_read16(uint8_t b, uint8_t d, uint8_t f, uint8_t o, uint16_t *v) {
    (void)b, (void)d, (void)f, (void)o, (void)v;
    return false;
}

bool psre_pci_config_write16(uint8_t b, uint8_t d, uint8_t f, uint8_t o, uint16_t v) {
    (void)b, (void)d, (void)f, (void)o, (void)v;
    return false;
}

/* ---- the chip model ---- */
typedef struct {
    uint32_t opts1, opts2, lo, hi;
} desc_t;

typedef struct {
    uint8_t r[256];
    bool rtl8139, dead, stuck_reset;
    uint16_t bmcr;       /* PHY register 0 */
    uint32_t tx_i, rx_i; /* the chip's position in the rings */
    uint8_t frames[300][1600];
    uint32_t frame_len[300], frames_sent;
    uint32_t rx_overflows, phy_writes;
} chip_t;

static chip_t chip;

static uint64_t ring_addr(uint32_t lo_off) {
    uint32_t lo, hi;
    memcpy(&lo, chip.r + lo_off, 4);
    memcpy(&hi, chip.r + lo_off + 4, 4);
    return ((uint64_t)hi << 32) | lo;
}

static void chip_transmit(void) {
    desc_t *ring = (desc_t *)(uintptr_t)ring_addr(0x20);
    for (int guard = 0; guard < 64; ++guard) {
        desc_t *d = &ring[chip.tx_i];
        if (!(d->opts1 & (1u << 31))) {
            break;
        }
        CHECK((d->opts1 & (1u << 29)) && (d->opts1 & (1u << 28))); /* one descriptor per frame */
        uint32_t len = d->opts1 & 0xFFFF;
        uint8_t *buf = (uint8_t *)(uintptr_t)(((uint64_t)d->hi << 32) | d->lo);
        if (chip.frames_sent < 300) {
            memcpy(chip.frames[chip.frames_sent], buf, len);
            chip.frame_len[chip.frames_sent] = len;
        }
        ++chip.frames_sent;
        bool eor = d->opts1 & (1u << 30);
        d->opts1 &= ~(1u << 31);
        chip.tx_i = eor ? 0 : chip.tx_i + 1;
    }
}

/* the wire hands the chip a frame */
static bool chip_receive(const uint8_t *f, uint32_t len, bool bad) {
    desc_t *ring = (desc_t *)(uintptr_t)ring_addr(0xE4);
    desc_t *d = &ring[chip.rx_i];
    if (!(d->opts1 & (1u << 31))) {
        ++chip.rx_overflows;
        return false;
    }
    uint32_t size = d->opts1 & 0x3FFF;
    CHECK(size >= len + 4);
    uint8_t *buf = (uint8_t *)(uintptr_t)(((uint64_t)d->hi << 32) | d->lo);
    memcpy(buf, f, len);
    memset(buf + len, 0xCC, 4); /* CRC */
    bool eor = d->opts1 & (1u << 30);
    d->opts1 = (eor ? (1u << 30) : 0) | (1u << 29) | (1u << 28) | (bad ? (1u << 21) : 0) | (len + 4);
    chip.rx_i = eor ? 0 : chip.rx_i + 1;
    return true;
}

static uint32_t reg_read(void *ctx, uint32_t off, uint8_t w) {
    (void)ctx;
    if (chip.dead) {
        return 0xFFFFFFFFu;
    }
    if (!chip.rtl8139 && off == 0xB8 && w == 4) { /* OCP read: answer at once */
        uint32_t v;
        memcpy(&v, chip.r + 0xB8, 4);
        if (!(v & (1u << 31))) {
            uint32_t addr = (v >> 16) << 1;
            v = (1u << 31) | (addr == 0xA400 ? chip.bmcr : 0);
            memcpy(chip.r + 0xB8, &v, 4);
        }
        return v;
    }
    uint32_t v = 0;
    memcpy(&v, chip.r + off, w);
    return v;
}

static void reg_write(void *ctx, uint32_t off, uint32_t v, uint8_t w) {
    (void)ctx;
    memcpy(chip.r + off, &v, w);
    if (off == 0x37 && (v & 0x10) && !chip.stuck_reset) {
        chip.r[0x37] &= (uint8_t)~0x10; /* reset finished */
        chip.tx_i = chip.rx_i = 0;
    }
    if (!chip.rtl8139 && off == 0x38 && (v & 0x40)) {
        chip_transmit();
    }
    if (chip.rtl8139 && off == 0xD9 && (v & 0x40)) {
        chip_transmit();
    }
    if (!chip.rtl8139 && off == 0xB8 && (v & (1u << 31))) { /* OCP write */
        uint32_t addr = ((v >> 16) & 0x7FFF) << 1;
        if (addr == 0xA400) {
            chip.bmcr = (uint16_t)v;
            ++chip.phy_writes;
        }
        v &= ~(1u << 31);
        memcpy(chip.r + 0xB8, &v, 4);
    }
}

static void chip_power_on(bool rtl8139) {
    memset(&chip, 0, sizeof chip);
    chip.rtl8139 = rtl8139;
    uint8_t mac[6] = {0x00, 0xE0, 0x4C, 0x68, 0x01, 0x23};
    memcpy(chip.r, mac, 6);
    uint32_t txcfg = rtl8139 ? 0x74000000u : (0x541u << 20); /* RTL8168h */
    memcpy(chip.r + 0x40, &txcfg, 4);
    chip.r[0x6C] = 0x02 | 0x10 | 0x01; /* link, 1000 Mbit/s, full duplex */
    uint16_t bmsr = 0x782D, bmcr = 0x2100;
    memcpy(chip.r + 0x64, &bmsr, 2);
    memcpy(chip.r + 0x62, &bmcr, 2);
    chip.bmcr = 0x0800; /* PHY powered down */
}

static void make_frame(uint8_t *f, uint32_t len, uint32_t seed) {
    for (uint32_t i = 0; i < len; ++i) {
        f[i] = (uint8_t)(seed * 31 + i * 7);
    }
}

static void run(bool rtl8139) {
    chip_power_on(rtl8139);
    psre_nic_regs_t regs = {reg_read, reg_write, 0};
    CHECK(psre_nic_start(&regs, rtl8139 ? PSRE_NIC_RTL8139CP : PSRE_NIC_RTL8168, rtl8139 ? 0x8139 : 0x8168));
    const psre_nic_status_t *s = psre_nic_get_status();
    CHECK(s->ready && s->link_up && s->mac[0] == 0x00 && s->mac[2] == 0x4C && s->mac[5] == 0x23);
    if (rtl8139) {
        CHECK(strcmp(s->chip, "RTL8139C+") == 0 && s->speed_mbps == 100 && s->full_duplex);
        CHECK(chip.r[0xE0] == 0x03); /* C+ mode */
    } else {
        CHECK(s->chip_xid == 0x541 && strcmp(s->chip, "RTL8168h") == 0 && s->speed_mbps == 1000 &&
              s->full_duplex);
        CHECK(chip.phy_writes == 1 && chip.bmcr == 0x1200); /* powered up, auto-negotiation restarted */
        uint16_t rms;
        memcpy(&rms, chip.r + 0xDA, 2);
        CHECK(rms == 2048);
    }
    CHECK((chip.r[0x37] & 0x0C) == 0x0C && chip.r[0x50] == 0); /* RX/TX on, config locked again */
    uint32_t rxcfg;
    memcpy(&rxcfg, chip.r + 0x44, 4);
    CHECK((rxcfg & 0x0E) == 0x0E);
    uint16_t imr;
    memcpy(&imr, chip.r + 0x3C, 2);
    CHECK(imr == 0);
    uint64_t tx_ring = ring_addr(0x20), rx_ring = ring_addr(0xE4);
    CHECK(tx_ring && !(tx_ring & 255) && rx_ring && !(rx_ring & 255));

    /* transmit 100 frames: the 32-slot ring wraps three times; short frames are padded to 60 */
    uint8_t f[1600];
    for (uint32_t i = 0; i < 100; ++i) {
        uint32_t len = i == 0 ? 14 : i == 1 ? 1514 : 42 + i * 13;
        make_frame(f, len, i);
        CHECK(psre_nic_send(f, len));
        CHECK(chip.frames_sent == i + 1);
        uint32_t want = len < 60 ? 60 : len;
        CHECK(chip.frame_len[i] == want && memcmp(chip.frames[i], f, len) == 0);
        for (uint32_t k = len; k < want; ++k) {
            CHECK(chip.frames[i][k] == 0);
        }
    }
    CHECK(!psre_nic_send(f, 1515) && !psre_nic_send(f, 10));
    CHECK(s->tx_packets == 100);

    /* receive 200 frames through the 64-slot ring; the CRC is cut off */
    uint8_t got[1600];
    for (uint32_t i = 0; i < 200; ++i) {
        uint32_t len = 60 + (i * 37) % 1450;
        make_frame(f, len, 1000 + i);
        CHECK(chip_receive(f, len, false));
        uint32_t n = psre_nic_receive(got, sizeof got);
        CHECK(n == len && memcmp(got, f, len) == 0);
    }
    CHECK(psre_nic_receive(got, sizeof got) == 0);
    /* a burst: 64 frames fit, the 65th is dropped by the chip until the driver gives slots back */
    for (uint32_t i = 0; i < 65; ++i) {
        make_frame(f, 100, i);
        bool ok = chip_receive(f, 100, false);
        CHECK(ok == (i < 64));
    }
    for (uint32_t i = 0; i < 64; ++i) {
        CHECK(psre_nic_receive(got, sizeof got) == 100);
        make_frame(f, 100, i);
        CHECK(memcmp(got, f, 100) == 0);
    }
    CHECK(chip.rx_overflows == 1 && psre_nic_receive(got, sizeof got) == 0);
    /* a frame with a receive error is skipped; the next good one comes through */
    make_frame(f, 200, 7);
    CHECK(chip_receive(f, 200, true) && chip_receive(f, 200, false));
    uint32_t errors = s->rx_errors;
    CHECK(psre_nic_receive(got, sizeof got) == 200 && s->rx_errors == errors + 1);
    /* a small buffer gets the start of the frame */
    CHECK(chip_receive(f, 200, false) && psre_nic_receive(got, 50) == 50 && memcmp(got, f, 50) == 0);
    /* link down */
    if (rtl8139) {
        chip.r[0x64] &= (uint8_t)~0x04;
    } else {
        chip.r[0x6C] = 0;
    }
    CHECK(!psre_nic_link_up() && s->speed_mbps == 0);
}

int main(void) {
    run(false); /* RTL8168h */
    run(true);  /* RTL8139C+ (QEMU) */

    /* a card that does not answer, a reset that never finishes */
    chip_power_on(false);
    chip.dead = true;
    psre_nic_regs_t regs = {reg_read, reg_write, 0};
    CHECK(!psre_nic_start(&regs, PSRE_NIC_RTL8168, 0x8168) &&
          strstr(psre_nic_get_status()->message, "does not answer"));
    chip_power_on(false);
    chip.stuck_reset = true;
    CHECK(!psre_nic_start(&regs, PSRE_NIC_RTL8168, 0x8168) &&
          strstr(psre_nic_get_status()->message, "reset"));
    CHECK(!psre_nic_send("xxxxxxxxxxxxxxxxxxxx", 20) && psre_nic_receive(regs.ctx, 0) == 0);
    /* no card on the PCI bus */
    CHECK(!psre_nic_initialize() && strstr(psre_nic_get_status()->message, "RTL8111/8168"));

    printf("M077 Realtek driver: %s\n", failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
