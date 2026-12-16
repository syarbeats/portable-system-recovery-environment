#ifndef PSRE_M071_NTFS_H
#define PSRE_M071_NTFS_H
/*
 * M071: read-only NTFS engine.
 *
 * The engine never writes to the volume. It reads 512-byte sectors through a callback, so the same code runs
 * in the kernel (ATA, AHCI or USB through M006) and in host tests (a disk image file).
 *
 * Supported:
 *   - NTFS 3.x volumes with 512-byte sectors, clusters up to 2 MiB, MFT records of 1-4 KiB, index blocks <= 4
 * KiB
 *   - fragmented MFT and files, $ATTRIBUTE_LIST (attributes spread over several MFT records)
 *   - directories of any size (B+ tree walk through $INDEX_ROOT and $INDEX_ALLOCATION)
 *   - resident, non-resident, sparse and LZNT1-compressed file data
 *   - long names (UTF-16 shown as ASCII; other characters become '?'), DOS 8.3 aliases for lookups
 * Not supported (reported as an error, never returned as wrong data):
 *   - EFS-encrypted files, Windows "CompactOS"/WOF-compressed files, 4096-byte-sector volumes
 */
#include <stdbool.h>
#include <stdint.h>

#define PSRE_NTFS_NAME_MAX  64u /* bytes, including the terminating NUL */
#define PSRE_NTFS_LABEL_MAX 33u
#define PSRE_NTFS_ROOT_REF  5u

/* Reads one 512-byte sector at sector offset rel_sector from the start of the NTFS volume. */
typedef bool (*psre_ntfs_read_fn)(void *ctx, uint64_t rel_sector, uint8_t *buffer512);

typedef struct {
    bool valid;
    bool dirty; /* $Volume says the volume was not cleanly unmounted */
    uint8_t major_version, minor_version;
    uint32_t bytes_per_sector; /* always 512 */
    uint32_t sectors_per_cluster;
    uint32_t cluster_size;      /* bytes */
    uint32_t mft_record_size;   /* bytes */
    uint32_t index_record_size; /* bytes */
    uint64_t total_sectors;     /* from the boot sector */
    uint64_t total_clusters;
    uint64_t mft_lcn, mftmirr_lcn;
    uint64_t mft_records; /* number of records in $MFT */
    uint64_t serial_number;
    char label[PSRE_NTFS_LABEL_MAX];
} psre_ntfs_volume_t;

typedef struct {
    uint64_t ref; /* MFT record number */
    uint64_t parent_ref;
    uint64_t size;       /* bytes of the unnamed $DATA stream (0 for directories) */
    uint32_t attributes; /* Windows FILE_ATTRIBUTE_* bits; 0x10 is set for directories */
    bool directory;
    bool name_truncated;           /* the ASCII name did not fit in name[] */
    char name[PSRE_NTFS_NAME_MAX]; /* ASCII; characters outside 0x20..0x7E are shown as '?' */
} psre_ntfs_entry_t;

/* Directory walk callback. Return false to stop the walk early (the walk then still returns true). */
typedef bool (*psre_ntfs_dir_cb)(void *ctx, const psre_ntfs_entry_t *entry);

/* Parses a boot sector without touching any other state. Returns true for a usable NTFS boot sector. */
bool psre_ntfs_check_boot(const uint8_t sector[512], psre_ntfs_volume_t *out);

/* Optional faster path: reads count (1..64) consecutive sectors straight into buffer. Used for big aligned
   file reads; metadata still goes through the single-sector reader. 0 turns it off. */
typedef bool (*psre_ntfs_bulk_read_fn)(void *ctx, uint64_t rel_sector, uint32_t count, uint8_t *buffer);
void psre_ntfs_set_bulk_reader(psre_ntfs_bulk_read_fn fn);

/* Mounts the volume read through read_fn. volume_sectors bounds every read (0 = trust the boot sector). */
bool psre_ntfs_mount(psre_ntfs_read_fn read_fn, void *ctx, uint64_t volume_sectors);
void psre_ntfs_unmount(void);
bool psre_ntfs_is_mounted(void);
const psre_ntfs_volume_t *psre_ntfs_get_volume(void);

/* Lists a directory in index (name) order. Metafiles ($MFT, $Bitmap, ...) and DOS-only alias names are
 *skipped. total receives the number of entries passed to cb (optional). */
bool psre_ntfs_read_dir(uint64_t dir_ref, psre_ntfs_dir_cb cb, void *ctx, uint32_t *total);

/* Finds one name in a directory (ASCII, case-insensitive; '?' matches a non-ASCII character).
   Long names and DOS 8.3 aliases both match. */
bool psre_ntfs_lookup(uint64_t dir_ref, const char *name, psre_ntfs_entry_t *out);

/* Reads the MFT record of ref and fills type, size, attributes, parent and preferred (Win32) name. */
bool psre_ntfs_stat(uint64_t ref, psre_ntfs_entry_t *out);

/* Reads up to length bytes of the unnamed $DATA stream of ref, starting at offset. *got receives the number
   of bytes stored (0 at end of file). Fails for directories, encrypted and WOF-compressed files. */
bool psre_ntfs_read_file(uint64_t ref, uint64_t offset, void *buffer, uint32_t length, uint32_t *got);

/* Human-readable reason for the last failure (never NULL). */
const char *psre_ntfs_last_error(void);
#endif
