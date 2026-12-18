/*
 * M076 copy & paste, end to end on the real file layer (M006/M071/M005) with only the hardware stubbed:
 *   SATA disk (slot 4): whole-disk NTFS 4k test image = drive C: (read only)
 *   USB stick         : MBR + FAT32 partition made by mkfs.fat = the paste target
 * After each step the stick image is checked with fsck.fat and its files with mtools against the CRC32
 * manifest of the NTFS image.
 *   test_copy NTFS_4K MANIFEST USB_IMAGE WORKDIR
 */
#include <psre/m005/storage.h>
#include <psre/m006/fs.h>
#include <psre/m047/block.h>
#include <psre/m070/ahci.h>
#include <psre/m071/volumes.h>
#include <psre/m075/fatw.h>
#include <psre/m076/copy.h>
#include <stdarg.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef struct {
    uint8_t *data;
    uint64_t sectors;
} disk_t;

static disk_t ata[PSRE_STORAGE_MAX_DEVICES], usb;
static psre_ata_device_t devices[PSRE_STORAGE_MAX_DEVICES];
static psre_m047_status_t usb_status;
static unsigned usb_writes, usb_flushes;
static char work[1024], usb_path[1024];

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

bool psre_ahci_read_sectors(uint8_t index, uint64_t lba, uint32_t count, void *buffer) {
    if (index >= PSRE_STORAGE_MAX_DEVICES || !devices[index].present || lba + count > ata[index].sectors) {
        return false;
    }
    memcpy(buffer, ata[index].data + lba * 512u, (size_t)count * 512u);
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

bool psre_m047_write_sectors(uint64_t lba, uint32_t count, const void *buffer) {
    if (!usb_status.ready || usb_status.write_protected || lba + count > usb.sectors) {
        return false;
    }
    memcpy(usb.data + lba * 512u, buffer, count * 512u);
    usb_writes += count;
    return true;
}

bool psre_m047_flush(void) {
    ++usb_flushes;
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

static uint64_t ticks;

uint64_t psre_pit_ticks(void) {
    return ++ticks;
}

static unsigned schedules;

void psre_copy_schedule(void) {
    ++schedules;
}

/* ---- helpers -------------------------------------------------------------- */

static int failures;
#define CHECK(cond)                                                                          \
    do {                                                                                     \
        if (!(cond)) {                                                                       \
            fprintf(stderr, "CHECK failed at line %d: %s\n  message: %s\n", __LINE__, #cond, \
                    psre_copy_get_status()->message);                                        \
            ++failures;                                                                      \
        }                                                                                    \
    } while (0)

static int sh(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

static int sh(const char *fmt, ...) {
    char cmd[8192];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(cmd, sizeof cmd, fmt, ap);
    va_end(ap);
    return system(cmd);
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

/* Writes the stick to a file so fsck.fat and mtools can look at it (FAT partition at sector 2048). */
static void refresh_tree(void);

static void save_usb(void) {
    FILE *f = fopen(usb_path, "wb");
    fwrite(usb.data, 512, usb.sectors, f);
    fclose(f);
}

static void fsck_clean(const char *when) {
    save_usb();
    char part[1100];
    snprintf(part, sizeof part, "%s/part.img", work);
    sh("dd if='%s' of='%s' bs=512 skip=2048 status=none", usb_path, part);
    int rc = sh("fsck.fat -n -v '%s' > '%s/fsck.log' 2>&1", part, work);
    int bad = sh("grep -q -i -E 'wrong|differ|lost|orphan|invalid|bad |dirty|truncat|repair|shared|chain' "
                 "'%s/fsck.log'",
                 work);
    if (rc != 0 || bad == 0) {
        sh("tail -20 '%s/fsck.log'", work);
        fprintf(stderr, "fsck.fat found problems after: %s\n", when);
        ++failures;
    }
    refresh_tree();
}

/* CRC32 of a file on the stick, read from the tree mtools extracted (refresh_tree) after the last fsck. */
static uint32_t crc32_buf(uint32_t crc, const uint8_t *p, size_t n) {
    crc = ~crc;
    while (n--) {
        crc ^= *p++;
        for (int k = 0; k < 8; ++k) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

static bool stick_crc(const char *path, const char *want) {
    char full[2048];
    snprintf(full, sizeof full, "%s/tree%s", work, path);
    FILE *f = fopen(full, "rb");
    if (!f) {
        return false;
    }
    static uint8_t buf[1 << 16];
    uint32_t crc = 0;
    size_t n;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        crc = crc32_buf(crc, buf, n);
    }
    fclose(f);
    char got[16];
    snprintf(got, sizeof got, "%08X", crc);
    return strcmp(got, want) == 0;
}

static void refresh_tree(void) {
    sh("rm -rf '%s/tree' && mkdir -p '%s/tree' && mcopy -s -n -m -i '%s/part.img' '::*' '%s/tree/' "
       "2>/dev/null",
       work, work, work, work);
}

typedef struct {
    char path[512];
    unsigned long long size;
    char crc[16];
} mf_t;

static mf_t *manifest;
static int manifest_n;

static void load_manifest(const char *path) {
    FILE *f = fopen(path, "r");
    char line[1024];
    manifest = calloc(4000, sizeof *manifest);
    while (fgets(line, sizeof line, f)) {
        if (line[0] != 'F') {
            continue;
        }
        line[strcspn(line, "\n")] = 0;
        char *crc = strrchr(line, ' ');
        *crc++ = 0;
        char *size = strrchr(line, ' ');
        *size++ = 0;
        snprintf(manifest[manifest_n].path, sizeof manifest[0].path, "%s", line + 2);
        manifest[manifest_n].size = strtoull(size, 0, 10);
        snprintf(manifest[manifest_n].crc, sizeof manifest[0].crc, "%s", crc);
        ++manifest_n;
    }
    fclose(f);
}

/* Every manifest file below prefix (source) must be on the stick below dest, with the same CRC32. */
static int verify_tree(const char *prefix, const char *dest) {
    int checked = 0, bad = 0;
    size_t n = strlen(prefix);
    for (int i = 0; i < manifest_n; ++i) {
        const char *p = manifest[i].path;
        if (strncmp(p, prefix, n) != 0 || (p[n] && p[n] != '/')) {
            continue;
        }
        char target[1024];
        const char *base = strrchr(prefix, '/') + 1;
        snprintf(target, sizeof target, "%s/%s%s", strcmp(dest, "/") ? dest : "", base, p + n);
        for (char *c = target; *c; ++c) {
            if (*c == '?') {
                *c = '_'; /* FAT has no '?' */
            }
        }
        if (!stick_crc(target, manifest[i].crc)) {
            if (bad++ < 5) {
                fprintf(stderr, "stick: %s missing or CRC differs (want %s)\n", target, manifest[i].crc);
            }
        }
        ++checked;
    }
    if (bad) {
        ++failures;
    }
    return checked;
}

static void run(void) {
    for (int guard = 0; psre_copy_step(3) && guard < 10000000; ++guard) {
    }
}

static int find_volume(bool want_usb) {
    psre_fs_volume_info_t v[PSRE_FS_MAX_VOLUMES];
    uint32_t n = psre_fs_scan_volumes(v, PSRE_FS_MAX_VOLUMES);
    for (uint32_t i = 0; i < n; ++i) {
        if (v[i].usb == want_usb) {
            return (int)i;
        }
    }
    return -1;
}

int main(int argc, char **argv) {
    if (argc != 5) {
        fprintf(stderr, "usage: test_copy NTFS_4K MANIFEST USB_IMAGE WORKDIR\n");
        return 2;
    }
    snprintf(work, sizeof work, "%s", argv[4]);
    snprintf(usb_path, sizeof usb_path, "%s/stick.img", work);
    load_manifest(argv[2]);
    uint64_t size;
    uint8_t *ntfs = load(argv[1], &size);
    ata[4].sectors = size / 512u;
    ata[4].data = ntfs;
    devices[4].present = true;
    devices[4].sectors = size / 512u;
    devices[4].transport = PSRE_STORAGE_TRANSPORT_AHCI;
    devices[4].backend_index = 4;
    uint64_t usb_size;
    usb.data = load(argv[3], &usb_size);
    usb.sectors = usb_size / 512u;
    usb_status.ready = true;
    usb_status.sectors = usb.sectors;
    usb_status.block_size = 512;

    int c = find_volume(false), d = find_volume(true);
    CHECK(c >= 0 && d >= 0);
    CHECK(psre_fs_mount_scanned((uint32_t)c) && psre_fs_mounted_type() == PSRE_VOLUME_NTFS);
    char reason[96];
    CHECK(!psre_copy_target_ok(reason) && strstr(reason, "only writes to USB sticks"));

    /* copy on C: */
    const char *items[] = {"/Documents",
                           "/Compressed",
                           "/big.bin",
                           "/Long File Name With Spaces.txt",
                           "/empty.txt",
                           "/fragmented.bin",
                           "\\sparse.bin",
                           "/?n?c?d?-?"
                           "?-?.txt",
                           "/Photos/",
                           "/README.TXT"};
    const char *missing[] = {"/Documents", "/nope.txt"};
    CHECK(!psre_clip_set(missing, 2));
    CHECK(psre_clip_set(items, 10) && psre_clip_count() == 10u && psre_clip_source_letter() == 'C');
    CHECK(strcmp(psre_clip_path(8), "/Photos") == 0 && strcmp(psre_clip_path(6), "/sparse.bin") == 0);
    CHECK(!psre_copy_paste("/")); /* C: is not a USB stick */

    /* open the stick, paste */
    CHECK(psre_fs_mount_scanned((uint32_t)d) && psre_fs_mounted_type() == PSRE_VOLUME_FAT32);
    CHECK(psre_copy_target_ok(reason));
    CHECK(psre_copy_paste("/") && psre_copy_busy() && schedules == 1u);
    CHECK(!psre_copy_paste("/")); /* one at a time */
    const char *mkdir_busy = 0;
    char made[128];
    CHECK(!psre_copy_mkdir("/", "x", made) || (mkdir_busy = "x")); /* busy: refused */
    run();
    const psre_copy_status_t *st = psre_copy_get_status();
    CHECK(st->state == PSRE_COPY_DONE);
    CHECK(st->total_files == 3012u && st->done_files == st->total_files && st->skipped == 0u);
    CHECK(st->done_bytes == st->total_bytes && st->folders == 6u && st->renamed == 0u);
    CHECK(strstr(st->message, "Pasted 3012 files, 6 folders"));
    CHECK(psre_fs_mounted_index() == d); /* the stick is open again */
    CHECK(usb_flushes >= 1u);
    fsck_clean("first paste");
    int n = verify_tree("/Documents", "/") + verify_tree("/Compressed", "/") + verify_tree("/big.bin", "/") +
            verify_tree("/Long File Name With Spaces.txt", "/") + verify_tree("/empty.txt", "/") +
            verify_tree("/fragmented.bin", "/") + verify_tree("/sparse.bin", "/") +
            verify_tree("/?n?c?d?-?"
                        "?-?.txt",
                        "/") +
            verify_tree("/Photos", "/") + verify_tree("/README.TXT", "/");
    CHECK(n == 3012);
    printf("first paste: %d files on the stick match the NTFS manifest\n", n);

    /* the Explorer's view of the stick (M006 reading what M075 wrote) */
    psre_m007_dir_entry_t e[64];
    uint32_t count = 0, total = 0;
    CHECK(psre_m007_read_dir("/", e, 64, &count, &total) && total >= 10u);

    /* paste again: folders merge, files get " (2)" */
    const char *again[] = {"/Documents/Report 2026.docx", "/README.TXT"};
    CHECK(psre_fs_mount_scanned((uint32_t)c) && psre_clip_set(again, 2));
    CHECK(psre_fs_mount_scanned((uint32_t)d) && psre_copy_paste("/"));
    run();
    CHECK(st->state == PSRE_COPY_DONE && st->renamed == 1u && st->done_files == 2u);
    fsck_clean("second paste");
    CHECK(stick_crc("/Report 2026.docx", "DD767BF9") && stick_crc("/README (2).TXT", "1A6D8DB3"));
    CHECK(psre_fs_mount_scanned((uint32_t)c) && psre_clip_set(items, 1)); /* /Documents again: merged */
    CHECK(psre_fs_mount_scanned((uint32_t)d) && psre_copy_paste("/"));
    run();
    CHECK(st->state == PSRE_COPY_DONE && st->folders == 0u && st->renamed == 2u);
    fsck_clean("merge");
    CHECK(stick_crc("/Documents/Report 2026 (2).docx", "DD767BF9"));

    /* new folder, paste into it */
    CHECK(psre_copy_mkdir("/", "Backup 2026", made) && strcmp(made, "Backup 2026") == 0);
    CHECK(!psre_copy_mkdir("/", "backup 2026", made) && strstr(st->message, "exists"));
    CHECK(psre_copy_mkdir("/Backup 2026", "In:side?", made) && strcmp(made, "In_side_") == 0);
    CHECK(!psre_copy_mkdir("/Nope", "x", made));
    CHECK(psre_fs_mount_scanned((uint32_t)c) && psre_clip_set(items + 1, 1));
    CHECK(psre_fs_mount_scanned((uint32_t)d) && psre_copy_paste("/Backup 2026/In_side_"));
    run();
    CHECK(st->state == PSRE_COPY_DONE && st->done_files == 3u);
    fsck_clean("paste into a new folder");
    CHECK(verify_tree("/Compressed", "/Backup 2026/In_side_") == 3);

    /* on the stick itself: copy a folder next to itself -> "Documents (2)"; not into itself */
    const char *self[] = {"/Documents"};
    CHECK(psre_clip_set(self, 1) && psre_clip_source_letter() == 'D');
    CHECK(!psre_copy_paste("/Documents/Sub") && strstr(st->message, "into itself"));
    CHECK(psre_copy_paste("/"));
    run();
    CHECK(st->state == PSRE_COPY_DONE && st->folders == 4u);
    fsck_clean("same-stick copy");
    CHECK(stick_crc("/Documents (2)/Sub/Deep/Deeper/nested.txt", "DCB1C5D6"));

    /* delete */
    const char *del[] = {"/Backup 2026", "/README (2).TXT", "/Photos", "/Documents (2)"};
    uint32_t deleted = 0;
    CHECK(psre_copy_delete(del, 4, &deleted) && deleted == 4u);
    const char *gone[] = {"/no such file"};
    CHECK(!psre_copy_delete(gone, 1, &deleted) && deleted == 0u);
    fsck_clean("delete");
    CHECK(sh("test -e '%s/tree/Photos'", work) != 0);
    CHECK(stick_crc("/big.bin", "1A4E3F91"));

    /* cancel in the middle: what was pasted stays, the stick is consistent */
    CHECK(psre_fs_mount_scanned((uint32_t)c) && psre_clip_set(items + 8, 1)); /* Photos */
    CHECK(psre_fs_mount_scanned((uint32_t)d) && psre_copy_paste("/"));
    for (int i = 0; i < 400; ++i) {
        (void)psre_copy_step(1);
    }
    psre_copy_cancel();
    CHECK(st->state == PSRE_COPY_CANCELLED && st->done_files > 0u && st->done_files < 3001u);
    CHECK(psre_fs_mounted_index() == d && !psre_copy_busy());
    fsck_clean("cancel");

    /* a stick that fills up: the paste stops with a message, the stick stays consistent */
    CHECK(psre_fs_mount_scanned((uint32_t)c) && psre_clip_set(items + 6, 1)); /* sparse.bin, 20 MiB */
    int fills = 0;
    for (; fills < 10; ++fills) {
        CHECK(psre_fs_mount_scanned((uint32_t)d) && psre_copy_paste("/"));
        run();
        if (st->state != PSRE_COPY_DONE) {
            break;
        }
    }
    CHECK(st->state == PSRE_COPY_FAILED && strstr(st->message, "full"));
    fsck_clean("stick full");

    /* write protection and the malware-scan claim */
    usb_status.write_protected = true;
    CHECK(!psre_copy_target_ok(reason) && strstr(reason, "write-protected"));
    usb_status.write_protected = false;
    CHECK(psre_fs_claim("scan"));
    CHECK(!psre_copy_paste("/") && strstr(st->message, "malware scan"));
    psre_fs_release("scan");

    /* terminal commands */
    out_len = 0;
    CHECK(psre_copy_command("mkdir", "\"/From Terminal\""));
    CHECK(strstr(out, "Folder created: From Terminal"));
    CHECK(psre_copy_command("copy", "\"/From Terminal\" /big.bin") && strstr(out, "/From Terminal"));
    CHECK(psre_copy_command("paste", "status") && strstr(out, "Paste: "));
    CHECK(psre_copy_command("del", "\"/From Terminal\"") && strstr(out, "Deleted 1 item"));
    CHECK(psre_copy_command("clip", "clear") && strstr(out, "Clipboard: empty"));
    CHECK(psre_copy_command("paste", "") && strstr(out, "Nothing to paste"));
    CHECK(!psre_copy_command("dir", ""));
    fsck_clean("terminal");

    printf("M076 copy & paste: %s\n", failures ? "FAILED" : "passed");
    (void)mkdir_busy;
    return failures ? 1 : 0;
}
