#ifndef PSRE_M047_BLOCK_H
#define PSRE_M047_BLOCK_H
#include <stdbool.h>
#include <stdint.h>
#define PSRE_M047_SECTOR_SIZE      512u
#define PSRE_M047_MAX_READ_SECTORS 8u

typedef struct {
    bool initialized, present, ready;
    uint64_t sectors;
    uint32_t block_size, read_commands, sectors_read, errors;
    uint32_t write_commands, sectors_written;
    bool write_protected; /* from MODE SENSE at initialization (false if the device does not say) */
    uint8_t peripheral_type, removable, lun;
    char vendor[9], product[17], revision[5];
} psre_m047_status_t;

bool psre_m047_initialize(uint8_t lun);
bool psre_m047_read_sectors(uint64_t lba, uint32_t count, void *buffer);
/* Writes count sectors. Used only by the FAT32 writer (M075) for paste/new folder/delete on USB sticks. */
bool psre_m047_write_sectors(uint64_t lba, uint32_t count, const void *buffer);
/* Asks the device to commit its write cache (ignored by devices that do not support it). */
bool psre_m047_flush(void);
/* The stick was unplugged: the block device is no longer ready. */
void psre_m047_detach(void);
const psre_m047_status_t *psre_m047_get_status(void);
void psre_m047_report(void);
#endif
