# M075/M076 — Copy and paste to a USB stick

PSRE 4.9.35 can copy files and whole folders from any drive it can read (the PC's SATA/IDE disks, FAT32 or
NTFS, or the USB stick itself) onto a **USB stick formatted FAT32**. That is the only kind of drive PSRE
writes to: the PC's own disks stay read-only, so recovering files never changes the disk they come from.

## Using it

File Explorer (PSRE menu → File Explorer):

1. Open the drive with the files (This PC → *Local Disk (C:)*), select them and choose **Copy** (Ctrl+C).
   Ctrl+click adds or removes one item, Shift+click selects a range, Ctrl+A selects everything (up to 64
   items per copy; copy the folder that holds more).
2. Open the USB stick (This PC → the stick, e.g. *D:*), go to the folder you want and choose **Paste**
   (Ctrl+V). A panel shows the progress (files, bytes, the current file); **Cancel** or Esc stops it. Files
   that were already pasted are kept.
3. **New folder** (Ctrl+Shift+N) asks for a name in place; **Delete** (Del) asks first, then removes the
   items from the stick (folders with everything in them).

Paste, New folder and Delete are greyed out on any other drive. The right-click menu has the same commands.

Terminal or serial console:

```
copy "/Users/bob/Documents" /Users/bob/Desktop/photo.jpg   # files/folders of the open drive
mount 2                                                     # open the stick (see 'volumes')
paste /Backup                                               # paste into /Backup of the stick
paste status                                                # progress; 'paste stop' cancels
mkdir /Backup/2026
del /old.txt
clip                                                        # what is on the clipboard; 'clip clear'
```

In QEMU: `./tools/make_usb_stick.sh build/psre-usb.img && make run QEMU_USB_DISK=./build/psre-usb.img`.
Afterwards `dd if=build/psre-usb.img of=/tmp/p.img bs=512 skip=2048 && fsck.fat -n /tmp/p.img` checks it and
`mdir -i /tmp/p.img ::/` lists it.

## What happens to names and existing files

* Nothing on the stick is ever replaced. A file whose name exists gets " (2)", " (3)", ... before the
  extension (`report (2).docx`). A pasted folder whose name exists is merged into it (its files follow
  the same rule); pasting a folder onto the stick it is on makes `Folder (2)`.
* Long names are kept (VFAT long file names with a generated 8.3 alias such as `LONGFI~1.TXT`; plain
  upper-case 8.3 names such as `README.TXT` get no long name). Characters FAT does not allow (`\ / : * ? " < >
  |` and control characters) become `_`; NTFS names with non-ASCII characters show `?` in PSRE and become
  `_` on the stick. Names of up to 255 characters.
* Files over 4 GiB (FAT32's limit) and files that cannot be read are skipped and counted.
* Times: the files get the current time of the PC's clock (M072), not their original times.
* A folder cannot be pasted into itself.

## How it is built

* **M075 FAT32 writer** (`kernel/src/m075/fatw.c`): works on the stick through `psre_m047_write_sectors`
  (SCSI WRITE(10), new in M044/M047) and keeps safety first:
  * file data is written first, the directory entry last, so a stick pulled during a paste has no entry that
    points at missing data (fsck.fat may report lost clusters, never wrong data);
  * all FAT copies are updated; FSInfo's free count is set to "unknown" while writing and the real count is
    written on close; the FAT's "clean" bit is cleared while writing and set again on close, so Windows checks
    the stick if it was pulled early;
  * the boot sector and reserved sectors are never written (except FSInfo); write-protected sticks (MODE
    SENSE) are refused;
  * a write-through cache of directory and FAT sectors keeps pastes of thousands of files into one folder fast.
* **M076 copy engine** (`kernel/src/m076/copy.c`): the clipboard, Paste as a background task of the event loop
  (M050), New folder, Delete and the terminal commands. M006 opens one drive at a time, so a paste opens the
  source drive for reading, writes to the stick through M075, and opens the stick again when it is done. While
  it runs, the malware scan cannot start (and a running scan blocks Paste): both hold the drives through
  `psre_fs_claim`.
* **M006**: FAT32 long file names are now read (listings, paths, the node API), with the lower-case flags
  Windows keeps for 8.3 names, so the Explorer shows "Long File Name With Spaces.txt" instead of LONGFI~1.TXT on
  every FAT32 drive.
* **USB sticks in the desktop** (M049): the USB scan at boot and every 2 s now also sets up a USB stick (mass
  storage, SCSI Bulk-Only) automatically; before, that needed the `m044-init`/`m046-init`/`m047-init` commands.
  Pulling the stick closes it (the Explorer goes back to This PC), plugging one in shows it under This PC. A
  stick that answers "unit attention" after being plugged in is asked again (REQUEST SENSE + TEST UNIT READY).
* **M045**: the bulk transfer ring now wraps around (Link TRB with the cycle bit). Before, a stick stopped
  answering after 255 transfers per endpoint. Keyboard/mouse events that arrive while waiting for the stick are
  handed to M022 instead of being dropped (a lost key release made Ctrl+V repeat for ever).

## Limits

* One USB stick at a time (the first one found); FAT32 only, 512-byte sectors (exFAT and NTFS sticks are
  listed read-only).
* No Cut/Move and no Rename; no copying back onto the PC's disks (by design).
* Original file times and attributes (hidden, read-only) are not copied.

## Tests

* `tests/m075/run_host_tests.sh`: the writer on images made by mkfs.fat (several cluster sizes, 1 or 2 FATs),
  checked with fsck.fat and read back with mtools: every size boundary, long and invalid names, unique names,
  300 files growing a folder, delete of trees, full disk, a stick pulled mid-write, write protection.
* `tests/m076/run_host_tests.sh`: the real file layer (M006/M071/M005) with the NTFS test image as C: and an MBR
  FAT32 stick: pastes all 3,012 files and compares every CRC32 with the manifest, merges, " (2)" names, new
  folder, same-stick copy, folder-into-itself, delete, cancel, a stick that fills up, write protection, the
  malware-scan claim and the terminal commands; fsck.fat after every step.
* `tests/m042`: selection (Ctrl/Shift+click, Ctrl+A), the command bar, progress panel, name box, delete
  confirmation, a stick being pulled.
* Checked in QEMU (q35, AHCI NTFS disk + usb-storage on qemu-xhci): 3,014 files / 27 MB pasted through the
  Explorer in 39 s, fsck.fat clean, all CRCs equal; stick pulled and plugged in again while PSRE runs.
