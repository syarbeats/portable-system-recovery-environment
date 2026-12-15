/*
 * M071 integration test: the real M006/M007/M008 file layer (kernel/src/m006/fat32_fs.c), the M071 partition
 * scanner and NTFS engine, and the M005 FAT32 probe, with only the hardware stubbed out.
 *
 * Disks are assembled in memory from the committed images:
 *   SATA disk (slot 4): GPT = Windows Recovery (NTFS 64k) + EFI System (FAT32) + basic data (NTFS 4k)
 *   IDE disk  (slot 0): MBR = FAT32 primary + extended partition holding a logical NTFS (64k) volume
 *   USB disk          : whole-disk NTFS (64k), no partition table
 *
 *   test_fs_integration NTFS_4K NTFS_64K FAT32 MANIFEST_4K MANIFEST_64K
 */
#include <psre/m005/storage.h>
#include <psre/m006/fs.h>
#include <psre/m047/block.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---- hardware and kernel-service stubs -------------------------------------------------------------------
 */
typedef struct {
    uint8_t *data;
    uint64_t sectors;
} disk_t;

static disk_t ata[PSRE_STORAGE_MAX_DEVICES];
static disk_t usb;
static psre_ata_device_t devices[PSRE_STORAGE_MAX_DEVICES];
static psre_m047_status_t usb_status;

const psre_ata_device_t *psre_storage_get_devices(void) {
    return devices;
}

bool psre_ata_read_sector(uint8_t index, uint64_t lba, void *buffer) {
    if (index >= PSRE_STORAGE_MAX_DEVICES || !devices[index].present || lba >= ata[index].sectors) {
        return false;
    }
    memcpy(buffer, ata[index].data + lba * 512u, 512u);
    return true;
}

const psre_m047_status_t *psre_m047_get_status(void) {
    return &usb_status;
}

bool psre_m047_read_sectors(uint64_t lba, uint32_t count, void *buffer) {
    if (!usb_status.ready || lba + count > usb.sectors) {
        return false;
    }
    memcpy(buffer, usb.data + lba * 512u, count * 512u);
    return true;
}

static char out[1 << 22];
static size_t out_len;

void serial_write(const char *s) {
    while (*s && out_len + 1 < sizeof out) {
        out[out_len++] = *s++;
    }
    out[out_len] = 0;
}

void serial_write_char(char c) {
    char s[2] = {c, 0};
    serial_write(s);
}

void *kmalloc(size_t n) {
    return malloc(n);
}

void kfree(void *p) {
    free(p);
}

size_t heap_get_free_bytes(void) {
    return 1u << 24;
}

/* ---- helpers ----------------------------------------------------------------------------------------------
 */
static int failures;
#define CHECK(cond)                                                                                     \
    do {                                                                                                \
        if (!(cond)) {                                                                                  \
            fprintf(stderr, "CHECK failed at line %d: %s\n--- shell output ---\n%s\n", __LINE__, #cond, \
                    out);                                                                               \
            ++failures;                                                                                 \
        }                                                                                               \
    } while (0)

static void clear_output(void) {
    out_len = 0;
    out[0] = 0;
}

static uint8_t *load(const char *path, uint64_t *size) {
    FILE *f = fopen(path, "rb");
    if (!f) {
        perror(path);
        exit(2);
    }
    fseek(f, 0, SEEK_END);
    *size = (uint64_t)ftell(f);
    fseek(f, 0, SEEK_SET);
    uint8_t *p = malloc(*size);
    if (fread(p, 1, *size, f) != *size) {
        exit(2);
    }
    fclose(f);
    return p;
}

static void put32(uint8_t *p, uint32_t v) {
    for (int i = 0; i < 4; ++i) {
        p[i] = (uint8_t)(v >> (8 * i));
    }
}

static void put64(uint8_t *p, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        p[i] = (uint8_t)(v >> (8 * i));
    }
}

static void mbr_entry(uint8_t *sector, int slot, uint8_t type, uint32_t start, uint32_t size) {
    uint8_t *e = sector + 446 + slot * 16;
    e[4] = type;
    put32(e + 8, start);
    put32(e + 12, size);
    sector[510] = 0x55;
    sector[511] = 0xAA;
}

static void gpt_entry(uint8_t *disk, int index, const uint8_t guid[16], uint64_t first, uint64_t last) {
    uint8_t *e = disk + 2 * 512 + index * 128;
    memcpy(e, guid, 16);
    e[16] = (uint8_t)(index + 1); /* unique partition GUID: any non-zero value */
    put64(e + 0x20, first);
    put64(e + 0x28, last);
}

static void place(disk_t *d, uint64_t lba, const uint8_t *image, uint64_t size) {
    memcpy(d->data + lba * 512u, image, size);
}

static void attach(int slot, uint64_t sectors) {
    ata[slot].sectors = sectors;
    ata[slot].data = calloc(sectors, 512);
    devices[slot].present = true;
    devices[slot].sectors = sectors;
}

static void detach_all(void) {
    for (int i = 0; i < (int)PSRE_STORAGE_MAX_DEVICES; ++i) {
        free(ata[i].data);
        ata[i].data = NULL;
        ata[i].sectors = 0;
        memset(&devices[i], 0, sizeof devices[i]);
    }
}

static bool find_entry(const psre_m007_dir_entry_t *e, uint32_t n, const char *name,
                       psre_m007_dir_entry_t *hit) {
    for (uint32_t i = 0; i < n; ++i) {
        if (strcmp(e[i].name, name) == 0) {
            *hit = e[i];
            return true;
        }
    }
    return false;
}

/* Runs "crc32 PATH" through the shell layer for every file in a manifest and compares the result. */
static void verify_manifest_crcs(const char *manifest, const char *label) {
    FILE *f = fopen(manifest, "r");
    if (!f) {
        perror(manifest);
        exit(2);
    }
    char line[1024];
    int files = 0, bad = 0;
    while (fgets(line, sizeof line, f)) {
        if (line[0] != 'F') {
            continue;
        }
        line[strcspn(line, "\n")] = 0;
        char *crc = strrchr(line, ' ');
        *crc++ = 0;
        char *size = strrchr(line, ' ');
        *size = 0;
        const char *path = line + 2;
        clear_output();
        char expect[32];
        snprintf(expect, sizeof expect, "CRC32: 0x%s\n", crc);
        if (!psre_m007_crc32(path) || strcmp(out, expect) != 0) {
            if (bad++ < 5) {
                fprintf(stderr, "crc32 %s: expected %s got %s", path, expect, out);
            }
        }
        ++files;
    }
    fclose(f);
    printf("%s: crc32 of %d files through the shell layer, %d mismatches\n", label, files, bad);
    CHECK(files > 0 && bad == 0);
}

/* ---- the scenarios ----------------------------------------------------------------------------------------
 */
static const uint8_t esp_guid[16] = {0x28, 0x73, 0x2A, 0xC1, 0x1F, 0xF8, 0xD2, 0x11,
                                     0xBA, 0x4B, 0x00, 0xA0, 0xC9, 0x3E, 0xC9, 0x3B};
static const uint8_t winre_guid[16] = {0xA4, 0xBB, 0x94, 0xDE, 0xD1, 0x06, 0x40, 0x4D,
                                       0xA1, 0x6A, 0xBF, 0xD5, 0x01, 0x79, 0xD6, 0xAC};
static const uint8_t data_guid[16] = {0xA2, 0xA0, 0xD0, 0xEB, 0xE5, 0xB9, 0x33, 0x44,
                                      0x87, 0xC0, 0x68, 0xB6, 0xB7, 0x26, 0x99, 0xC7};

static uint8_t *ntfs4k, *ntfs64k, *fat32;
static uint64_t ntfs4k_size, ntfs64k_size, fat32_size;
static psre_m007_dir_entry_t entries[PSRE_M007_MAX_DIRECTORY_ENTRIES];

static void gpt_windows_layout(const char *manifest_4k) {
    /* LBA 2048: recovery (64k NTFS) | ESP (FAT32) | C: (4k NTFS, partition larger than the file system) */
    uint64_t recovery = 2048, esp = recovery + ntfs64k_size / 512u, data = esp + fat32_size / 512u;
    uint64_t data_sectors = 2u * ntfs4k_size / 512u;
    attach(4, data + data_sectors + 64u);
    uint8_t *d = ata[4].data;
    mbr_entry(d, 0, 0xEE, 1, 0xFFFFFFFFu);
    memcpy(d + 512, "EFI PART", 8);
    put64(d + 512 + 0x48, 2);
    put32(d + 512 + 0x50, 128);
    put32(d + 512 + 0x54, 128);
    gpt_entry(d, 0, winre_guid, recovery, esp - 1);
    gpt_entry(d, 1, esp_guid, esp, data - 1);
    gpt_entry(d, 2, data_guid, data, data + data_sectors - 1);
    place(&ata[4], recovery, ntfs64k, ntfs64k_size);
    place(&ata[4], esp, fat32, fat32_size);
    place(&ata[4], data, ntfs4k, ntfs4k_size);

    clear_output();
    psre_fs_list_volumes();
    CHECK(strstr(out, "Windows Recovery") && strstr(out, "EFI System Partition"));
    CHECK(strstr(out, "3   NTFS") && strstr(strstr(out, "3   NTFS"), "<- default"));

    /* Default mount picks C: (largest data volume), not the recovery or EFI partition. */
    clear_output();
    CHECK(psre_fat32_mount_first());
    CHECK(strstr(out, "NTFS mounted read-only: device 4") && strstr(out, "label 'PSRE-NTFS-4k'"));
    CHECK(strcmp(psre_fs_mounted_type_name(), "NTFS") == 0);
    CHECK(psre_fat32_get_mounted() == NULL); /* FAT32 details are not offered for NTFS */
    CHECK(psre_fat32_is_mounted());

    /* The File Explorer path: psre_m007_read_dir. */
    uint32_t count = 0, total = 0;
    psre_m007_dir_entry_t hit;
    CHECK(psre_m007_read_dir("/", entries, PSRE_M007_MAX_DIRECTORY_ENTRIES, &count, &total));
    CHECK(count == total && total == 12);
    CHECK(find_entry(entries, count, "Long File Name With Spaces.txt", &hit) && hit.size == 500 &&
          !(hit.attributes & 0x10));
    CHECK(find_entry(entries, count, "Documents", &hit) && (hit.attributes & 0x10));
    CHECK(find_entry(entries, count, "hidden.txt", &hit) && (hit.attributes & 0x02));
    CHECK(find_entry(entries, count, "?n?c?d?-?\?-?.txt", &hit) && hit.size == 13);
    CHECK(psre_m007_read_dir("/Photos", entries, PSRE_M007_MAX_DIRECTORY_ENTRIES, &count, &total));
    CHECK(count == PSRE_M007_MAX_DIRECTORY_ENTRIES && total == 3000);
    CHECK(strcmp(entries[0].name, "IMG_00000.jpg") == 0 && strcmp(entries[63].name, "IMG_00063.jpg") == 0);
    CHECK(!psre_m007_read_dir("/README.TXT", entries, 8, &count, &total));

    /* Working directory: cd, relative paths, "..". */
    CHECK(psre_m007_change_dir("/Documents/Sub"));
    CHECK(strcmp(psre_m007_get_cwd(), "/Documents/Sub") == 0);
    CHECK(psre_m007_read_dir("", entries, 8, &count, &total) && total == 1 &&
          strcmp(entries[0].name, "Deep") == 0);
    CHECK(psre_m007_read_dir("Deep/Deeper", entries, 8, &count, &total) && total == 1);
    CHECK(psre_m007_change_dir(".."));
    CHECK(strcmp(psre_m007_get_cwd(), "/Documents") == 0);
    clear_output();
    CHECK(psre_m007_cat_path("Sub/Deep/Deeper/nested.txt") && strstr(out, "nested file at depth 4"));
    CHECK(psre_m007_change_dir("../.."));
    CHECK(strcmp(psre_m007_get_cwd(), "/") == 0);
    clear_output();
    CHECK(!psre_m007_change_dir("/README.TXT") && strstr(out, "Directory not found"));
    clear_output();
    CHECK(!psre_m007_cat_path("/Documents") && strstr(out, "directory, not a file"));
    clear_output();
    CHECK(!psre_m007_cat_path("/missing.txt") && strstr(out, "name not found"));
    clear_output();
    CHECK(psre_m007_stat("/sparse.bin") && strstr(out, "Size: 20971521") && strstr(out, "sparse"));
    clear_output();
    CHECK(psre_m007_stat("/Compressed/log.txt") && strstr(out, "compressed"));
    clear_output();
    CHECK(psre_m007_stat("/") && strstr(out, "Type: Directory") && strstr(out, "MFT record: 5"));
    clear_output();
    CHECK(psre_m007_list_dir("/Compressed") && strstr(out, "FILE  513000  log.txt"));

    /* RAM recovery workspace and queue. */
    clear_output();
    CHECK(psre_m008_recover("/Long File Name With Spaces.txt") && strstr(out, "Bytes=500 CRC32=0xAB58B714"));
    clear_output();
    CHECK(!psre_m008_recover("/big.bin") && strstr(out, "128 KiB"));
    clear_output();
    CHECK(psre_m009_queue_add("/README.TXT") && psre_m009_queue_add("/Compressed/tiny.txt"));
    uint32_t queued = 0, used = 0;
    CHECK(psre_m009_queue_get_info(&queued, &used) && queued == 2 && used == 53);
    psre_m009_queue_clear();
    psre_m008_clear();

    verify_manifest_crcs(manifest_4k, "GPT / NTFS 4k");

    /* Switch to the EFI System Partition (FAT32) and back. */
    clear_output();
    CHECK(psre_fs_mount_volume_number(2) && strstr(out, "FAT32 mounted read-only: device 4"));
    CHECK(strcmp(psre_fs_mounted_type_name(), "FAT32") == 0 && psre_fat32_get_mounted() != NULL);
    CHECK(psre_m007_read_dir("/", entries, 8, &count, &total) &&
          find_entry(entries, count, "BOOT.TXT", &hit));
    clear_output();
    CHECK(psre_m007_crc32("/EFI/BOOT.TXT") && strstr(out, "CRC32: 0x"));
    CHECK(psre_m007_change_dir("/EFI") && strcmp(psre_m007_get_cwd(), "/EFI") == 0);
    clear_output();
    CHECK(psre_fs_mount_volume_number(1) && strstr(out, "label 'PSRE-NTFS-64k'"));
    CHECK(strcmp(psre_m007_get_cwd(), "/") == 0); /* working directory reset by the new mount */
    clear_output();
    CHECK(!psre_fs_mount_volume_number(9) && strstr(out, "No such volume"));
    detach_all();
}

static void mbr_logical_layout(const char *manifest_64k) {
    uint64_t fat = 2048, ext = fat + fat32_size / 512u, logical = ext + 2048;
    uint64_t ext_size = 2048 + ntfs64k_size / 512u + 2048;
    attach(0, ext + ext_size + 16);
    uint8_t *d = ata[0].data;
    mbr_entry(d, 0, 0x0C, (uint32_t)fat, (uint32_t)(fat32_size / 512u));
    mbr_entry(d, 1, 0x05, (uint32_t)ext, (uint32_t)ext_size);
    mbr_entry(d + ext * 512u, 0, 0x07, 2048, (uint32_t)(ntfs64k_size / 512u)); /* EBR: first logical */
    place(&ata[0], fat, fat32, fat32_size);
    place(&ata[0], logical, ntfs64k, ntfs64k_size);

    clear_output();
    psre_fs_list_volumes();
    CHECK(strstr(out, "MBR #1") && strstr(out, "MBR logical #5"));
    clear_output();
    CHECK(psre_fat32_mount_first() && strstr(out, "FAT32 mounted")); /* the 34 MiB FAT32 is the largest */
    clear_output();
    char where[96];
    snprintf(where, sizeof where, "NTFS mounted read-only: device 0, partition LBA %llu,",
             (unsigned long long)logical);
    CHECK(psre_fs_mount_volume_number(2) && strstr(out, where));
    CHECK(strcmp(psre_fs_mounted_type_name(), "NTFS") == 0);
    verify_manifest_crcs(manifest_64k, "MBR logical / NTFS 64k");
    detach_all();
}

static void usb_whole_disk(void) {
    usb.data = ntfs64k;
    usb.sectors = ntfs64k_size / 512u;
    usb_status.ready = true;
    usb_status.block_size = 512;
    usb_status.sectors = usb.sectors;
    clear_output();
    CHECK(psre_fat32_mount_usb() && strstr(out, "USB NTFS mounted read-only"));
    uint32_t count = 0, total = 0;
    CHECK(psre_m007_read_dir("/Photos", entries, 8, &count, &total) && total == 600);
    clear_output();
    CHECK(psre_fs_report_mounted() && strstr(out, "Device: USB") && strstr(out, "Cluster size: 65536"));
    usb_status.ready = false;
}

static void nothing_mountable(void) {
    attach(1, 4096); /* blank disk */
    clear_output();
    CHECK(!psre_fat32_mount_first() && strstr(out, "No mountable FAT32 or NTFS volume found"));
    CHECK(!psre_fat32_is_mounted() && strcmp(psre_fs_mounted_type_name(), "none") == 0);
    clear_output();
    CHECK(!psre_m007_list_dir("/") && strstr(out, "No mounted filesystem"));
    detach_all();
}

int main(int argc, char **argv) {
    if (argc != 6) {
        fprintf(stderr, "usage: %s NTFS_4K NTFS_64K FAT32 MANIFEST_4K MANIFEST_64K\n", argv[0]);
        return 2;
    }
    ntfs4k = load(argv[1], &ntfs4k_size);
    ntfs64k = load(argv[2], &ntfs64k_size);
    fat32 = load(argv[3], &fat32_size);
    gpt_windows_layout(argv[4]);
    mbr_logical_layout(argv[5]);
    usb_whole_disk();
    nothing_mountable();
    printf("M071 integration: %s\n", failures ? "FAILED" : "passed");
    return failures ? 1 : 0;
}
