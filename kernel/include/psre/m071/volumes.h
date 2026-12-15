#ifndef PSRE_M071_VOLUMES_H
#define PSRE_M071_VOLUMES_H
/*
 * M071: finds FAT32 and NTFS volumes on a disk. Read-only.
 *
 * Partition layouts: whole disk (no partition table), MBR primary partitions, MBR logical partitions inside
 * an extended partition (EBR chain), and GPT. Volumes are recognised by their boot sector content, not by the
 * partition type byte, so hidden/recovery NTFS partitions and mislabelled partitions are found too.
 */
#include <stdbool.h>
#include <stdint.h>

#define PSRE_VOLUMES_MAX 16u

#define PSRE_VOLUME_FAT32 1u
#define PSRE_VOLUME_NTFS  2u

#define PSRE_SCHEME_WHOLE_DISK  0u
#define PSRE_SCHEME_MBR         1u
#define PSRE_SCHEME_MBR_LOGICAL 2u
#define PSRE_SCHEME_GPT         3u

typedef struct {
    uint8_t fs;        /* PSRE_VOLUME_* */
    uint8_t scheme;    /* PSRE_SCHEME_* */
    bool usb;          /* on the USB mass-storage device (M047) instead of an ATA/AHCI disk */
    bool efi_system;   /* GPT EFI System Partition (boot files, rarely what a user wants to recover) */
    bool recovery;     /* Windows Recovery partition (GPT DE94BBA4-..., MBR type 0x27) */
    uint8_t device;    /* storage slot (M005) for ATA/AHCI disks */
    uint8_t partition; /* 1-based partition number in its table (0 for a whole-disk volume) */
    uint64_t lba;      /* first sector of the volume on the disk */
    uint64_t sectors;  /* size of the partition (whole-disk: size from the boot sector) */
} psre_volume_t;

/* Scans ATA/AHCI disks (usb == false) or the USB block device (usb == true). Returns the number found. */
uint32_t psre_volumes_scan(bool usb, psre_volume_t *out, uint32_t capacity);

/* Index of the volume to mount by default: the largest one that is neither an EFI System Partition nor a
   Windows Recovery partition (so C: wins over "System Reserved"); if there is none, the largest volume. */
uint32_t psre_volumes_preferred(const psre_volume_t *volumes, uint32_t count);

const char *psre_volume_fs_name(uint8_t fs);
const char *psre_volume_scheme_name(uint8_t scheme);
#endif
