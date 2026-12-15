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
void psre_m006_initialize(void);
/* Execute one CLI command line; output is written via serial_write (tap with serial_set_sink). */
void psre_m006_execute(const char *line);
#endif
