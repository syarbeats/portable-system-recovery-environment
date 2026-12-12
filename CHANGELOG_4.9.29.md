# Build 4.9.29 — SATA (AHCI) disk support
New M070 polled read-only AHCI driver: SATA disks are detected and readable (READ DMA EXT, 48-bit LBA), registered in
storage slots 4..7 behind psre_ata_read_sector(), so mount/ls/cat and the GUI work on SATA. `sata-info` console command,
`make run QEMU_SATA_DISK=...`, header dependency tracking in the Makefile. See CHANGELOG.md for details.
