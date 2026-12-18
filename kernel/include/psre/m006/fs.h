#ifndef PSRE_M006_FS_H
#define PSRE_M006_FS_H
#include <stdbool.h>
#include <stdint.h>
#include <stddef.h>
#include <psre/m005/fat32.h>
/* Longest file name kept in listings (bytes incl. NUL). FAT32 uses 8.3 names; NTFS names are longer. */
#define PSRE_FS_NAME_MAX 64
#define PSRE_FS_MAX_PATH 128
/* Mounts the first suitable FAT32 or NTFS volume (M071 scanner; an EFI System Partition is used only if
   nothing else is found). The psre_fat32_ prefix is historical: both file systems are handled. */
bool psre_fat32_mount_first(void);
bool psre_fat32_mount_usb(void);
/* M071: list the FAT32/NTFS volumes on ATA/SATA disks, and mount one by its number in that list. */
void psre_fs_list_volumes(void);
bool psre_fs_mount_volume_number(uint32_t number);
/* Volumes as the GUI shows them ("This PC"): ATA/SATA volumes first, then the USB disk's. Windows-style drive
   letters (C:, D:, ...) go to volumes that are neither EFI System nor Windows Recovery partitions. */
#define PSRE_FS_MAX_VOLUMES 16u

typedef struct {
    uint8_t fs; /* PSRE_VOLUME_FAT32 (1) or PSRE_VOLUME_NTFS (2) */
    bool usb, efi_system, recovery, mounted;
    char letter; /* 'C'.. or 0 when the volume gets no letter */
    uint64_t sectors;
    char label[33]; /* volume label if known (FAT32 always, NTFS once mounted), else "" */
} psre_fs_volume_info_t;

/* Rescans the disks; fills up to capacity entries and returns how many volumes exist. */
uint32_t psre_fs_scan_volumes(psre_fs_volume_info_t *out, uint32_t capacity);
/* Mounts entry index of the most recent psre_fs_scan_volumes() result. */
bool psre_fs_mount_scanned(uint32_t index);
/* "FAT32", "NTFS" or "none". */
const char *psre_fs_mounted_type_name(void);
/* Prints details of a mounted NTFS volume; returns false (and prints nothing) for FAT32 or no mount. */
bool psre_fs_report_mounted(void);
bool psre_fat32_is_mounted(void);
const psre_fat32_volume_t *psre_fat32_get_mounted(void);
/* Prints precise diagnostics on failure; returns true on a complete listing. */
bool psre_fat32_list_root(void);
/* Reads a root-directory 8.3 filename; read-only. */
bool psre_fat32_cat_root(const char *short_name);
/* M007 read-only path operations; FAT32 path components are 8.3 names, NTFS components are long names. */
bool psre_m007_change_dir(const char *path);
const char *psre_m007_get_cwd(void);
bool psre_m007_list_dir(const char *path);
#define PSRE_M007_MAX_DIRECTORY_ENTRIES 64u

typedef struct {
    char name[PSRE_FS_NAME_MAX];
    uint32_t size;          /* NTFS files larger than 4 GiB show 4294967295 */
    uint32_t first_cluster; /* FAT32: first cluster; NTFS: MFT record number */
    uint8_t attributes;
} psre_m007_dir_entry_t;

typedef struct {
    char path[PSRE_FS_MAX_PATH];
    uint32_t size;
    uint32_t crc32;
} psre_m009_queue_entry_t;

bool psre_m007_read_dir(const char *path, psre_m007_dir_entry_t *entries, uint32_t capacity, uint32_t *count,
                        uint32_t *total);
bool psre_m009_queue_get_info(uint32_t *count, uint32_t *used_bytes);
bool psre_m009_queue_get_entry(uint32_t index, psre_m009_queue_entry_t *out);

bool psre_m007_cat_path(const char *path);
bool psre_m007_stat(const char *path);
bool psre_m007_crc32(const char *path);
/* M008: bounded RAM recovery workspace; source volume remains read-only. */
bool psre_m008_recover(const char *path);
void psre_m008_workspace_info(void);
void psre_m008_manifest(void);
bool psre_m008_export_serial(void);
void psre_m008_clear(void);
/* M009: multi-file RAM recovery queue (bounded; source remains read-only). */
bool psre_m009_queue_add(const char *path);
void psre_m009_queue_list(void);
void psre_m009_queue_manifest(void);
bool psre_m009_queue_export(void);
/* M043 bounded, cooperative serial export. */
bool psre_m009_export_begin(void);
bool psre_m009_export_step(uint32_t byte_budget, uint32_t *done, uint32_t *total, uint32_t *files_done,
                           bool *complete);
void psre_m009_export_cancel(void);
void psre_m009_queue_clear(void);

/* ---- Generic read-only node API (used by the M073 malware scanner) -------------------------------------
 * Works on the mounted volume, FAT32 or NTFS, by node reference instead of path, so deep trees and long
 * names are not limited by PSRE_FS_MAX_PATH. A reference is a FAT32 first cluster or an NTFS MFT record.
 * The node callback must not call back into the file system; copy what you need and return. */
typedef struct {
    char name[PSRE_FS_NAME_MAX];
    uint64_t size;       /* bytes (0 for directories) */
    uint64_t ref;        /* FAT32 first cluster / NTFS MFT record number */
    uint32_t attributes; /* FAT/Windows attribute bits: 0x02 hidden, 0x04 system, 0x10 directory */
    bool directory;
    bool name_truncated;
} psre_fs_node_t;

typedef bool (*psre_fs_node_cb)(void *ctx, const psre_fs_node_t *node); /* return false to stop */

typedef struct {
    bool open;
    uint8_t fs;          /* PSRE_VOLUME_FAT32 / PSRE_VOLUME_NTFS */
    uint32_t generation; /* psre_fs_mount_generation() when opened */
    uint64_t ref, size, pos;
    uint32_t cluster;       /* FAT32: cluster that holds byte pos (rounded down) */
    uint64_t cluster_index; /* FAT32: index of that cluster in the chain */
} psre_fs_file_t;

/* Index (in the last psre_fs_scan_volumes list) of the mounted volume, or -1. */
int32_t psre_fs_mounted_index(void);
/* Where volume index of the last scan lives: first sector and size on its disk, and whether it is on USB. */
bool psre_fs_volume_location(uint32_t index, uint64_t *lba, uint64_t *sectors, bool *usb);
/* A long job that mounts volumes itself (malware scan, paste) claims the file system; others check it
   before mounting another volume. Returns false if another owner holds it. */
/* The USB stick went away: closes it if it is the open drive. */
void psre_fs_usb_removed(void);
/* Drives came or went (a USB stick plugged in or pulled): bumps psre_fs_devices_generation(), which the
   File Explorer watches to show the change. */
void psre_fs_devices_changed(void);
uint32_t psre_fs_devices_generation(void);
bool psre_fs_claim(const char *owner);
void psre_fs_release(const char *owner);
const char *psre_fs_claimed_by(void); /* 0 when free */

/* Changes every time a volume is mounted or the mount is dropped. */
uint32_t psre_fs_mount_generation(void);
/* PSRE_VOLUME_FAT32, PSRE_VOLUME_NTFS or 0. */
uint8_t psre_fs_mounted_type(void);
/* Drive letter of the mounted volume as shown in This PC ('C'...), or 0. */
char psre_fs_mounted_letter(void);
/* Reference of the root directory of the mounted volume. */
uint64_t psre_fs_root_ref(void);
/* Calls cb for every entry of directory dir_ref ("." and ".." and volume labels skipped). */
bool psre_fs_list_ref(uint64_t dir_ref, psre_fs_node_cb cb, void *ctx);
/* Opens a file node for reading; size is the node's size from psre_fs_list_ref. */
bool psre_fs_open_ref(uint64_t ref, uint64_t size, psre_fs_file_t *file);
/* Moves the read position (backwards is allowed; FAT32 then walks the chain from the start again). */
bool psre_fs_seek(psre_fs_file_t *file, uint64_t pos);
/* Reads up to length bytes at the current position; *got is 0 at the end of the file. */
bool psre_fs_read(psre_fs_file_t *file, void *buffer, uint32_t length, uint32_t *got);

void psre_m006_initialize(void);
/* Execute one CLI command line; output is written via serial_write (tap with serial_set_sink). */
void psre_m006_execute(const char *line);
#endif
