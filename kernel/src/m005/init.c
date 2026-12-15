#include <psre/m005/m005.h>
#include <psre/m005/storage.h>
#include <psre/m070/ahci.h>
#include <psre/m005/fat32.h>
#include <psre/m071/volumes.h>
#include <psre/serial.h>
#include <stdint.h>

static void write_dec(uint64_t x) {
    char b[21];
    unsigned n = 0;
    do {
        b[n++] = (char)('0' + x % 10u);
        x /= 10u;
    } while (x && n < sizeof(b));
    while (n) {
        serial_write_char(b[--n]);
    }
}

static void check_readable(uint8_t dev) {
    uint8_t s[512] __attribute__((aligned(16)));
    if (!psre_ata_read_sector(dev, 0, s)) {
        serial_write("[M005] Sector-zero read failed\n");
        return;
    }
    psre_storage_record_readable();
}

/* Reports every FAT32 and NTFS volume found by the M071 scanner (whole disk, MBR, MBR logical, GPT). */
static void report_volumes(void) {
    static psre_volume_t volumes[PSRE_VOLUMES_MAX];
    uint32_t count = psre_volumes_scan(false, volumes, PSRE_VOLUMES_MAX);
    for (uint32_t i = 0; i < count; ++i) {
        const psre_volume_t *v = &volumes[i];
        if (v->fs == PSRE_VOLUME_FAT32) {
            psre_fat32_volume_t fv = {0};
            if (psre_fat32_probe(v->device, v->lba, &fv)) {
                psre_storage_record_fat32();
                psre_fat32_report(&fv);
            }
            continue;
        }
        psre_storage_record_ntfs();
        serial_write("[M005] NTFS volume: device ");
        write_dec(v->device);
        serial_write(", ");
        serial_write(psre_volume_scheme_name(v->scheme));
        if (v->partition) {
            serial_write(" partition ");
            write_dec(v->partition);
        }
        serial_write(", LBA ");
        write_dec(v->lba);
        serial_write(", ");
        write_dec(v->sectors / 2048u);
        serial_write(" MiB\n");
    }
}

void psre_m005_initialize(void) {
    serial_write("\n=== PSRE M005 STORAGE SUBSYSTEM ===\n");
    if (!psre_storage_detect_all()) {
        serial_write(
            "[WARN] No IDE (ATA PIO) or SATA (AHCI) disks detected. NVMe/ATAPI are not implemented yet.\n");
        psre_storage_report();
        return;
    }
    const psre_ata_device_t *d = psre_storage_get_devices();
    for (uint8_t i = 0; i < PSRE_STORAGE_MAX_DEVICES; i++) {
        if (d[i].present) {
            check_readable(i);
        }
    }
    report_volumes();
    psre_storage_report();
    psre_ahci_report();
    serial_write("[M005] Read-only storage discovery complete\n");
}
