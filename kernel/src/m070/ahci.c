/* M070: polled, read-only AHCI (SATA) disk driver.
 *
 * Reference: Serial ATA AHCI 1.3.1 specification.
 * - Controllers are found in the M004 PCI inventory: class 01h / subclass 06h / prog-if 01h.
 * - ABAR (BAR5) is mapped uncached through vmm_map_mmio() (M013).
 * - Each disk port gets two contiguous physical pages below 4 GiB:
 *     page 0: command list (1 KiB, 32 slots) | received-FIS area (256 B) | command table (slot 0)
 *     page 1: 4 KiB DMA bounce buffer (up to 8 sectors per command)
 * - Only slot 0 is used; completion is polled, so no interrupt handler is installed.
 * - Commands issued: IDENTIFY DEVICE (ECh) and READ DMA EXT (25h). Nothing ever writes to a disk.
 */
#include <psre/m070/ahci.h>
#include <psre/m004/pci.h>
#include <psre/memory_map.h>
#include <psre/pmm.h>
#include <psre/serial.h>
#include <psre/vmm.h>
#include <stddef.h>
#include <stdint.h>

/* ---- HBA (generic host control) registers ---------------------------------------------------- */
#define HBA_CAP       0x00u
#define HBA_GHC       0x04u
#define HBA_IS        0x08u
#define HBA_PI        0x0Cu
#define HBA_VS        0x10u
#define HBA_CAP2      0x24u
#define HBA_BOHC      0x28u
#define HBA_PORT_BASE 0x100u
#define HBA_PORT_SIZE 0x80u
#define HBA_MAP_SIZE  (HBA_PORT_BASE + 32u * HBA_PORT_SIZE)

#define CAP_S64A (1u << 31)
#define CAP_SSS  (1u << 27)
#define GHC_AE   (1u << 31)
#define GHC_IE   (1u << 1)
#define CAP2_BOH (1u << 0)
#define BOHC_BOS (1u << 0)
#define BOHC_OOS (1u << 1)
#define BOHC_BB  (1u << 4)

/* ---- Port registers (offset from the port base) ---------------------------------------------- */
#define P_CLB  0x00u
#define P_CLBU 0x04u
#define P_FB   0x08u
#define P_FBU  0x0Cu
#define P_IS   0x10u
#define P_IE   0x14u
#define P_CMD  0x18u
#define P_TFD  0x20u
#define P_SIG  0x24u
#define P_SSTS 0x28u
#define P_SERR 0x30u
#define P_SACT 0x34u
#define P_CI   0x38u

#define CMD_ST   (1u << 0)
#define CMD_SUD  (1u << 1)
#define CMD_POD  (1u << 2)
#define CMD_FRE  (1u << 4)
#define CMD_FR   (1u << 14)
#define CMD_CR   (1u << 15)
#define PIS_TFES (1u << 30)
#define TFD_ERR  0x01u
#define TFD_DRQ  0x08u
#define TFD_BSY  0x80u

#define SIG_ATA   0x00000101u
#define SIG_ATAPI 0xEB140101u

#define ATA_CMD_IDENTIFY     0xECu
#define ATA_CMD_READ_DMA_EXT 0x25u
#define FIS_TYPE_REG_H2D     0x27u

#define DMA_LIMIT      0xFFFFFFFFULL /* keep all DMA below 4 GiB: valid with or without CAP.S64A */
#define PORT_DMA_PAGES 2u
#define OFF_CMD_LIST   0x000u
#define OFF_RX_FIS     0x400u
#define OFF_CMD_TABLE  0x500u /* 128-byte aligned */
#define OFF_BOUNCE     0x1000u

/* Timeouts are counted in ~1 us I/O-port delays so they also work with interrupts disabled. */
#define T_1MS     1000u
#define T_ENGINE  (500u * T_1MS)
#define T_LINK    (100u * T_1MS)
#define T_READY   (1000u * T_1MS)
#define T_COMMAND (5000u * T_1MS)
#define T_HANDOFF (2000u * T_1MS)

typedef struct __attribute__((packed)) {
    uint16_t flags; /* CFL[4:0] A W P R B C - PMP[15:12] */
    uint16_t prdtl;
    uint32_t prdbc;
    uint32_t ctba, ctbau;
    uint32_t reserved[4];
} ahci_cmd_header_t;

typedef struct __attribute__((packed)) {
    uint32_t dba, dbau, reserved, dbc_i;
} ahci_prdt_t;

typedef struct __attribute__((packed)) {
    uint8_t cfis[64];
    uint8_t acmd[16];
    uint8_t reserved[48];
    ahci_prdt_t prdt[1];
} ahci_cmd_table_t;

_Static_assert(sizeof(ahci_cmd_header_t) == 32, "AHCI command header must be 32 bytes");
_Static_assert(sizeof(ahci_cmd_table_t) == 0x90, "AHCI command table with one PRDT is 0x90 bytes");

typedef struct {
    bool active;
    uint8_t bus, device, function;
    uint16_t vendor_id, device_id;
    uint64_t abar_phys;
    volatile uint8_t *abar;
    uint32_t cap, pi, version;
} ahci_controller_t;

typedef struct {
    volatile uint8_t *regs; /* port register block */
    uint64_t dma_phys;
    uint8_t *dma_virt;
} ahci_port_t;

static ahci_controller_t controllers[PSRE_AHCI_MAX_CONTROLLERS];
static psre_ahci_disk_t disks[PSRE_AHCI_MAX_DISKS];
static ahci_port_t ports[PSRE_AHCI_MAX_DISKS];
static psre_ahci_stats_t stats;
static bool initialized;

/* ---- small helpers --------------------------------------------------------------------------- */
static inline void io_delay(void) {
    __asm__ volatile("outb %%al,$0x80" ::"a"(0) : "memory");
}

static inline uint32_t rd32(volatile uint8_t *base, uint32_t off) {
    return *(volatile uint32_t *)(base + off);
}

static inline void wr32(volatile uint8_t *base, uint32_t off, uint32_t v) {
    *(volatile uint32_t *)(base + off) = v;
}

static void zero(void *p, size_t n) {
    volatile uint8_t *b = p;
    while (n--) {
        *b++ = 0;
    }
}

static void copy(void *d, const void *s, size_t n) {
    uint8_t *dd = d;
    const uint8_t *ss = s;
    while (n--) {
        *dd++ = *ss++;
    }
}

/* Wait until (reg & mask) == want. */
static bool wait_reg(volatile uint8_t *base, uint32_t off, uint32_t mask, uint32_t want, uint32_t us) {
    for (uint32_t i = 0; i < us; ++i) {
        if ((rd32(base, off) & mask) == want) {
            return true;
        }
        io_delay();
    }
    return (rd32(base, off) & mask) == want;
}

static void put_dec(uint64_t x) {
    char b[21];
    unsigned n = 0;
    if (!x) {
        serial_write("0");
        return;
    }
    while (x && n < 20) {
        b[n++] = (char)('0' + x % 10);
        x /= 10;
    }
    while (n) {
        serial_write_char(b[--n]);
    }
}

static void put_hex(uint64_t v, unsigned digits) {
    static const char h[] = "0123456789ABCDEF";
    char b[17];
    if (digits > 16) {
        digits = 16;
    }
    for (unsigned i = 0; i < digits; ++i) {
        b[i] = h[(v >> ((digits - 1 - i) * 4)) & 15];
    }
    b[digits] = 0;
    serial_write(b);
}

/* ---- port engine control --------------------------------------------------------------------- */
static bool port_stop(volatile uint8_t *p) {
    uint32_t cmd = rd32(p, P_CMD);
    if (cmd & CMD_ST) {
        wr32(p, P_CMD, cmd & ~CMD_ST);
    }
    if (!wait_reg(p, P_CMD, CMD_CR, 0, T_ENGINE)) {
        return false;
    }
    cmd = rd32(p, P_CMD);
    if (cmd & CMD_FRE) {
        wr32(p, P_CMD, cmd & ~CMD_FRE);
    }
    return wait_reg(p, P_CMD, CMD_FR, 0, T_ENGINE);
}

static bool port_start(volatile uint8_t *p) {
    if (!wait_reg(p, P_CMD, CMD_CR, 0, T_ENGINE)) {
        return false;
    }
    wr32(p, P_CMD, rd32(p, P_CMD) | CMD_FRE);
    if (!wait_reg(p, P_TFD, TFD_BSY | TFD_DRQ, 0, T_READY)) {
        return false;
    }
    wr32(p, P_CMD, rd32(p, P_CMD) | CMD_ST);
    return true;
}

/* After a task-file error the port must be restarted before it accepts another command. */
static void port_recover(volatile uint8_t *p) {
    uint32_t cmd = rd32(p, P_CMD);
    wr32(p, P_CMD, cmd & ~CMD_ST);
    (void)wait_reg(p, P_CMD, CMD_CR, 0, T_ENGINE);
    wr32(p, P_SERR, 0xFFFFFFFFu);
    wr32(p, P_IS, 0xFFFFFFFFu);
    if (rd32(p, P_TFD) & (TFD_BSY | TFD_DRQ)) {
        /* Device still busy: let it settle; a COMRESET is deliberately not issued (read-only tool). */
        (void)wait_reg(p, P_TFD, TFD_BSY | TFD_DRQ, 0, T_READY);
    }
    if (!(rd32(p, P_TFD) & (TFD_BSY | TFD_DRQ))) {
        wr32(p, P_CMD, rd32(p, P_CMD) | CMD_ST);
    }
}

/* ---- command submission ---------------------------------------------------------------------- */
static bool port_issue(ahci_port_t *ap, uint8_t command, uint64_t lba, uint16_t count, uint32_t bytes) {
    volatile uint8_t *p = ap->regs;
    if (!bytes || bytes > 4096u) {
        return false;
    }
    if (!wait_reg(p, P_TFD, TFD_BSY | TFD_DRQ, 0, T_READY)) {
        port_recover(p);
        return false;
    }

    ahci_cmd_header_t *hdr = (ahci_cmd_header_t *)(ap->dma_virt + OFF_CMD_LIST);
    ahci_cmd_table_t *tbl = (ahci_cmd_table_t *)(ap->dma_virt + OFF_CMD_TABLE);
    uint64_t tbl_phys = ap->dma_phys + OFF_CMD_TABLE;
    uint64_t buf_phys = ap->dma_phys + OFF_BOUNCE;

    zero(hdr, sizeof *hdr);
    zero(tbl, sizeof *tbl);
    hdr->flags = (uint16_t)(5u); /* CFL = 5 dwords (20-byte H2D FIS); W=0 -> device-to-host */
    hdr->prdtl = 1;
    hdr->ctba = (uint32_t)tbl_phys;
    hdr->ctbau = (uint32_t)(tbl_phys >> 32);

    tbl->prdt[0].dba = (uint32_t)buf_phys;
    tbl->prdt[0].dbau = (uint32_t)(buf_phys >> 32);
    tbl->prdt[0].dbc_i = (bytes - 1u) & 0x3FFFFFu; /* byte count - 1; bit 0 must be 1 (even count) */

    uint8_t *f = tbl->cfis;
    f[0] = FIS_TYPE_REG_H2D;
    f[1] = 0x80; /* C = 1: this FIS carries a command */
    f[2] = command;
    f[3] = 0; /* features */
    f[4] = (uint8_t)lba;
    f[5] = (uint8_t)(lba >> 8);
    f[6] = (uint8_t)(lba >> 16);
    f[7] = (command == ATA_CMD_IDENTIFY) ? 0 : 0x40; /* device: LBA mode */
    f[8] = (uint8_t)(lba >> 24);
    f[9] = (uint8_t)(lba >> 32);
    f[10] = (uint8_t)(lba >> 40);
    f[11] = 0;
    f[12] = (uint8_t)count;
    f[13] = (uint8_t)(count >> 8);

    wr32(p, P_IS, 0xFFFFFFFFu);
    wr32(p, P_SERR, 0xFFFFFFFFu);
    __asm__ volatile("mfence" ::: "memory");
    wr32(p, P_CI, 1u);

    for (uint32_t i = 0; i < T_COMMAND; ++i) {
        if (rd32(p, P_IS) & PIS_TFES) {
            port_recover(p);
            return false;
        }
        if (!(rd32(p, P_CI) & 1u)) {
            break;
        }
        io_delay();
    }
    if (rd32(p, P_CI) & 1u) {
        port_recover(p);
        return false;
    }
    if ((rd32(p, P_IS) & PIS_TFES) || (rd32(p, P_TFD) & TFD_ERR)) {
        port_recover(p);
        return false;
    }
    __asm__ volatile("mfence" ::: "memory");
    return true;
}

static void ident_string(char *dst, const uint16_t *src) {
    for (unsigned i = 0; i < 20; ++i) {
        dst[2 * i] = (char)(src[i] >> 8);
        dst[2 * i + 1] = (char)src[i];
    }
    dst[40] = 0;
    for (int i = 39; i >= 0 && (dst[i] == ' ' || dst[i] == 0); --i) {
        dst[i] = 0;
    }
}

/* ---- port probing ---------------------------------------------------------------------------- */
static bool alloc_port_dma(ahci_port_t *ap) {
    uint64_t phys = pmm_alloc_contiguous_pages(PORT_DMA_PAGES, DMA_LIMIT);
    if (!phys) {
        return false;
    }
    uint64_t hhdm = memory_map_hhdm_offset();
    if (!hhdm || phys > UINT64_MAX - hhdm) {
        (void)pmm_free_contiguous_pages(phys, PORT_DMA_PAGES);
        return false;
    }
    ap->dma_phys = phys;
    ap->dma_virt = (uint8_t *)(uintptr_t)(hhdm + phys);
    zero(ap->dma_virt, PORT_DMA_PAGES * PSRE_PAGE_SIZE);
    return true;
}

static void free_port_dma(ahci_port_t *ap) {
    if (ap->dma_phys) {
        (void)pmm_free_contiguous_pages(ap->dma_phys, PORT_DMA_PAGES);
    }
    ap->dma_phys = 0;
    ap->dma_virt = 0;
}

static void probe_port(uint8_t ci, uint8_t port) {
    ahci_controller_t *c = &controllers[ci];
    volatile uint8_t *p = c->abar + HBA_PORT_BASE + (uint32_t)port * HBA_PORT_SIZE;

    /* Staggered spin-up controllers keep the link down until SUD is set. */
    if ((c->cap & CAP_SSS) && !(rd32(p, P_CMD) & CMD_SUD)) {
        wr32(p, P_CMD, rd32(p, P_CMD) | CMD_SUD | CMD_POD);
    }
    (void)wait_reg(p, P_SSTS, 0x0Fu, 0x03u, T_LINK);
    uint32_t ssts = rd32(p, P_SSTS);
    if ((ssts & 0x0Fu) != 3u || ((ssts >> 8) & 0x0Fu) != 1u) {
        return; /* no device / link not active */
    }
    ++stats.ports_linked;

    uint8_t slot = PSRE_AHCI_MAX_DISKS;
    for (uint8_t i = 0; i < PSRE_AHCI_MAX_DISKS; ++i) {
        if (!disks[i].present && !ports[i].regs) {
            slot = i;
            break;
        }
    }
    if (slot == PSRE_AHCI_MAX_DISKS) {
        serial_write("[M070] Disk table full; ignoring port ");
        put_dec(port);
        serial_write("\n");
        return;
    }
    ahci_port_t *ap = &ports[slot];

    if (!port_stop(p)) {
        ++stats.setup_failures;
        serial_write("[M070] Port engine did not stop\n");
        return;
    }
    if (!alloc_port_dma(ap)) {
        ++stats.setup_failures;
        serial_write("[M070] DMA allocation failed\n");
        return;
    }
    ap->regs = p;

    uint64_t clb = ap->dma_phys + OFF_CMD_LIST, fb = ap->dma_phys + OFF_RX_FIS;
    wr32(p, P_CLB, (uint32_t)clb);
    wr32(p, P_CLBU, (uint32_t)(clb >> 32));
    wr32(p, P_FB, (uint32_t)fb);
    wr32(p, P_FBU, (uint32_t)(fb >> 32));
    wr32(p, P_IE, 0); /* polled driver */
    wr32(p, P_SERR, 0xFFFFFFFFu);
    wr32(p, P_IS, 0xFFFFFFFFu);

    if (!port_start(p)) {
        ++stats.setup_failures;
        serial_write("[M070] Port ");
        put_dec(port);
        serial_write(" did not become ready\n");
        (void)port_stop(p);
        free_port_dma(ap);
        ap->regs = 0;
        return;
    }

    uint32_t sig = rd32(p, P_SIG);
    if (sig == SIG_ATAPI) {
        ++stats.atapi_skipped;
        goto release;
    }
    if (sig != SIG_ATA) {
        ++stats.other_skipped;
        serial_write("[M070] Port ");
        put_dec(port);
        serial_write(" signature 0x");
        put_hex(sig, 8);
        serial_write(" is not a SATA disk; skipped\n");
        goto release;
    }

    if (!port_issue(ap, ATA_CMD_IDENTIFY, 0, 0, 512)) {
        ++stats.setup_failures;
        serial_write("[M070] IDENTIFY failed on port ");
        put_dec(port);
        serial_write("\n");
        goto release;
    }
    {
        uint16_t id[256];
        copy(id, ap->dma_virt + OFF_BOUNCE, sizeof id);
        psre_ahci_disk_t *d = &disks[slot];
        d->controller = ci;
        d->port = port;
        d->capabilities = id[49];
        d->command_sets = ((uint32_t)id[83] << 16) | id[82];
        if (id[83] & (1u << 10)) {
            d->sectors =
                ((uint64_t)id[103] << 48) | ((uint64_t)id[102] << 32) | ((uint64_t)id[101] << 16) | id[100];
        }
        if (!d->sectors) {
            d->sectors = ((uint64_t)id[61] << 16) | id[60];
        }
        ident_string(d->model, &id[27]);

        /* Word 106: logical sector size. The FAT32 layer works in 512-byte sectors only. */
        uint16_t w106 = id[106];
        if ((w106 & 0xC000u) == 0x4000u && (w106 & (1u << 12))) {
            uint32_t words = ((uint32_t)id[118] << 16) | id[117];
            if (words != 256u) {
                serial_write("[M070] Port ");
                put_dec(port);
                serial_write(" uses ");
                put_dec((uint64_t)words * 2u);
                serial_write("-byte logical sectors (not supported yet); skipped\n");
                ++stats.other_skipped;
                zero(d, sizeof *d);
                goto release;
            }
        }
        if (!(id[83] & (1u << 10)) && d->sectors > 0x0FFFFFFFULL) {
            d->sectors = 0x0FFFFFFFULL;
        }
        if (!d->sectors) {
            zero(d, sizeof *d);
            ++stats.setup_failures;
            goto release;
        }
        d->present = true;
        ++stats.disks;
        return;
    }

release:
    (void)port_stop(p);
    free_port_dma(ap);
    ap->regs = 0;
}

/* ---- controller bring-up --------------------------------------------------------------------- */
static void bios_handoff(volatile uint8_t *abar) {
    if (!(rd32(abar, HBA_CAP2) & CAP2_BOH)) {
        return;
    }
    wr32(abar, HBA_BOHC, rd32(abar, HBA_BOHC) | BOHC_OOS);
    if (!wait_reg(abar, HBA_BOHC, BOHC_BOS, 0, 25u * T_1MS)) {
        (void)wait_reg(abar, HBA_BOHC, BOHC_BB | BOHC_BOS, 0, T_HANDOFF);
    }
    if (rd32(abar, HBA_BOHC) & BOHC_BOS) {
        serial_write("[M070] Warning: firmware kept AHCI ownership\n");
    }
}

static void init_controller(const psre_pci_device_t *pd) {
    if (stats.controllers >= PSRE_AHCI_MAX_CONTROLLERS) {
        return;
    }
    uint64_t abar_phys = 0;
    for (uint8_t b = 0; b < pd->bar_count; ++b) {
        if (pd->bars[b].index == 5 && pd->bars[b].kind == 2) {
            abar_phys = pd->bars[b].address;
        }
    }
    if (!abar_phys) {
        serial_write("[M070] AHCI controller has no BAR5 (ABAR); skipped\n");
        return;
    }

    if (!psre_pci_enable_mmio_busmaster(pd->bus, pd->device, pd->function)) {
        serial_write("[M070] Could not enable MMIO/bus-master; skipped\n");
        return;
    }
    volatile uint8_t *abar = (volatile uint8_t *)vmm_map_mmio(abar_phys, HBA_MAP_SIZE);
    if (!abar) {
        serial_write("[M070] ABAR mapping refused; skipped\n");
        return;
    }

    ahci_controller_t *c = &controllers[stats.controllers];
    c->active = true;
    c->bus = pd->bus;
    c->device = pd->device;
    c->function = pd->function;
    c->vendor_id = pd->vendor_id;
    c->device_id = pd->device_id;
    c->abar_phys = abar_phys;
    c->abar = abar;
    uint8_t ci = (uint8_t)stats.controllers++;

    bios_handoff(abar);
    wr32(abar, HBA_GHC, rd32(abar, HBA_GHC) | GHC_AE);
    wr32(abar, HBA_GHC, rd32(abar, HBA_GHC) & ~GHC_IE); /* polled: no HBA interrupts */
    c->cap = rd32(abar, HBA_CAP);
    c->pi = rd32(abar, HBA_PI);
    c->version = rd32(abar, HBA_VS);

    serial_write("[M070] AHCI ");
    put_hex(c->version >> 16, 1);
    serial_write(".");
    put_hex((c->version >> 8) & 0xFF, 1);
    put_hex(c->version & 0xFF, 1);
    serial_write(" controller ");
    put_hex(c->vendor_id, 4);
    serial_write(":");
    put_hex(c->device_id, 4);
    serial_write(" at PCI ");
    put_hex(c->bus, 2);
    serial_write(":");
    put_hex(c->device, 2);
    serial_write(".");
    put_hex(c->function, 1);
    serial_write(" ports=");
    put_dec(((c->cap >> 0) & 0x1Fu) + 1u);
    serial_write(" PI=0x");
    put_hex(c->pi, 8);
    serial_write("\n");

    for (uint8_t port = 0; port < 32; ++port) {
        if (!(c->pi & (1u << port))) {
            continue;
        }
        ++stats.ports_implemented;
        probe_port(ci, port);
    }
    wr32(abar, HBA_IS, 0xFFFFFFFFu);
}

uint32_t psre_ahci_initialize(void) {
    if (initialized) {
        return stats.disks;
    }
    initialized = true;
    zero(controllers, sizeof controllers);
    zero(disks, sizeof disks);
    zero(ports, sizeof ports);
    zero(&stats, sizeof stats);

    const psre_pci_device_t *devs = psre_pci_get_devices();
    const psre_pci_stats_t *ps = psre_pci_get_stats();
    if (!devs || !ps) {
        return 0;
    }
    for (uint32_t i = 0; i < ps->stored && i < PSRE_PCI_MAX_DEVICES; ++i) {
        const psre_pci_device_t *d = &devs[i];
        if (d->class_code == 0x01 && d->subclass == 0x06 && d->prog_if == 0x01) {
            init_controller(d);
        }
    }
    return stats.disks;
}

const psre_ahci_disk_t *psre_ahci_get_disk(uint8_t i) {
    return (i < PSRE_AHCI_MAX_DISKS && disks[i].present) ? &disks[i] : 0;
}

const psre_ahci_stats_t *psre_ahci_get_stats(void) {
    return &stats;
}

bool psre_ahci_read_sectors(uint8_t i, uint64_t lba, uint32_t count, void *buffer) {
    if (i >= PSRE_AHCI_MAX_DISKS || !disks[i].present || !buffer) {
        return false;
    }
    if (!count || count > PSRE_AHCI_MAX_READ_SECTORS) {
        return false;
    }
    if (lba >= disks[i].sectors || count > disks[i].sectors - lba) {
        return false;
    }
    if (lba + count > (1ULL << 48)) {
        return false;
    }
    if (!port_issue(&ports[i], ATA_CMD_READ_DMA_EXT, lba, (uint16_t)count, count * 512u)) {
        ++stats.read_errors;
        return false;
    }
    copy(buffer, ports[i].dma_virt + OFF_BOUNCE, count * 512u);
    ++stats.reads_ok;
    return true;
}

void psre_ahci_report(void) {
    serial_write("\n--- PSRE AHCI / SATA ---\n");
    for (uint32_t c = 0; c < stats.controllers; ++c) {
        serial_write("[AHCI] controller=");
        put_dec(c);
        serial_write(" PCI ");
        put_hex(controllers[c].bus, 2);
        serial_write(":");
        put_hex(controllers[c].device, 2);
        serial_write(".");
        put_hex(controllers[c].function, 1);
        serial_write(" PI=0x");
        put_hex(controllers[c].pi, 8);
        serial_write("\n");
    }
    for (uint8_t i = 0; i < PSRE_AHCI_MAX_DISKS; ++i) {
        if (!disks[i].present) {
            continue;
        }
        serial_write("[SATA] disk=");
        put_dec(i);
        serial_write(" port=");
        put_dec(disks[i].port);
        serial_write(" model=");
        serial_write(disks[i].model);
        serial_write(" sectors=");
        put_dec(disks[i].sectors);
        serial_write(" capacity MiB=");
        put_dec(disks[i].sectors / 2048u);
        serial_write("\n");
    }
    serial_write("[M070] controllers=");
    put_dec(stats.controllers);
    serial_write(" ports=");
    put_dec(stats.ports_implemented);
    serial_write(" linked=");
    put_dec(stats.ports_linked);
    serial_write(" disks=");
    put_dec(stats.disks);
    serial_write(" atapi_skipped=");
    put_dec(stats.atapi_skipped);
    serial_write(" reads_ok=");
    put_dec(stats.reads_ok);
    serial_write(" read_errors=");
    put_dec(stats.read_errors);
    serial_write("\n------------------------\n");
}
