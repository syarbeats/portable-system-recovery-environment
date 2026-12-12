#ifndef PSRE_M070_AHCI_H
#define PSRE_M070_AHCI_H
/* M070: read-only SATA disk access through AHCI (PCI class 01h, subclass 06h, prog-if 01h).
   Polled (no interrupts), one command slot per port, 48-bit LBA READ DMA EXT.
   The driver never issues a write command to a disk. */
#include <stdbool.h>
#include <stdint.h>

#define PSRE_AHCI_MAX_CONTROLLERS  4
#define PSRE_AHCI_MAX_DISKS        4
#define PSRE_AHCI_MAX_READ_SECTORS 8u /* per call: limited by the 4 KiB per-port bounce buffer */

typedef struct {
    bool present;
    uint8_t controller;    /* index into the AHCI controller table */
    uint8_t port;          /* HBA port number 0..31 */
    uint16_t capabilities; /* IDENTIFY word 49 */
    uint32_t command_sets; /* IDENTIFY words 82/83 */
    uint64_t sectors;      /* 512-byte logical sectors */
    char model[41];
} psre_ahci_disk_t;

typedef struct {
    uint32_t controllers, ports_implemented, ports_linked, disks;
    uint32_t atapi_skipped, other_skipped, setup_failures;
    uint32_t reads_ok, read_errors;
} psre_ahci_stats_t;

/* Probe every AHCI controller in the M004 PCI inventory and IDENTIFY attached SATA disks.
   Safe to call more than once: later calls return the cached result. Returns the disk count. */
uint32_t psre_ahci_initialize(void);
const psre_ahci_disk_t *psre_ahci_get_disk(uint8_t disk_index);
const psre_ahci_stats_t *psre_ahci_get_stats(void);
/* Read count (1..PSRE_AHCI_MAX_READ_SECTORS) 512-byte sectors starting at lba into buffer. */
bool psre_ahci_read_sectors(uint8_t disk_index, uint64_t lba, uint32_t count, void *buffer);
void psre_ahci_report(void);
#endif
