/*
 * M077 - Realtek RTL8111/8168 (and RTL8139C+) Ethernet driver, polled.
 *
 * Both chips use the same descriptor format: 16 bytes, opts1 (OWN, EOR, FS, LS, length), opts2, and a
 * 64-bit buffer address. The driver owns two rings in one DMA block below 4 GiB:
 *   transmit: 32 descriptors, each with its own 2 KiB buffer (the frame is copied in)
 *   receive : 64 descriptors with 2 KiB buffers, given to the chip (OWN) and taken back when filled
 * The chip is started the way Linux' r8169 does it, kept to what a basic link needs: power state D0,
 * software reset, MAC address from IDR0-5, rings, receiver/transmitter on, accept own MAC + broadcast,
 * all interrupts masked. If the PHY was powered down (Windows does this at shutdown when Wake-on-LAN is
 * off) it is powered up and auto-negotiation restarted.
 */
#include <psre/m077/nic.h>
#include <psre/m003/pit.h>
#include <psre/m004/pci.h>
#include <psre/memory_map.h>
#include <psre/pmm.h>
#include <psre/serial.h>
#include <psre/vmm.h>

/* registers (offsets in the MMIO window) */
#define R_IDR0        0x00u /* MAC address, 6 bytes */
#define R_MAR0        0x08u /* multicast filter, 8 bytes */
#define R_TX_DESC_LO  0x20u /* normal-priority transmit ring */
#define R_TX_DESC_HI  0x24u
#define R_CHIP_CMD    0x37u
#define R_TX_POLL     0x38u /* 8168: write 0x40 = look at the transmit ring */
#define R_INTR_MASK   0x3Cu
#define R_INTR_STATUS 0x3Eu
#define R_TX_CONFIG   0x40u
#define R_RX_CONFIG   0x44u
#define R_CFG9346     0x50u
#define R_PHYAR       0x60u /* 8168 (older): PHY register access */
#define R_8139_BMCR   0x62u
#define R_8139_BMSR   0x64u
#define R_PHY_STATUS  0x6Cu
#define R_GPHY_OCP    0xB8u /* 8168g and later: PHY access through OCP */
#define R_8139_TPOLL  0xD9u /* 8139C+: transmit poll */
#define R_RX_MAX_SIZE 0xDAu
#define R_CPLUS_CMD   0xE0u
#define R_RX_DESC_LO  0xE4u
#define R_RX_DESC_HI  0xE8u
#define R_EARLY_TX    0xECu

#define CMD_RESET 0x10u
#define CMD_RX_EN 0x08u
#define CMD_TX_EN 0x04u

#define DESC_OWN (1u << 31)
#define DESC_EOR (1u << 30)
#define DESC_FS  (1u << 29)
#define DESC_LS  (1u << 28)
#define RX_RES   (1u << 21) /* receive error summary */

#define ACCEPT_PHYS  0x02u /* frames to our MAC */
#define ACCEPT_MULTI 0x04u
#define ACCEPT_BCAST 0x08u

#define TX_COUNT  32u
#define RX_COUNT  64u
#define BUF_SIZE  2048u
#define DMA_PAGES ((TX_COUNT * 16u + RX_COUNT * 16u + (TX_COUNT + RX_COUNT) * BUF_SIZE + 4095u) / 4096u)

typedef struct {
    volatile uint32_t opts1, opts2, addr_lo, addr_hi;
} desc_t;

static psre_nic_status_t st;
static psre_nic_regs_t regs;
static desc_t *tx_ring, *rx_ring;
static uint8_t *tx_buf, *rx_buf;
static uint64_t tx_ring_phys, rx_ring_phys, tx_buf_phys, rx_buf_phys;
static uint32_t tx_head, rx_tail;
static bool modern_phy; /* 8168g and later: PHY through OCP */
static volatile uint8_t *mmio;

static void barrier(void) {
    __asm__ volatile("mfence" ::: "memory");
}

static uint32_t rd(uint32_t off, uint8_t width) {
    return regs.read(regs.ctx, off, width);
}

static void wr(uint32_t off, uint32_t value, uint8_t width) {
    regs.write(regs.ctx, off, value, width);
}

static void scopy(char *d, uint32_t cap, const char *s) {
    uint32_t i = 0;
    while (s && s[i] && i + 1u < cap) {
        d[i] = s[i];
        ++i;
    }
    d[i] = 0;
}

static void zero(void *p, uint64_t n) {
    uint8_t *b = (uint8_t *)p;
    for (uint64_t i = 0; i < n; ++i) {
        b[i] = 0;
    }
}

/* Busy-waits ticks of the 100 Hz PIT (at least one full tick). */
static void wait_ticks(uint32_t ticks) {
    uint64_t start = psre_pit_ticks();
    while (psre_pit_ticks() - start <= ticks) {
        __asm__ volatile("pause");
    }
}

/* ---- MMIO access ---------------------------------------------------------------------------------- */
static uint32_t mmio_read(void *ctx, uint32_t off, uint8_t width) {
    (void)ctx;
    if (width == 1u) {
        return *(volatile uint8_t *)(mmio + off);
    }
    if (width == 2u) {
        return *(volatile uint16_t *)(mmio + off);
    }
    return *(volatile uint32_t *)(mmio + off);
}

static void mmio_write(void *ctx, uint32_t off, uint32_t value, uint8_t width) {
    (void)ctx;
    if (width == 1u) {
        *(volatile uint8_t *)(mmio + off) = (uint8_t)value;
    } else if (width == 2u) {
        *(volatile uint16_t *)(mmio + off) = (uint16_t)value;
    } else {
        *(volatile uint32_t *)(mmio + off) = value;
    }
}

/* ---- PHY -------------------------------------------------------------------------------------------- */
static bool phy_read(uint32_t reg, uint16_t *value) {
    if (modern_phy) { /* standard MII registers sit at OCP 0xA400 + 2*reg */
        wr(R_GPHY_OCP, ((0xA400u + reg * 2u) >> 1) << 16, 4);
        for (int i = 0; i < 2000; ++i) {
            uint32_t v = rd(R_GPHY_OCP, 4);
            if (v & (1u << 31)) {
                *value = (uint16_t)v;
                return true;
            }
        }
        return false;
    }
    wr(R_PHYAR, (reg & 0x1Fu) << 16, 4);
    for (int i = 0; i < 2000; ++i) {
        uint32_t v = rd(R_PHYAR, 4);
        if (v & (1u << 31)) {
            *value = (uint16_t)v;
            return true;
        }
    }
    return false;
}

static bool phy_write(uint32_t reg, uint16_t value) {
    if (modern_phy) {
        wr(R_GPHY_OCP, (1u << 31) | (((0xA400u + reg * 2u) >> 1) << 16) | value, 4);
    } else {
        wr(R_PHYAR, (1u << 31) | ((reg & 0x1Fu) << 16) | value, 4);
    }
    for (int i = 0; i < 2000; ++i) {
        uint32_t v = rd(modern_phy ? R_GPHY_OCP : R_PHYAR, 4);
        if (!(v & (1u << 31))) {
            return true;
        }
    }
    return false;
}

/* A PHY left powered down (BMCR bit 11) or without auto-negotiation gets both switched back on. */
static void phy_power_up(void) {
    uint16_t bmcr = 0;
    if (!phy_read(0, &bmcr)) {
        return;
    }
    if ((bmcr & 0x0800u) || !(bmcr & 0x1000u)) {
        (void)phy_write(0, 0x1200u); /* auto-negotiation on + restart, power down off */
        serial_write("[M077] PHY was powered down; powered up, auto-negotiation restarted\n");
    }
}

bool psre_nic_link_up(void) {
    if (!st.ready) {
        return false;
    }
    if (st.kind == PSRE_NIC_RTL8139CP) {
        uint16_t bmsr = (uint16_t)rd(R_8139_BMSR, 2);
        uint16_t bmcr = (uint16_t)rd(R_8139_BMCR, 2);
        st.link_up = (bmsr & 0x0004u) != 0;
        st.speed_mbps = st.link_up ? ((bmcr & 0x2000u) ? 100u : 10u) : 0u;
        st.full_duplex = (bmcr & 0x0100u) != 0;
        return st.link_up;
    }
    uint8_t phy = (uint8_t)rd(R_PHY_STATUS, 1);
    st.link_up = (phy & 0x02u) != 0;
    st.full_duplex = (phy & 0x01u) != 0;
    st.speed_mbps = !st.link_up     ? 0u
                    : (phy & 0x10u) ? 1000u
                    : (phy & 0x08u) ? 100u
                    : (phy & 0x04u) ? 10u
                                    : 0u;
    return st.link_up;
}

/* ---- chip names ----------------------------------------------------------------------------------- */
static const char *chip_name(uint32_t xid) {
    static const struct {
        uint16_t xid;
        const char *name;
    } names[] = {
        {0x380, "RTL8168b"},  {0x300, "RTL8168b"},    {0x3c0, "RTL8168c"},  {0x3c2, "RTL8168c"},
        {0x3c4, "RTL8168c"},  {0x3c8, "RTL8168cp"},   {0x281, "RTL8168d"},  {0x283, "RTL8168dp"},
        {0x2c1, "RTL8168e"},  {0x2c2, "RTL8168e-vl"}, {0x481, "RTL8168f"},  {0x480, "RTL8168f"},
        {0x4c0, "RTL8168g"},  {0x4c1, "RTL8168g"},    {0x509, "RTL8168gu"}, {0x5c8, "RTL8411b"},
        {0x501, "RTL8168ep"}, {0x502, "RTL8168ep"},   {0x541, "RTL8168h"},  {0x540, "RTL8168h"},
        {0x54a, "RTL8168fp"}, {0x5c0, "RTL8168g"},
    };

    for (uint32_t i = 0; i < sizeof names / sizeof names[0]; ++i) {
        if (names[i].xid == xid) {
            return names[i].name;
        }
    }
    return "RTL8111/8168 (unknown version)";
}

/* ---- start -------------------------------------------------------------------------------------- */
static bool alloc_dma(void) {
    if (tx_ring) {
        return true; /* restart: keep the block */
    }
    uint64_t phys = pmm_alloc_contiguous_pages(DMA_PAGES, 0xFFFFFFFFull);
    if (!phys) {
        return false;
    }
    uint8_t *virt = (uint8_t *)(uintptr_t)(memory_map_hhdm_offset() + phys);
    zero(virt, DMA_PAGES * PSRE_PAGE_SIZE);
    tx_ring = (desc_t *)virt; /* 256-byte aligned: start of a page */
    tx_ring_phys = phys;
    rx_ring = (desc_t *)(virt + TX_COUNT * 16u);
    rx_ring_phys = phys + TX_COUNT * 16u;
    uint32_t buf_off = (TX_COUNT + RX_COUNT) * 16u;
    tx_buf = virt + buf_off;
    tx_buf_phys = phys + buf_off;
    rx_buf = tx_buf + TX_COUNT * BUF_SIZE;
    rx_buf_phys = tx_buf_phys + TX_COUNT * BUF_SIZE;
    return true;
}

static void setup_rings(void) {
    for (uint32_t i = 0; i < TX_COUNT; ++i) {
        uint64_t a = tx_buf_phys + (uint64_t)i * BUF_SIZE;
        tx_ring[i].opts1 = (i == TX_COUNT - 1u) ? DESC_EOR : 0u;
        tx_ring[i].opts2 = 0;
        tx_ring[i].addr_lo = (uint32_t)a;
        tx_ring[i].addr_hi = (uint32_t)(a >> 32);
    }
    for (uint32_t i = 0; i < RX_COUNT; ++i) {
        uint64_t a = rx_buf_phys + (uint64_t)i * BUF_SIZE;
        rx_ring[i].opts2 = 0;
        rx_ring[i].addr_lo = (uint32_t)a;
        rx_ring[i].addr_hi = (uint32_t)(a >> 32);
        rx_ring[i].opts1 = DESC_OWN | ((i == RX_COUNT - 1u) ? DESC_EOR : 0u) | BUF_SIZE;
    }
    tx_head = rx_tail = 0;
    barrier();
}

bool psre_nic_start(const psre_nic_regs_t *r, psre_nic_kind_t kind, uint16_t device_id) {
    regs = *r;
    st.tx_packets = st.rx_packets = st.tx_bytes = st.rx_bytes = 0;
    st.tx_errors = st.rx_errors = st.tx_timeouts = 0;
    st.link_up = false;
    st.kind = kind;
    st.device_id = device_id;
    st.ready = false;
    uint32_t txcfg = rd(R_TX_CONFIG, 4);
    if (txcfg == 0xFFFFFFFFu) {
        scopy(st.message, sizeof st.message, "the network card does not answer");
        return false;
    }
    if (kind == PSRE_NIC_RTL8168) {
        st.chip_xid = (txcfg >> 20) & 0xFCFu;
        modern_phy = ((st.chip_xid >> 6) & 0x1Fu) >= 0x13u; /* 8168g (0x4c0) and later */
        scopy(st.chip, sizeof st.chip, chip_name(st.chip_xid));
    } else {
        st.chip_xid = 0;
        modern_phy = false;
        scopy(st.chip, sizeof st.chip, "RTL8139C+");
    }
    /* software reset */
    wr(R_CHIP_CMD, CMD_RESET, 1);
    bool reset_done = false;
    for (int i = 0; i < 100; ++i) {
        if (!(rd(R_CHIP_CMD, 1) & CMD_RESET)) {
            reset_done = true;
            break;
        }
        wait_ticks(0);
    }
    if (!reset_done) {
        scopy(st.message, sizeof st.message, "the network card did not finish its reset");
        return false;
    }
    bool mac_ok = false;
    for (uint32_t i = 0; i < 6u; ++i) {
        st.mac[i] = (uint8_t)rd(R_IDR0 + i, 1);
        mac_ok = mac_ok || (st.mac[i] != 0 && st.mac[i] != 0xFFu);
    }
    if (!mac_ok) {
        scopy(st.message, sizeof st.message, "the network card has no MAC address");
        return false;
    }
    if (!alloc_dma()) {
        scopy(st.message, sizeof st.message, "no memory for the network rings");
        return false;
    }
    setup_rings();

    wr(R_CFG9346, 0xC0u, 1); /* unlock the configuration registers */
    if (kind == PSRE_NIC_RTL8139CP) {
        wr(R_CPLUS_CMD, 0x0003u, 2); /* C+ mode: descriptor-based transmit and receive */
    } else {
        uint16_t cp = (uint16_t)rd(R_CPLUS_CMD, 2);
        wr(R_CPLUS_CMD, cp & ~0x0060u, 2); /* no VLAN tag removal, no checksum offload */
        wr(R_RX_MAX_SIZE, BUF_SIZE, 2);
        wr(R_EARLY_TX, 0x3Fu, 1);
    }
    wr(R_TX_DESC_LO, (uint32_t)tx_ring_phys, 4);
    wr(R_TX_DESC_HI, (uint32_t)(tx_ring_phys >> 32), 4);
    wr(R_RX_DESC_LO, (uint32_t)rx_ring_phys, 4);
    wr(R_RX_DESC_HI, (uint32_t)(rx_ring_phys >> 32), 4);
    wr(R_CHIP_CMD, CMD_RX_EN | CMD_TX_EN, 1);
    uint32_t accept = ACCEPT_PHYS | ACCEPT_BCAST | ACCEPT_MULTI;
    if (kind == PSRE_NIC_RTL8139CP) {
        wr(R_RX_CONFIG, (7u << 13) | (7u << 8) | accept, 4);
        wr(R_TX_CONFIG, (3u << 24) | (7u << 8), 4);
    } else if (modern_phy) {
        wr(R_RX_CONFIG, (1u << 15) | (1u << 14) | (1u << 11) | (7u << 8) | accept, 4);
        wr(R_TX_CONFIG, (3u << 24) | (7u << 8) | (1u << 7), 4);
    } else {
        wr(R_RX_CONFIG, (1u << 15) | (7u << 8) | accept, 4);
        wr(R_TX_CONFIG, (3u << 24) | (7u << 8), 4);
    }
    wr(R_MAR0, 0xFFFFFFFFu, 4);
    wr(R_MAR0 + 4u, 0xFFFFFFFFu, 4);
    wr(R_INTR_MASK, 0, 2); /* polled */
    wr(R_INTR_STATUS, 0xFFFFu, 2);
    wr(R_CFG9346, 0x00u, 1);
    st.ready = true;
    if (kind == PSRE_NIC_RTL8168) {
        phy_power_up();
    }
    (void)psre_nic_link_up();
    scopy(st.message, sizeof st.message, st.link_up ? "ready, cable connected" : "ready, no cable / no link");
    return true;
}

/* ---- transmit / receive ------------------------------------------------------------------------------- */
bool psre_nic_send(const void *frame, uint32_t length) {
    if (!st.ready || !frame || length < 14u || length > PSRE_NIC_MTU_FRAME) {
        return false;
    }
    desc_t *d = &tx_ring[tx_head];
    for (int i = 0; (d->opts1 & DESC_OWN) && i < 20; ++i) { /* the chip still has this slot: 200 ms */
        wait_ticks(0);
    }
    if (d->opts1 & DESC_OWN) {
        ++st.tx_timeouts;
        return false;
    }
    uint8_t *buf = tx_buf + (uint64_t)tx_head * BUF_SIZE;
    const uint8_t *src = (const uint8_t *)frame;
    for (uint32_t i = 0; i < length; ++i) {
        buf[i] = src[i];
    }
    uint32_t len = length;
    while (len < 60u) { /* the shortest Ethernet frame (the chip adds the CRC) */
        buf[len++] = 0;
    }
    barrier();
    d->opts2 = 0;
    d->opts1 = DESC_OWN | DESC_FS | DESC_LS | ((tx_head == TX_COUNT - 1u) ? DESC_EOR : 0u) | len;
    barrier();
    if (st.kind == PSRE_NIC_RTL8139CP) {
        wr(R_8139_TPOLL, 0x40u, 1);
    } else {
        wr(R_TX_POLL, 0x40u, 1);
    }
    tx_head = (tx_head + 1u) % TX_COUNT;
    ++st.tx_packets;
    st.tx_bytes += length;
    return true;
}

uint32_t psre_nic_receive(void *buffer, uint32_t capacity) {
    if (!st.ready) {
        return 0;
    }
    for (uint32_t guard = 0; guard < RX_COUNT; ++guard) {
        desc_t *d = &rx_ring[rx_tail];
        uint32_t s = d->opts1;
        if (s & DESC_OWN) {
            return 0;
        }
        barrier();
        uint32_t len = s & 0x3FFFu;
        bool good = (s & DESC_FS) && (s & DESC_LS) && !(s & RX_RES) && len >= 18u && len <= BUF_SIZE;
        uint32_t copied = 0;
        if (good) {
            len -= 4u; /* the CRC */
            copied = len < capacity ? len : capacity;
            const uint8_t *src = rx_buf + (uint64_t)rx_tail * BUF_SIZE;
            uint8_t *dst = (uint8_t *)buffer;
            for (uint32_t i = 0; i < copied; ++i) {
                dst[i] = src[i];
            }
            ++st.rx_packets;
            st.rx_bytes += len;
        } else {
            ++st.rx_errors;
        }
        d->opts2 = 0;
        barrier();
        d->opts1 = DESC_OWN | ((rx_tail == RX_COUNT - 1u) ? DESC_EOR : 0u) | BUF_SIZE; /* back to the chip */
        rx_tail = (rx_tail + 1u) % RX_COUNT;
        if (good) {
            uint16_t is = (uint16_t)rd(R_INTR_STATUS, 2);
            if (is) {
                wr(R_INTR_STATUS, is, 2); /* acknowledge (e.g. "receive descriptors ran out") */
            }
            return copied;
        }
    }
    return 0;
}

const psre_nic_status_t *psre_nic_get_status(void) {
    return &st;
}

/* ---- PCI discovery ---------------------------------------------------------------------------------- */
/* Power state D0: a card that Windows put to sleep (D3) does not answer until woken. */
static void pci_wake(const psre_pci_device_t *d) {
    uint16_t status = 0;
    uint8_t ptr = 0;
    if (!psre_pci_config_read16(d->bus, d->device, d->function, 0x06, &status) || !(status & 0x10u) ||
        !psre_pci_config_read8(d->bus, d->device, d->function, 0x34, &ptr)) {
        return;
    }
    for (int guard = 0; ptr >= 0x40u && guard < 48; ++guard) {
        uint8_t id = 0, next = 0;
        (void)psre_pci_config_read8(d->bus, d->device, d->function, ptr, &id);
        (void)psre_pci_config_read8(d->bus, d->device, d->function, (uint8_t)(ptr + 1u), &next);
        if (id == 0x01u) { /* power management */
            uint16_t pmcsr = 0;
            (void)psre_pci_config_read16(d->bus, d->device, d->function, (uint8_t)(ptr + 4u), &pmcsr);
            if (pmcsr & 3u) {
                (void)psre_pci_config_write16(d->bus, d->device, d->function, (uint8_t)(ptr + 4u),
                                              (uint16_t)(pmcsr & ~3u));
                wait_ticks(2); /* 10 ms after D3 -> D0 */
                serial_write("[M077] network card woken from a power-saving state\n");
            }
            return;
        }
        ptr = (uint8_t)(next & 0xFCu);
    }
}

bool psre_nic_initialize(void) {
    const psre_pci_device_t *devs = psre_pci_get_devices();
    const psre_pci_stats_t *ps = psre_pci_get_stats();
    for (uint32_t i = 0; devs && ps && i < ps->stored; ++i) {
        const psre_pci_device_t *d = &devs[i];
        if (d->vendor_id != 0x10ECu) {
            continue;
        }
        psre_nic_kind_t kind = PSRE_NIC_NONE;
        if (d->device_id == 0x8168u || d->device_id == 0x8161u || d->device_id == 0x8169u) {
            kind = PSRE_NIC_RTL8168;
        } else if (d->device_id == 0x8139u) {
            kind = PSRE_NIC_RTL8139CP;
        }
        if (kind == PSRE_NIC_NONE) {
            continue;
        }
        st.present = true;
        st.vendor_id = d->vendor_id;
        st.device_id = d->device_id;
        st.bus = d->bus;
        st.device = d->device;
        st.function = d->function;
        uint64_t bar = 0;
        for (uint8_t b = 0; b < d->bar_count && !bar; ++b) {
            if (d->bars[b].kind == 2 && d->bars[b].address) { /* the first memory BAR: registers */
                bar = d->bars[b].address;
            }
        }
        if (!bar) {
            scopy(st.message, sizeof st.message, "the network card has no memory-mapped registers");
            serial_write("[M077] Realtek card without an MMIO BAR; skipped\n");
            return false;
        }
        pci_wake(d);
        if (!psre_pci_enable_mmio_busmaster(d->bus, d->device, d->function)) {
            scopy(st.message, sizeof st.message, "could not enable the network card on the PCI bus");
            return false;
        }
        mmio = (volatile uint8_t *)vmm_map_mmio(bar, 0x1000u);
        if (!mmio) {
            scopy(st.message, sizeof st.message, "could not map the network card's registers");
            return false;
        }
        psre_nic_regs_t r = {mmio_read, mmio_write, 0};
        bool ok = psre_nic_start(&r, kind, d->device_id);
        psre_nic_report();
        return ok;
    }
    scopy(st.message, sizeof st.message, "no supported network card (Realtek RTL8111/8168) found");
    return false;
}

/* ---- report ---------------------------------------------------------------------------------------------
 */
static void put_hex(uint32_t v, int digits) {
    static const char hex[] = "0123456789ABCDEF";
    char b[9];
    for (int i = 0; i < digits; ++i) {
        b[i] = hex[(v >> (4 * (digits - 1 - i))) & 15u];
    }
    b[digits] = 0;
    serial_write(b);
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

void psre_nic_report(void) {
    if (!st.present) {
        serial_write("[M077] Network card: ");
        serial_write(st.message[0] ? st.message : "none found");
        serial_write("\n");
        return;
    }
    serial_write("[M077] Network card: Realtek ");
    serial_write(st.chip);
    serial_write(" (PCI 10EC:");
    put_hex(st.device_id, 4);
    if (st.chip_xid) {
        serial_write(", version 0x");
        put_hex(st.chip_xid, 3);
    }
    serial_write(")\n[M077] MAC ");
    for (int i = 0; i < 6; ++i) {
        put_hex(st.mac[i], 2);
        if (i < 5) {
            serial_write_char(':');
        }
    }
    serial_write("  ");
    serial_write(st.message);
    if (st.link_up) {
        serial_write(", ");
        put_u64(st.speed_mbps);
        serial_write(st.full_duplex ? " Mbit/s full duplex" : " Mbit/s half duplex");
    }
    serial_write("\n[M077] sent ");
    put_u64(st.tx_packets);
    serial_write(" frames, received ");
    put_u64(st.rx_packets);
    serial_write(", errors ");
    put_u64(st.rx_errors + st.tx_errors);
    serial_write(", transmit timeouts ");
    put_u64(st.tx_timeouts);
    serial_write("\n");
}
