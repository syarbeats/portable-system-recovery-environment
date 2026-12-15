/* M071: read-only partition scanner for FAT32 and NTFS volumes (whole disk, MBR, MBR logical, GPT). */
#include <psre/m071/volumes.h>
#include <psre/m071/ntfs.h>
#include <psre/m005/fat32.h>
#include <psre/m005/storage.h>
#include <psre/m047/block.h>

#define SECTOR_SIZE     512u
#define MAX_EBR_CHAIN   32u
#define MAX_GPT_ENTRIES 128u

/* GPT partition type GUID of the EFI System Partition, as stored on disk
 * (C12A7328-F81F-11D2-BA4B-00A0C93EC93B). */
static const uint8_t esp_guid[16] = {0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11,
                                     0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B};
/* Windows Recovery Environment partition type (DE94BBA4-06D1-4D40-A16A-BFD50179D6AC). */
static const uint8_t winre_guid[16] = {0xA4, 0xBB, 0x94, 0xDE, 0xD1, 0x06, 0x40, 0x4D,
                                       0xA1, 0x6A, 0xBF, 0xD5, 0x01, 0x79, 0xD6, 0xAC};

typedef struct {
    bool usb;
    uint8_t device;
    uint64_t disk_sectors;
    psre_volume_t *out;
    uint32_t capacity;
    uint32_t count;
} scan_t;

static uint8_t sector[SECTOR_SIZE] __attribute__((aligned(16)));
static uint8_t table[SECTOR_SIZE] __attribute__((aligned(16)));

static uint32_t rd32(const uint8_t *p) {
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd64(const uint8_t *p) {
    return (uint64_t)rd32(p) | ((uint64_t)rd32(p + 4) << 32);
}

static bool read_disk(const scan_t *s, uint64_t lba, uint8_t *buf) {
    if (lba >= s->disk_sectors) {
        return false;
    }
    if (s->usb) {
        return psre_m047_read_sectors(lba, 1, buf);
    }
    return psre_ata_read_sector(s->device, lba, buf);
}

static bool probe_fat32(const scan_t *s, uint64_t lba) {
    psre_fat32_volume_t v;
    return s->usb ? psre_fat32_probe_usb(lba, &v) : psre_fat32_probe(s->device, lba, &v);
}

static void add(scan_t *s, uint8_t fs, uint8_t scheme, uint8_t partition, uint64_t lba, uint64_t sectors,
                bool esp, bool recovery) {
    if (s->count >= s->capacity) {
        return;
    }
    psre_volume_t *v = &s->out[s->count++];
    v->fs = fs;
    v->scheme = scheme;
    v->usb = s->usb;
    v->efi_system = esp;
    v->recovery = recovery;
    v->device = s->device;
    v->partition = partition;
    v->lba = lba;
    v->sectors = sectors;
}

/* Looks at the boot sector of one partition and records it if it holds FAT32 or NTFS. */
static void probe_partition(scan_t *s, uint8_t scheme, uint8_t partition, uint64_t lba, uint64_t sectors,
                            bool esp, bool recovery) {
    if (!lba || lba >= s->disk_sectors || !sectors) {
        return;
    }
    if (sectors > s->disk_sectors - lba) {
        sectors = s->disk_sectors - lba; /* partition table larger than the disk: clamp */
    }
    if (probe_fat32(s, lba)) {
        add(s, PSRE_VOLUME_FAT32, scheme, partition, lba, sectors, esp, recovery);
        return;
    }
    psre_ntfs_volume_t nv;
    if (read_disk(s, lba, sector) && psre_ntfs_check_boot(sector, &nv)) {
        add(s, PSRE_VOLUME_NTFS, scheme, partition, lba, sectors, esp, recovery);
    }
}

static bool is_extended(uint8_t type) {
    return type == 0x05u || type == 0x0Fu || type == 0x85u;
}

static void scan_gpt(scan_t *s) {
    if (!read_disk(s, 1, table) || table[0] != 'E' || table[1] != 'F' || table[2] != 'I' || table[3] != ' ' ||
        table[4] != 'P' || table[5] != 'A' || table[6] != 'R' || table[7] != 'T') {
        return;
    }
    uint64_t entries_lba = rd64(table + 0x48);
    uint32_t entry_count = rd32(table + 0x50);
    uint32_t entry_size = rd32(table + 0x54);
    if (entry_size < 128u || entry_size > SECTOR_SIZE || (SECTOR_SIZE % entry_size) != 0) {
        return;
    }
    if (entry_count > MAX_GPT_ENTRIES) {
        entry_count = MAX_GPT_ENTRIES;
    }
    uint32_t per_sector = SECTOR_SIZE / entry_size;
    uint64_t loaded = UINT64_MAX;
    for (uint32_t i = 0; i < entry_count; ++i) {
        uint64_t lba = entries_lba + i / per_sector;
        if (lba != loaded) {
            if (!read_disk(s, lba, table)) {
                return;
            }
            loaded = lba;
        }
        const uint8_t *e = table + (i % per_sector) * entry_size;
        bool used = false;
        bool esp = true;
        bool recovery = true;
        for (unsigned k = 0; k < 16; ++k) {
            used = used || e[k] != 0;
            esp = esp && e[k] == esp_guid[k];
            recovery = recovery && e[k] == winre_guid[k];
        }
        uint64_t first = rd64(e + 0x20);
        uint64_t last = rd64(e + 0x28);
        if (!used || last < first) {
            continue;
        }
        /* probe_partition reuses "sector", not "table", so the entry array stays loaded. */
        probe_partition(s, PSRE_SCHEME_GPT, (uint8_t)(i + 1u), first, last - first + 1u, esp, recovery);
    }
}

static void scan_ebr_chain(scan_t *s, uint64_t extended_lba, uint64_t extended_sectors,
                           uint8_t *next_number) {
    uint64_t ebr = extended_lba;
    for (uint32_t step = 0; step < MAX_EBR_CHAIN; ++step) {
        if (!read_disk(s, ebr, table) || table[510] != 0x55 || table[511] != 0xAA) {
            return;
        }
        const uint8_t *logical = table + 446;
        const uint8_t *link = table + 462;
        uint64_t next = rd32(link + 8);
        uint8_t link_type = link[4];
        uint64_t part_lba = ebr + rd32(logical + 8);
        uint64_t part_sectors = rd32(logical + 12);
        if (logical[4] && rd32(logical + 8)) {
            probe_partition(s, PSRE_SCHEME_MBR_LOGICAL, (*next_number)++, part_lba, part_sectors, false,
                            logical[4] == 0x27u);
            if (!read_disk(s, ebr, table)) { /* probe_partition may have reused the sector buffer */
                return;
            }
        }
        if (!is_extended(link_type) || !next || next >= extended_sectors) {
            return;
        }
        uint64_t following = extended_lba + next;
        if (following <= ebr) {
            return; /* chain must move forward: protects against loops */
        }
        ebr = following;
    }
}

static void scan_disk(scan_t *s) {
    if (probe_fat32(s, 0)) {
        add(s, PSRE_VOLUME_FAT32, PSRE_SCHEME_WHOLE_DISK, 0, 0, s->disk_sectors, false, false);
        return;
    }
    if (!read_disk(s, 0, table)) {
        return;
    }
    psre_ntfs_volume_t nv;
    if (psre_ntfs_check_boot(table, &nv)) {
        uint64_t size = nv.total_sectors + 1u;
        add(s, PSRE_VOLUME_NTFS, PSRE_SCHEME_WHOLE_DISK, 0, 0,
            size < s->disk_sectors ? size : s->disk_sectors, false, false);
        return;
    }
    if (table[510] != 0x55 || table[511] != 0xAA) {
        return;
    }
    uint8_t types[4];
    uint64_t starts[4], sizes[4];
    for (unsigned p = 0; p < 4; ++p) {
        const uint8_t *e = table + 446 + p * 16;
        types[p] = e[4];
        starts[p] = rd32(e + 8);
        sizes[p] = rd32(e + 12);
    }
    for (unsigned p = 0; p < 4; ++p) {
        if (types[p] == 0xEEu) {
            scan_gpt(s); /* protective MBR: the real table is GPT */
            return;
        }
    }
    uint8_t logical_number = 5; /* Linux/Windows convention: logical partitions are numbered from 5 */
    for (unsigned p = 0; p < 4; ++p) {
        if (!types[p] || !starts[p]) {
            continue;
        }
        if (is_extended(types[p])) {
            scan_ebr_chain(s, starts[p], sizes[p], &logical_number);
        } else {
            probe_partition(s, PSRE_SCHEME_MBR, (uint8_t)(p + 1u), starts[p], sizes[p], false,
                            types[p] == 0x27u);
        }
    }
}

uint32_t psre_volumes_scan(bool usb, psre_volume_t *out, uint32_t capacity) {
    scan_t s;
    s.usb = usb;
    s.out = out;
    s.capacity = out ? capacity : 0;
    s.count = 0;
    if (usb) {
        const psre_m047_status_t *u = psre_m047_get_status();
        if (!u || !u->ready || u->block_size != SECTOR_SIZE) {
            return 0;
        }
        s.device = 0;
        s.disk_sectors = u->sectors;
        scan_disk(&s);
        return s.count;
    }
    const psre_ata_device_t *ds = psre_storage_get_devices();
    for (uint8_t d = 0; d < PSRE_STORAGE_MAX_DEVICES; ++d) {
        if (!ds[d].present) {
            continue;
        }
        s.device = d;
        s.disk_sectors = ds[d].sectors;
        scan_disk(&s);
    }
    return s.count;
}

uint32_t psre_volumes_preferred(const psre_volume_t *v, uint32_t count) {
    uint32_t best = UINT32_MAX;
    uint32_t largest = 0;
    for (uint32_t i = 0; i < count; ++i) {
        if (v[i].sectors > v[largest].sectors) {
            largest = i;
        }
        if (!v[i].efi_system && !v[i].recovery && (best == UINT32_MAX || v[i].sectors > v[best].sectors)) {
            best = i; /* on a tie the earlier volume stays */
        }
    }
    return best != UINT32_MAX ? best : largest;
}

const char *psre_volume_fs_name(uint8_t fs) {
    return fs == PSRE_VOLUME_NTFS ? "NTFS" : (fs == PSRE_VOLUME_FAT32 ? "FAT32" : "?");
}

const char *psre_volume_scheme_name(uint8_t scheme) {
    switch (scheme) {
        case PSRE_SCHEME_WHOLE_DISK:
            return "whole disk";
        case PSRE_SCHEME_MBR:
            return "MBR";
        case PSRE_SCHEME_MBR_LOGICAL:
            return "MBR logical";
        case PSRE_SCHEME_GPT:
            return "GPT";
        default:
            return "?";
    }
}
