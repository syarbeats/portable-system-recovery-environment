#ifndef PSRE_M075_FATW_H
#define PSRE_M075_FATW_H
/*
 * M075 - FAT32 writer: the only code in PSRE that writes to a disk.
 *
 * It is used for paste, new folder and delete on USB sticks (the policy "USB FAT32 only" is enforced by the
 * copy engine, M076). It works on its own copy of the volume layout, independent of the read-only mount of
 * M006, so files can be read from one volume (e.g. NTFS C:) while they are written to the stick.
 *
 * Safety rules:
 *   - a new file's data and cluster chain are written first; its directory entry (with the size) is written
 *     last, so an interrupted copy leaves at most unreferenced clusters, never a broken file entry;
 *   - existing data is never overwritten: names that exist get " (2)", " (3)", ... (folders are merged);
 *   - every FAT copy is updated; FSInfo is marked "free count unknown" while writing and set again on close;
 *   - the volume's "clean shutdown" bit is cleared while writing and set again on close, so Windows checks
 *     the stick if PSRE was switched off in the middle of a copy.
 * Names: long file names (LFN, ASCII) with a generated 8.3 alias; characters FAT does not allow become '_'.
 */
#include <stdbool.h>
#include <stdint.h>

#define PSRE_FATW_NAME_MAX 128u

typedef struct {
    bool (*read)(void *ctx, uint64_t lba, uint32_t count, void *buffer);
    bool (*write)(void *ctx, uint64_t lba, uint32_t count, const void *buffer);
    bool (*flush)(void *ctx); /* optional */
    void *ctx;
} psre_fatw_device_t;

typedef struct {
    char name[PSRE_FATW_NAME_MAX]; /* long name if present, else the 8.3 name */
    char short_name[13];
    bool directory;
    uint8_t attributes;
    uint32_t first_cluster;
    uint32_t size;
} psre_fatw_entry_t;

typedef struct {
    bool active;
    uint32_t parent;
    char name[PSRE_FATW_NAME_MAX];
    uint32_t first, last; /* cluster chain */
    uint32_t size;
    uint32_t fill; /* bytes in the cluster buffer */
} psre_fatw_file_t;

typedef struct {
    bool open;
    uint64_t partition_lba, partition_sectors;
    uint32_t sectors_per_cluster, cluster_bytes, root_cluster;
    uint32_t clusters;   /* data clusters */
    uint32_t free_known; /* 1 if free_clusters is exact */
    uint32_t free_clusters;
    uint32_t written_sectors, files_written, dirs_created, entries_deleted;
    char label[12];
    char error[96];
} psre_fatw_status_t;

/* Opens the FAT32 volume at partition_lba (sectors relative to the device). Read-only until the first change.
 */
bool psre_fatw_open(const psre_fatw_device_t *device, uint64_t partition_lba, uint64_t partition_sectors);
/* Writes pending FAT changes, FSInfo and the clean bit, flushes the device. */
bool psre_fatw_close(void);
const psre_fatw_status_t *psre_fatw_get_status(void);
/* Date and time stamped on new entries (default 2026-01-01 00:00:00). */
void psre_fatw_set_time(uint16_t year, uint8_t month, uint8_t day, uint8_t hour, uint8_t minute,
                        uint8_t second);

uint32_t psre_fatw_root(void);
/* Finds a name (case-insensitive, long or 8.3) in a directory. */
bool psre_fatw_lookup(uint32_t dir, const char *name, psre_fatw_entry_t *out);
/* Resolves "\a\b" or "/a/b" to a directory cluster. */
bool psre_fatw_resolve_dir(const char *path, uint32_t *dir);
typedef bool (*psre_fatw_entry_cb)(void *ctx, const psre_fatw_entry_t *entry); /* false = stop */
bool psre_fatw_list(uint32_t dir, psre_fatw_entry_cb cb, void *ctx);

/* Makes name usable on FAT (invalid characters -> '_', trailing dots/spaces removed). */
void psre_fatw_clean_name(const char *name, char out[PSRE_FATW_NAME_MAX]);
/* "name.ext", "name (2).ext", ... : the first that does not exist in dir. */
bool psre_fatw_unique_name(uint32_t dir, const char *name, char out[PSRE_FATW_NAME_MAX]);

/* Creates a folder. If merge and a folder of that name exists, returns it (*existed = true). */
bool psre_fatw_mkdir(uint32_t parent, const char *name, bool merge, uint32_t *cluster, bool *existed);

/* Writing a file: begin, write (any sizes), end. abort frees what was written. The name must not exist. */
bool psre_fatw_file_begin(psre_fatw_file_t *file, uint32_t parent, const char *name);
bool psre_fatw_file_write(psre_fatw_file_t *file, const void *data, uint32_t length);
bool psre_fatw_file_end(psre_fatw_file_t *file);
void psre_fatw_file_abort(psre_fatw_file_t *file);

/* Deletes a file, or a folder with everything in it. */
bool psre_fatw_delete(uint32_t parent, const char *name);
#endif
