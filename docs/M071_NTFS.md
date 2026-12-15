# M071 — Read-only NTFS and partition scanning

Build 4.9.30. PSRE can mount and read NTFS volumes (for example a Windows system disk) as well as FAT32. Nothing is
ever written to a disk.

## Files

| File | Role |
|---|---|
| `kernel/src/m071/ntfs.c`, `kernel/include/psre/m071/ntfs.h` | NTFS engine. Reads 512-byte sectors through a callback, so it runs unchanged in the kernel and in host tests. No heap use; fixed static buffers (about 380 KiB of BSS). |
| `kernel/src/m071/volumes.c`, `kernel/include/psre/m071/volumes.h` | Partition scanner: whole disk, MBR primary, MBR logical (EBR chain), GPT. Finds FAT32 and NTFS by boot-sector content. |
| `kernel/src/m006/fat32_fs.c` | Shell file layer (M006/M007/M008/M009). Mounts the volume chosen from the scan and sends every operation to FAT32 or NTFS. |
| `kernel/src/m005/init.c` | Boot report lists all FAT32 and NTFS volumes. |
| `tests/m071/` | Host tests and committed NTFS/FAT32 images (see Testing). |
| `tools/make_ntfs_test_images.sh` | Rebuilds the test images with mkntfs and ntfs-3g. |

## How the engine reads a volume

1. **Boot sector**: checks `NTFS    `, 512-byte sectors, cluster size (up to 2 MiB), MFT record size (1-4 KiB) and index
   block size (up to 4 KiB).
2. **$MFT**: reads record 0 through a temporary run at the $MFT LCN, then loads $MFT's own runlist, following
   `$ATTRIBUTE_LIST` if the MFT is fragmented. If record 0 is damaged, the same is tried from `$MFTMirr`.
3. **Records**: every MFT record and index block has its update sequence array checked and applied; a mismatch is a
   torn write and is reported, not used.
4. **Attributes**: an attribute is collected from the base record or, through `$ATTRIBUTE_LIST`, from extension
   records. Runlists are decoded into extent tables (sparse extents are holes).
5. **Directories**: `$INDEX_ROOT` plus `$INDEX_ALLOCATION` are walked as a B+ tree in name order. The walk is limited in
   depth (8) and in blocks visited (twice the allocation), so a corrupt index cannot loop.
6. **File data**: resident data is copied; non-resident data is read through the extent table, with zeros for holes
   and beyond the initialized size. LZNT1-compressed units (16 clusters) are decompressed and cached one unit at a time.

## Behaviour seen by the user

- `volumes` lists every FAT32/NTFS volume; `mount N` mounts one; `mount` mounts the largest volume that is not an EFI
  System or Windows Recovery partition. `usb-mount` does the same on the USB disk.
- `cd`, `ls`, `pwd`, `cat`, `stat`, `crc32`, `recover`, `queue-add`, the File Explorer and the Recovery Manager work on
  both file systems. Mounting a volume resets the working directory to `/`.
- Names are shown in ASCII; other characters appear as `?`, and `?` matches them when typed. Names longer than 63
  characters are cut in listings (`...` in `ls`); they can still be opened by their full name or DOS alias.
- Lookups are case-insensitive and also match DOS 8.3 aliases. Metafiles (`$MFT`, `$Bitmap`, ...) are hidden.
- A volume marked dirty (Windows Fast Startup, hibernation, or an unclean shutdown) mounts with a warning.

## Limits

| Case | Result |
|---|---|
| EFS-encrypted file | refused: "file is EFS-encrypted ..." |
| Windows CompactOS / WOF-compressed file | refused: "... (WOF) compressed; not supported" |
| Sector size other than 512 bytes (4Kn disks) | not mounted (the storage layer also skips 4Kn disks) |
| More than 4096 extents in one file, 1024 in a directory index or in $MFT | refused: "too fragmented for this build" |
| Files over 4 GiB | readable with `cat`/`crc32`; listings show 4294967295 as the size in the GUI |
| Names longer than 63 characters in the File Explorer | listed with the name cut short; open them from the console by full name or DOS alias |
| Deleted files, alternate data streams, junction/symlink targets | not shown or followed |

## Testing

`make test-m071` (about 20 seconds; needs only `cc` and `gzip`):

- **Manifest**: the committed images (4 KiB and 64 KiB clusters) were written by ntfs-3g together with a manifest of
  every directory and every file's size and CRC32. The engine must reproduce it exactly (3,020 + 615 entries). The
  images contain a 3,000-file directory, a 900-extent file with `$ATTRIBUTE_LIST`, a directory index split across MFT
  records, sparse and LZNT1-compressed files, long, Unicode and DOS names, hidden and empty files.
- **Checks**: lookups, parents, offsets, reads past the end, compressed and fragmented random-offset reads,
  `$MFTMirr` fallback, refusal of non-NTFS volumes.
- **Fuzzing**: random bit flips in the boot sector, the MFT and anywhere on the volume, under AddressSanitizer and
  UBSan; the engine must fail cleanly. The suite runs 60 rounds; set `M071_FUZZ_ROUNDS` for more.
- **Integration**: the real `fat32_fs.c` with stubbed disks: a Windows-style GPT disk (Recovery + ESP + C:), an MBR
  disk with an NTFS logical partition, and a whole-disk NTFS USB stick. Every file in both manifests is checked through
  the shell's `crc32` command.

To rebuild the images: `sudo apt install ntfs-3g attr dosfstools mtools`, then `sudo tools/make_ntfs_test_images.sh`.
